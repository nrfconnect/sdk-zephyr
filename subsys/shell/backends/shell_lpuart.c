/*
 * Copyright (c) 2026 Shenzhen Kaadas Intelligent Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/util.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_lpuart.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>

#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
#include <zephyr/drivers/serial/uart_async_rx.h>
#endif

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
#include <zephyr/drivers/gpio.h>
#endif

#define LOG_MODULE_NAME shell_lpuart
LOG_MODULE_REGISTER(shell_lpuart, CONFIG_SHELL_LPUART_LOG_LEVEL);

/* UART_RX_DISABLED is reported after STOPRX completes; a timeout only skips
 * this suspend attempt, it is not retried here.
 */
#define RX_OFF_TIMEOUT_MS 100

#if defined(CONFIG_SHELL_LPUART_IDLE_SUSPEND)
#define IDLE_TIMEOUT K_MSEC(CONFIG_SHELL_LPUART_IDLE_TIMEOUT_MS)
#else
#define IDLE_TIMEOUT K_NO_WAIT
#endif

#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
#define ASYNC_RX_BUF_SIZE (CONFIG_SHELL_LPUART_ASYNC_RX_BUFFER_COUNT * \
			   (CONFIG_SHELL_LPUART_ASYNC_RX_BUFFER_SIZE + UART_ASYNC_RX_BUF_OVERHEAD))
#endif

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
static const struct gpio_dt_spec s_wake_gpio =
	GPIO_DT_SPEC_GET(DT_CHOSEN(zephyr_shell_uart), wakeup_gpios);
#endif

struct shell_lpuart_common {
	const struct device *dev;
	shell_transport_handler_t handler;
	void *context;
	bool blocking_tx;
	bool ready;

	struct k_work_delayable idle_work;
	atomic_t suspended;
	atomic_t hold;
	bool pm_ref_held;
	struct uart_config cfg;

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
	struct gpio_callback wake_cb;
	struct k_work wake_work;
	atomic_t discard_bytes;
	bool wake_settle;
#endif
};

#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
struct shell_lpuart_async {
	struct shell_lpuart_common common;
	struct k_sem tx_sem;
	struct k_sem rx_off_sem;
	struct uart_async_rx async_rx;
	struct uart_async_rx_config async_rx_cfg;
	atomic_t pending_rx_req;
	uint8_t rx_data[ASYNC_RX_BUF_SIZE];
};
#else
struct shell_lpuart_int_driven {
	struct shell_lpuart_common common;
	struct ring_buf tx_ringbuf;
	struct ring_buf rx_ringbuf;
	uint8_t tx_buf[CONFIG_SHELL_LPUART_TX_RING_BUFFER_SIZE];
	uint8_t rx_buf[CONFIG_SHELL_LPUART_RX_RING_BUFFER_SIZE];
	atomic_t tx_busy;
};
#endif

#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
#define SHELL_LPUART_STRUCT struct shell_lpuart_async
#else
#define SHELL_LPUART_STRUCT struct shell_lpuart_int_driven
#endif

static SHELL_LPUART_STRUCT s_ctx;
static K_MUTEX_DEFINE(s_lock);

static struct shell_lpuart_common *ctx_common(void)
{
	return (struct shell_lpuart_common *)&s_ctx;
}

static int suspend_locked(void);
static int resume_locked(void);

static void idle_kick(void)
{
	struct shell_lpuart_common *common = ctx_common();

	if (!IS_ENABLED(CONFIG_SHELL_LPUART_IDLE_SUSPEND) || !common->ready) {
		return;
	}
	if (atomic_get(&common->hold) > 0) {
		return;
	}
	(void)k_work_reschedule(&common->idle_work, IDLE_TIMEOUT);
}

static bool rx_pending(void)
{
#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
	return atomic_get(&s_ctx.async_rx.pending_bytes) != 0;
#else
	return !ring_buf_is_empty(&s_ctx.rx_ringbuf) || atomic_get(&s_ctx.tx_busy) != 0;
#endif
}

static int pm_take(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	if (!IS_ENABLED(CONFIG_PM_DEVICE_RUNTIME) || common->pm_ref_held) {
		return 0;
	}

	err = pm_device_runtime_get(common->dev);
	if (err == 0) {
		common->pm_ref_held = true;
	}
	return err;
}

static int pm_drop(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	if (!IS_ENABLED(CONFIG_PM_DEVICE_RUNTIME) || !common->pm_ref_held) {
		return 0;
	}

	err = pm_device_runtime_put(common->dev);
	/* PM core re-adds the reference when the suspend callback fails */
	if (err == 0 || err == -EALREADY) {
		common->pm_ref_held = false;
		err = 0;
	}
	return err;
}

static bool uart_is_suspended(void)
{
	enum pm_device_state state;

	if (!IS_ENABLED(CONFIG_PM_DEVICE_RUNTIME) ||
	    pm_device_state_get(ctx_common()->dev, &state) != 0) {
		return false;
	}
	return state == PM_DEVICE_STATE_SUSPENDED;
}

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
static void wake_arm(void)
{
	/* UARTE is stopped and pinctrl sleep is applied: the pin now belongs to GPIO */
	(void)gpio_pin_configure_dt(&s_wake_gpio, GPIO_INPUT);
	(void)gpio_pin_interrupt_configure_dt(&s_wake_gpio, GPIO_INT_EDGE_TO_ACTIVE);
}

static void wake_disarm(void)
{
	(void)gpio_pin_interrupt_configure_dt(&s_wake_gpio, GPIO_INT_DISABLE);
}

static void wake_work_handler(struct k_work *work)
{
	struct shell_lpuart_common *common =
		CONTAINER_OF(work, struct shell_lpuart_common, wake_work);

	atomic_set(&common->discard_bytes, CONFIG_SHELL_LPUART_WAKE_DISCARD_BYTES);
	common->wake_settle = true;
	if ((shell_lpuart_resume() < 0) && shell_lpuart_is_suspended()) {
		wake_arm();
	}
}

static void wake_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct shell_lpuart_common *common =
		CONTAINER_OF(cb, struct shell_lpuart_common, wake_cb);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);

	(void)gpio_pin_interrupt_configure_dt(&s_wake_gpio, GPIO_INT_DISABLE);
	(void)k_work_submit(&common->wake_work);
}
#else
static void wake_arm(void)
{
}

static void wake_disarm(void)
{
}
#endif

#if defined(CONFIG_SHELL_LPUART_API_ASYNC)
static void async_callback(const struct device *dev, struct uart_event *evt, void *user_data)
{
	struct shell_lpuart_async *sh = user_data;

	switch (evt->type) {
	case UART_TX_DONE:
		k_sem_give(&sh->tx_sem);
		break;
	case UART_RX_RDY:
		uart_async_rx_on_rdy(&sh->async_rx, evt->data.rx.buf, evt->data.rx.len);
		if (sh->common.handler != NULL) {
			sh->common.handler(SHELL_TRANSPORT_EVT_RX_RDY, sh->common.context);
		}
		break;
	case UART_RX_BUF_REQUEST: {
		uint8_t *buf = uart_async_rx_buf_req(&sh->async_rx);

		if (buf != NULL) {
			int err = uart_rx_buf_rsp(dev, buf,
						  uart_async_rx_get_buf_len(&sh->async_rx));

			if (err < 0) {
				uart_async_rx_on_buf_rel(&sh->async_rx, buf);
			}
		} else {
			atomic_inc(&sh->pending_rx_req);
		}
		break;
	}
	case UART_RX_BUF_RELEASED:
		uart_async_rx_on_buf_rel(&sh->async_rx, evt->data.rx_buf.buf);
		break;
	case UART_RX_DISABLED:
		k_sem_give(&sh->rx_off_sem);
		break;
	default:
		break;
	}
}

static int rx_open(void)
{
	uint8_t *buf = uart_async_rx_buf_req(&s_ctx.async_rx);
	int err;

	if (buf == NULL) {
		return -ENOMEM;
	}

	err = uart_rx_enable(ctx_common()->dev, buf,
			     uart_async_rx_get_buf_len(&s_ctx.async_rx),
			     CONFIG_SHELL_LPUART_ASYNC_RX_TIMEOUT);
	if (err < 0) {
		uart_async_rx_reset(&s_ctx.async_rx);
	}
	return err;
}

static int rx_close(void)
{
	int err = uart_rx_disable(ctx_common()->dev);

	if (err == 0) {
		(void)k_sem_take(&s_ctx.rx_off_sem, K_MSEC(RX_OFF_TIMEOUT_MS));
	} else if (err == -EFAULT) {
		err = 0;
	}

	uart_async_rx_reset(&s_ctx.async_rx);
	atomic_clear(&s_ctx.pending_rx_req);
	return err;
}

static int uart_write(const void *data, size_t length, size_t *cnt)
{
	int err;

	k_sem_reset(&s_ctx.tx_sem);
	err = uart_tx(ctx_common()->dev, data, length, SYS_FOREVER_US);
	if (err < 0) {
		*cnt = 0;
		return err;
	}

	err = k_sem_take(&s_ctx.tx_sem, K_MSEC(CONFIG_SHELL_LPUART_TX_TIMEOUT_MS));
	if (err < 0) {
		/* The driver still owns the caller buffer until UART_TX_DONE */
		LOG_WRN("TX done timeout");
		err = k_sem_take(&s_ctx.tx_sem, K_FOREVER);
	}

	*cnt = length;
	return err;
}

static int uart_read(void *data, size_t length, size_t *cnt)
{
	uint8_t *buf;
	size_t blen = uart_async_rx_data_claim(&s_ctx.async_rx, &buf, length);

	if (blen > 0) {
		memcpy(data, buf, blen);
	}

	bool buf_available = uart_async_rx_data_consume(&s_ctx.async_rx, blen);

	*cnt = blen;

	if ((atomic_get(&s_ctx.pending_rx_req) > 0) && buf_available) {
		uint8_t *next = uart_async_rx_buf_req(&s_ctx.async_rx);

		if (next != NULL) {
			atomic_dec(&s_ctx.pending_rx_req);

			int err = uart_rx_buf_rsp(ctx_common()->dev, next,
						  uart_async_rx_get_buf_len(&s_ctx.async_rx));

			if (err == -EACCES) {
				atomic_clear(&s_ctx.pending_rx_req);
			} else if (err < 0) {
				return err;
			}
		}
	}

	return 0;
}

static void io_init(struct shell_lpuart_async *sh)
{
	k_sem_init(&sh->tx_sem, 0, 1);
	k_sem_init(&sh->rx_off_sem, 0, 1);
	sh->async_rx_cfg = (struct uart_async_rx_config){
		.buffer = sh->rx_data,
		.length = sizeof(sh->rx_data),
		.buf_cnt = CONFIG_SHELL_LPUART_ASYNC_RX_BUFFER_COUNT,
	};
	__ASSERT_NO_MSG(uart_async_rx_init(&sh->async_rx, &sh->async_rx_cfg) == 0);
	__ASSERT_NO_MSG(uart_callback_set(sh->common.dev, async_callback, sh) == 0);
}
#else
static void int_rx_handle(const struct device *dev)
{
	uint8_t *data;
	uint32_t len;
	uint32_t rd_len;
	bool new_data = false;

	do {
		len = ring_buf_put_claim(&s_ctx.rx_ringbuf, &data, s_ctx.rx_ringbuf.size);
		if (len > 0) {
			rd_len = uart_fifo_read(dev, data, len);
			if (rd_len > 0) {
				new_data = true;
			}
			int err = ring_buf_put_finish(&s_ctx.rx_ringbuf, rd_len);

			__ASSERT_NO_MSG(err == 0);
			ARG_UNUSED(err);
		} else {
			uint8_t dummy;

			LOG_WRN("RX ring buffer full");
			rd_len = uart_fifo_read(dev, &dummy, 1);
		}
	} while (rd_len && (rd_len == len));

	if (new_data && (ctx_common()->handler != NULL)) {
		ctx_common()->handler(SHELL_TRANSPORT_EVT_RX_RDY, ctx_common()->context);
	}
}

static void int_tx_handle(const struct device *dev)
{
	const uint8_t *data;
	uint32_t len;

	len = ring_buf_get_claim(&s_ctx.tx_ringbuf, (uint8_t **)&data, s_ctx.tx_ringbuf.size);
	if (len > 0) {
		len = uart_fifo_fill(dev, data, len);
		int err = ring_buf_get_finish(&s_ctx.tx_ringbuf, len);

		__ASSERT_NO_MSG(err == 0);
		ARG_UNUSED(err);
	} else {
		uart_irq_tx_disable(dev);
		atomic_clear(&s_ctx.tx_busy);
	}

	if (ctx_common()->handler != NULL) {
		ctx_common()->handler(SHELL_TRANSPORT_EVT_TX_RDY, ctx_common()->context);
	}
}

static void int_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	uart_irq_update(dev);

	if (uart_irq_rx_ready(dev)) {
		int_rx_handle(dev);
	}
	if (uart_irq_tx_ready(dev)) {
		int_tx_handle(dev);
	}
}

static int rx_open(void)
{
	uart_irq_rx_enable(ctx_common()->dev);
	return 0;
}

static int rx_close(void)
{
	uart_irq_rx_disable(ctx_common()->dev);
	return 0;
}

static int uart_write(const void *data, size_t length, size_t *cnt)
{
	*cnt = ring_buf_put(&s_ctx.tx_ringbuf, data, length);

	if (atomic_set(&s_ctx.tx_busy, 1) == 0) {
		uart_irq_tx_enable(ctx_common()->dev);
	}

	if (ctx_common()->handler != NULL) {
		ctx_common()->handler(SHELL_TRANSPORT_EVT_TX_RDY, ctx_common()->context);
	}
	return 0;
}

static int uart_read(void *data, size_t length, size_t *cnt)
{
	*cnt = ring_buf_get(&s_ctx.rx_ringbuf, data, length);
	return 0;
}

static void io_init(struct shell_lpuart_int_driven *sh)
{
	ring_buf_init(&sh->rx_ringbuf, sizeof(sh->rx_buf), sh->rx_buf);
	ring_buf_init(&sh->tx_ringbuf, sizeof(sh->tx_buf), sh->tx_buf);
	atomic_clear(&sh->tx_busy);
	uart_irq_callback_user_data_set(sh->common.dev, int_isr, sh);
}
#endif /* CONFIG_SHELL_LPUART_API_ASYNC */

static int backend_open(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	wake_disarm();

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
	if (ctx_common()->wake_settle) {
		ctx_common()->wake_settle = false;
		/* Starting RX mid-byte raises a framing error the driver does not
		 * recover from: let the host finish the wake byte first.
		 */
		k_busy_wait(CONFIG_SHELL_LPUART_WAKE_SETTLE_US);
	}
#endif

	err = pm_take();
	if (err < 0) {
		return err;
	}

	/* PM 恢复只重新使能外设；重放一次线路配置，避免恢复后波特率/帧格式不一致 */
	(void)uart_configure(common->dev, &common->cfg);

	err = rx_open();
	if (err < 0) {
		(void)pm_drop();
	}
	return err;
}

static int backend_close(void)
{
	int err;

#if defined(CONFIG_SHELL_LPUART_API_INTERRUPT_DRIVEN)
	/* A release while TX is active would not suspend the UARTE; retry later */
	if (atomic_get(&s_ctx.tx_busy) != 0) {
		return -EBUSY;
	}
#endif

	err = rx_close();
	if (err == 0) {
		err = pm_drop();
	}

	if (err < 0) {
		(void)rx_open();
		return err;
	}

	if (!uart_is_suspended()) {
		/* Another reference still held (e.g. an in-flight log write): a
		 * half-suspended backend would have RX closed and no wake source.
		 */
		LOG_WRN("UART still active after runtime PM put");
		(void)rx_open();
		return -EAGAIN;
	}

	wake_arm();
	return 0;
}

static void idle_work_handler(struct k_work *work)
{
	struct shell_lpuart_common *common = ctx_common();

	ARG_UNUSED(work);

	if (!common->ready || atomic_get(&common->hold) > 0) {
		return;
	}

	if (rx_pending()) {
		(void)k_work_reschedule(&common->idle_work, IDLE_TIMEOUT);
		return;
	}

	(void)shell_lpuart_suspend();
}

static int suspend_locked(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	if (atomic_cas(&common->suspended, 0, 1) == false) {
		return 0;
	}

	(void)k_work_cancel_delayable(&common->idle_work);

	err = backend_close();
	if (err == -EBUSY) {
		/* Not suspendable yet (TX in flight); keep ACTIVE and retry later */
		LOG_DBG("suspend deferred, TX busy");
		atomic_clear(&common->suspended);
		idle_kick();
		return 0;
	}
	if (err < 0) {
		LOG_WRN("suspend failed (%d)", err);
		(void)backend_open();
		atomic_clear(&common->suspended);
		idle_kick();
		return err;
	}

	LOG_INF("suspended");
	return 0;
}

static int resume_locked(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	if (!atomic_get(&common->suspended)) {
		idle_kick();
		return 0;
	}

	err = backend_open();
	if (err < 0) {
		return err;
	}

	atomic_clear(&common->suspended);
	idle_kick();
	LOG_INF("resumed");
	return 0;
}

int shell_lpuart_suspend(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	k_mutex_lock(&s_lock, K_FOREVER);
	err = common->ready ? suspend_locked() : -ENODEV;
	k_mutex_unlock(&s_lock);

	return err;
}

int shell_lpuart_resume(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	k_mutex_lock(&s_lock, K_FOREVER);
	err = common->ready ? resume_locked() : -ENODEV;
	k_mutex_unlock(&s_lock);

	return err;
}

bool shell_lpuart_is_suspended(void)
{
	struct shell_lpuart_common *common = ctx_common();

	return common->ready && (atomic_get(&common->suspended) != 0);
}

int shell_lpuart_hold(void)
{
	struct shell_lpuart_common *common = ctx_common();
	int err = 0;

	k_mutex_lock(&s_lock, K_FOREVER);
	if (!common->ready) {
		err = -ENODEV;
	} else if (atomic_inc(&common->hold) == 1) {
		err = resume_locked();
	}
	k_mutex_unlock(&s_lock);

	return err;
}

int shell_lpuart_release(void)
{
	struct shell_lpuart_common *common = ctx_common();

	k_mutex_lock(&s_lock, K_FOREVER);
	if (!common->ready) {
		k_mutex_unlock(&s_lock);
		return -ENODEV;
	}

	atomic_val_t held = atomic_get(&common->hold);

	if (held > 0) {
		atomic_dec(&common->hold);
		if (held == 1) {
			idle_kick();
		}
	}
	k_mutex_unlock(&s_lock);

	return 0;
}

static void note_activity(void)
{
	struct shell_lpuart_common *common = ctx_common();

	if (!atomic_get(&common->suspended)) {
		idle_kick();
	}
}

static void discard_wake_bytes(void *data, size_t *cnt)
{
#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
	struct shell_lpuart_common *common = ctx_common();
	uint8_t *bytes = data;
	size_t drop = MIN(*cnt, (size_t)atomic_get(&common->discard_bytes));

	if (drop == 0) {
		return;
	}

	atomic_sub(&common->discard_bytes, drop);
	memmove(bytes, bytes + drop, *cnt - drop);
	*cnt -= drop;
#endif
}

static void polling_write(const void *data, size_t length, size_t *cnt)
{
	const uint8_t *bytes = data;

	for (size_t i = 0; i < length; i++) {
		uart_poll_out(ctx_common()->dev, bytes[i]);
	}
	*cnt = length;

	if (ctx_common()->handler != NULL) {
		ctx_common()->handler(SHELL_TRANSPORT_EVT_TX_RDY, ctx_common()->context);
	}
}

static void ready_log_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

#if defined(CONFIG_SHELL_LPUART_IDLE_SUSPEND)
	LOG_INF("ready, idle timeout %d ms", CONFIG_SHELL_LPUART_IDLE_TIMEOUT_MS);
#else
	LOG_INF("ready, idle suspend disabled");
#endif
}

static K_WORK_DEFINE(s_ready_log_work, ready_log_work_fn);

static int init(const struct shell_transport *transport, const void *config,
		shell_transport_handler_t evt_handler, void *context)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	common->dev = (const struct device *)config;
	common->handler = evt_handler;
	common->context = context;
	common->blocking_tx = false;
	k_work_init_delayable(&common->idle_work, idle_work_handler);
	io_init(&s_ctx);

#if defined(CONFIG_SHELL_LPUART_WAKEUP_GPIO)
	BUILD_ASSERT(DT_NODE_HAS_PROP(DT_CHOSEN(zephyr_shell_uart), wakeup_gpios),
		     "CONFIG_SHELL_LPUART_WAKEUP_GPIO needs wakeup-gpios on zephyr,shell-uart");
	if (!gpio_is_ready_dt(&s_wake_gpio)) {
		LOG_ERR("wake GPIO not ready");
		return -ENODEV;
	}
	gpio_init_callback(&common->wake_cb, wake_isr, BIT(s_wake_gpio.pin));
	err = gpio_add_callback(s_wake_gpio.port, &common->wake_cb);
	if (err < 0) {
		LOG_ERR("wake GPIO callback failed (%d)", err);
		return err;
	}
	k_work_init(&common->wake_work, wake_work_handler);
#endif

	err = pm_device_runtime_enable(common->dev);
	if (err < 0 && err != -EALREADY) {
		LOG_ERR("runtime PM enable failed (%d)", err);
		return err;
	}

	(void)uart_config_get(common->dev, &common->cfg);

	err = backend_open();
	if (err < 0) {
		LOG_ERR("open failed (%d)", err);
		return err;
	}

	common->ready = true;
	idle_kick();
	/* init 在 POST_KERNEL 96 之前执行，此时日志后端尚未激活，推迟到系统工作队列 */
	(void)k_work_submit(&s_ready_log_work);
	return 0;
}

static int uninit(const struct shell_transport *transport)
{
	struct shell_lpuart_common *common = ctx_common();
	int err;

	ARG_UNUSED(transport);

	k_mutex_lock(&s_lock, K_FOREVER);
	common->ready = false;
	(void)k_work_cancel_delayable(&common->idle_work);
	wake_disarm();
	err = rx_close();
	if (err == 0) {
		err = pm_drop();
	}
	common->handler = NULL;
	k_mutex_unlock(&s_lock);

	return err;
}

static int enable(const struct shell_transport *transport, bool blocking_tx)
{
	struct shell_lpuart_common *common = ctx_common();

	ARG_UNUSED(transport);

	common->blocking_tx = blocking_tx || IS_ENABLED(CONFIG_SHELL_LPUART_FORCE_TX_BLOCKING);

	if (IS_ENABLED(CONFIG_SHELL_LPUART_API_INTERRUPT_DRIVEN) && blocking_tx) {
		uart_irq_tx_disable(common->dev);
	}
	return 0;
}

static int write_uart(const struct shell_transport *transport, const void *data,
		      size_t length, size_t *cnt)
{
	struct shell_lpuart_common *common = ctx_common();
	int err = 0;

	ARG_UNUSED(transport);

	k_mutex_lock(&s_lock, K_FOREVER);
	if (IS_ENABLED(CONFIG_SHELL_LPUART_TX_WAKEUP) && atomic_get(&common->suspended)) {
		err = resume_locked();
		if (err < 0) {
			/* z_shell_write() asserts err == 0 and waits on TXDONE */
			LOG_ERR("wake for TX failed (%d), output dropped", err);
			k_mutex_unlock(&s_lock);
			*cnt = length;
			return 0;
		}
	}
	idle_kick();

	if (common->blocking_tx) {
		polling_write(data, length, cnt);
	} else {
		err = uart_write(data, length, cnt);
	}
	k_mutex_unlock(&s_lock);

	return err;
}

static int read_uart(const struct shell_transport *transport, void *data,
		     size_t length, size_t *cnt)
{
	int err;

	ARG_UNUSED(transport);

	k_mutex_lock(&s_lock, K_FOREVER);
	err = uart_read(data, length, cnt);
	k_mutex_unlock(&s_lock);

	discard_wake_bytes(data, cnt);
	if (*cnt > 0) {
		note_activity();
	}

	return err;
}

static const struct shell_transport_api shell_lpuart_api = {
	.init = init,
	.uninit = uninit,
	.enable = enable,
	.write = write_uart,
	.read = read_uart,
};

static struct shell_transport s_transport = {
	.api = &shell_lpuart_api,
	.ctx = &s_ctx,
};

SHELL_DEFINE(shell_lpuart, CONFIG_SHELL_PROMPT_LPUART, &s_transport,
	     CONFIG_SHELL_LPUART_LOG_MESSAGE_QUEUE_SIZE,
	     CONFIG_SHELL_LPUART_LOG_MESSAGE_QUEUE_TIMEOUT,
	     SHELL_FLAG_OLF_CRLF);

const struct shell *shell_lpuart_get_ptr(void)
{
	return &shell_lpuart;
}

static int cmd_lpuart_status(const struct shell *sh, size_t argc, char **argv)
{
	struct shell_lpuart_common *common = ctx_common();
	enum pm_device_state state = PM_DEVICE_STATE_OFF;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	(void)pm_device_state_get(common->dev, &state);
	shell_print(sh, "suspended=%d pm_state=%d usage=%d hold=%ld pending=%d",
		    atomic_get(&common->suspended) ? 1 : 0, state,
		    pm_device_runtime_usage(common->dev),
		    (long)atomic_get(&common->hold), rx_pending() ? 1 : 0);

	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(lpuart_cmds,
	SHELL_CMD(status, NULL, "Show backend suspend state", cmd_lpuart_status),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(lpuart, &lpuart_cmds, "Low-power UART shell backend", NULL);

static int enable_shell_lpuart(void)
{
	const struct device *const dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_shell_uart));
	bool log_backend = IS_ENABLED(CONFIG_SHELL_LPUART_LOG_BACKEND);
	uint32_t level =
		(CONFIG_SHELL_LPUART_LOG_LEVEL > LOG_LEVEL_DBG) ?
		CONFIG_LOG_MAX_LEVEL : CONFIG_SHELL_LPUART_LOG_LEVEL;
	static const struct shell_backend_config_flags cfg_flags =
					SHELL_DEFAULT_BACKEND_CONFIG_FLAGS;

	BUILD_ASSERT(!IS_ENABLED(CONFIG_MCUMGR_TRANSPORT_SHELL),
		     "SMP frames cannot lose bytes: MCUmgr over this backend is not supported");

	if (!device_is_ready(dev)) {
		return -ENODEV;
	}

	shell_init(&shell_lpuart, dev, cfg_flags, log_backend, level);

	return 0;
}

SYS_INIT(enable_shell_lpuart, POST_KERNEL, CONFIG_SHELL_LPUART_INIT_PRIORITY);
