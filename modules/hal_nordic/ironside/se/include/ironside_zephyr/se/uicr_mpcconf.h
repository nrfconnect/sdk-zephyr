/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_MODULES_HAL_NORDIC_IRONSIDE_SE_INCLUDE_IRONSIDE_ZEPHYR_SE_UICR_MPCCONF_H_
#define ZEPHYR_MODULES_HAL_NORDIC_IRONSIDE_SE_INCLUDE_IRONSIDE_ZEPHYR_SE_UICR_MPCCONF_H_

#include <stdint.h>

#include <ironside/se/api.h>

#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

/** Add an entry to the MPCCONF table section.
 *
 * This is a Zephyr integration with the IronSide UICR MPCCONF entry format that stores the
 * entries in the mpcconf_entry section, which the UICR generator image places in UICR.MPCCONF.
 *
 * The macro expects a struct mpcconf_entry initializer as input, for example:
 *
 *  UICR_MPCCONF_ENTRY(UICR_MPCCONF_OVERRIDE(&NRF_MPC110->OVERRIDE[12], ...));
 *
 */
#define UICR_MPCCONF_ENTRY(_entry)                                                                 \
	static const struct mpcconf_entry _UICR_MPCCONF_ENTRY_NAME(__COUNTER__) __used            \
		Z_GENERIC_DOT_SECTION(mpcconf_entry) = _entry

/** Initializer for a locked and enabled MPCCONF entry that configures an MPC override region.
 *
 * @param _override Pointer to the override register set, for example &NRF_MPC110->OVERRIDE[n].
 * @param _read If non-zero, grant read access.
 * @param _write If non-zero, grant write access.
 * @param _execute If non-zero, grant execute access.
 * @param _secattr If non-zero, the region is secure.
 * @param _start Start address of the region.
 * @param _end End address of the region (exclusive).
 * @param _owner Owner ID of the region.
 * @param _masterport MASTERPORT value of the override.
 */
#define UICR_MPCCONF_OVERRIDE(_override, _read, _write, _execute, _secattr, _start, _end, _owner,  \
			      _masterport)                                                         \
	{                                                                                          \
		.config0 = MPCCONF_ENTRY_CONFIG0_VALUE(true, true, (uintptr_t)(_override)),        \
		.config1 = MPCCONF_ENTRY_CONFIG1_VALUE(_read, _write, _execute, _secattr, _start), \
		.config2 = MPCCONF_ENTRY_CONFIG2_VALUE(_owner, _end),                              \
		.config3 = MPCCONF_ENTRY_CONFIG3_VALUE(_masterport),                               \
	}

#define _UICR_MPCCONF_ENTRY_NAME(_id)  __UICR_MPCCONF_ENTRY_NAME(_id)
#define __UICR_MPCCONF_ENTRY_NAME(_id) _uicr_mpcconf_entry_##_id

#endif /* ZEPHYR_MODULES_HAL_NORDIC_IRONSIDE_SE_INCLUDE_IRONSIDE_ZEPHYR_SE_UICR_MPCCONF_H_ */
