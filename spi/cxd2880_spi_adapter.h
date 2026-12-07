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

/*
 * cxd2880_adapter_request - adapter numbers to hand to dvb_register_adapter()
 * @param_supplied: whether adapter_nr= appeared on the module command line
 * @param_nr: adapter_nr array parsed by the module code, -1 terminated
 * @default_nr: storage the caller provides for the computed request
 * @bus_num: SPI bus number of the controller the HAT sits on
 * @property_ret: result of the "sony,dvb-adapter-nr" property lookup
 * @property_nr: value of that property
 *
 * An explicit adapter_nr= wins over the overlay and the SPI bus default, so
 * the whole array is returned unchanged: in particular an explicit -1 is a
 * request for the DVB core's lowest-free numbering, not "no value".
 *
 * Without the parameter @default_nr is filled with one computed number and
 * the -1 terminator from cxd2880_adapter_nr(), and returned.
 */
static inline short *
cxd2880_adapter_request(bool param_supplied, short *param_nr,
			short *default_nr, u32 bus_num, int property_ret,
			u32 property_nr)
{
	if (param_supplied)
		return param_nr;

	default_nr[0] = cxd2880_adapter_nr(bus_num, property_ret, property_nr);
	default_nr[1] = -1;

	return default_nr;
}

#endif /* CXD2880_SPI_ADAPTER_H */
