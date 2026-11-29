// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>

#include "cxd2880_spi_adapter.h"

int main(void)
{
	/* With no overlay property the SPI bus number keeps the mapping
	 * stable: the HAT on spi0 is adapter 0, the one on spi1 adapter 1. */
	assert(cxd2880_adapter_nr(0, -EINVAL, 0) == 0);
	assert(cxd2880_adapter_nr(1, -EINVAL, 0) == 1);

	/* The overlay wins when it names a number: the HAT on spi1 can be
	 * adapter 0 and the one on spi0 adapter 1 if that is what the
	 * overlays say. */
	assert(cxd2880_adapter_nr(1, 0, 0) == 0);
	assert(cxd2880_adapter_nr(0, 0, 1) == 1);

	/* A value the DVB core cannot carry (it takes a short) is ignored. */
	assert(cxd2880_adapter_nr(1, 0, CXD2880_ADAPTER_NR_MAX + 1u) == 1);

	/* The boundary is still accepted. */
	assert(cxd2880_adapter_nr(0, 0, CXD2880_ADAPTER_NR_MAX) ==
	       CXD2880_ADAPTER_NR_MAX);

	puts("SPI adapter number tests passed.");
	return 0;
}
