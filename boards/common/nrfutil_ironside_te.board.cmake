# SPDX-License-Identifier: Apache-2.0

board_set_flasher_ifnset(nrfutil_ironside_te)
board_finalize_runner_args(nrfutil_ironside_te
  "--kit-dir=${ZEPHYR_HAL_NORDIC_MODULE_DIR}/ironside/te"
)
