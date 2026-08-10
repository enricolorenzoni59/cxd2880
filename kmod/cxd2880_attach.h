/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_attach.h
 * Attach-time helpers that need no device, so tests/ can cover them.
 */

#ifndef CXD2880_ATTACH_H
#define CXD2880_ATTACH_H

#include <linux/types.h>

/*
 * cxd2880_spi_clock_hz - pick the SPI clock for a new device
 * @property_hz: value of the "spi-max-frequency" property
 * @property_ret: result of the property lookup
 * @max_speed_hz: spi_device.max_speed_hz
 *
 * The device tree value wins when it could be read, otherwise the value the
 * SPI core resolved for the device is used.
 */
static inline u32 cxd2880_spi_clock_hz(u32 property_hz, int property_ret,
				       u32 max_speed_hz)
{
	return property_ret ? max_speed_hz : property_hz;
}

#endif /* CXD2880_ATTACH_H */
