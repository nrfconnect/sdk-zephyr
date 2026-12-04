/*
 * Copyright (c) 2026 Shenzhen Kaadas Intelligent Technology Co., Ltd.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_INCLUDE_SHELL_SHELL_LPUART_H_
#define ZEPHYR_INCLUDE_SHELL_SHELL_LPUART_H_

#include <stdbool.h>

#include <zephyr/shell/shell.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Low-power UART shell instance.
 *
 * @return Pointer to the shell instance.
 */
const struct shell *shell_lpuart_get_ptr(void);

/**
 * @brief Suspend the backend: close RX and release the UART runtime-PM reference.
 *
 * Idempotent, thread context. When CONFIG_SHELL_LPUART_WAKEUP_GPIO is set the
 * RX pin is armed for edge wake-up.
 *
 * @return 0 on success (also when already suspended), negative error otherwise.
 */
int shell_lpuart_suspend(void);

/**
 * @brief Resume the backend: take the UART reference and re-enable RX.
 *
 * Idempotent, thread context.
 *
 * @return 0 on success (also when not suspended), negative error otherwise.
 */
int shell_lpuart_resume(void);

/**
 * @brief Check whether the backend is suspended.
 *
 * @return true when RX is closed and the UART reference is released.
 */
bool shell_lpuart_is_suspended(void);

/**
 * @brief Keep the UART awake for an external owner (nested).
 *
 * Resumes the backend on the first hold and stops the idle timer.
 *
 * @return 0 on success, negative error otherwise.
 */
int shell_lpuart_hold(void);

/**
 * @brief Drop one shell_lpuart_hold() reference.
 *
 * Restarts idle accounting when the count reaches zero.
 *
 * @return 0 on success, negative error otherwise.
 */
int shell_lpuart_release(void);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_SHELL_SHELL_LPUART_H_ */
