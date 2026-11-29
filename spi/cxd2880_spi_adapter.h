/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_spi_adapter.h
 * Which DVB adapter number the driver asks for, with no device dependency.
 */

#ifndef CXD2880_SPI_ADAPTER_H
#define CXD2880_SPI_ADAPTER_H

#include <linux/types.h>

/* The DVB core takes the number as a short: this is SHRT_MAX. */
#define CXD2880_ADAPTER_NR_MAX 32767u

/*
 * cxd2880_adapter_nr - adapter number to request from the DVB core
 * @bus_num: SPI bus number of the controller the HAT sits on
 * @property_ret: result of the "sony,dvb-adapter-nr" property lookup
 * @property_nr: value of that property
 *
 * The DVB core hands out the lowest free number in probe order, which is not
 * stable across reloads: two HATs can swap /dev/dvb/adapter0 between boots.
 * Asking for a specific number fixes the mapping. The overlay value wins when
 * it could be read and fits the short the core uses, so an overlay can name
 * the adapters; without it the SPI bus number is used, which already gives
 * spi0 -> 0 and spi1 -> 1.
 */
static inline short cxd2880_adapter_nr(u32 bus_num, int property_ret,
				       u32 property_nr)
{
	if (!property_ret && property_nr <= CXD2880_ADAPTER_NR_MAX)
		return (short)property_nr;

	return (short)bus_num;
}

#endif /* CXD2880_SPI_ADAPTER_H */
