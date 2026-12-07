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

	/* An adapter_nr= on the module command line is used unchanged, even
	 * when the overlay names a different number: the whole array is
	 * handed to the DVB core, terminator included. */
	{
		static short param[] = { 3, -1, -1 };
		short computed[2] = { 9, 9 };
		short *request;

		request = cxd2880_adapter_request(true, param, computed, 1, 0, 0);
		assert(request == param);
		assert(request[0] == 3);
		assert(request[1] == -1);
	}

	/* An explicit adapter_nr=-1 asks the DVB core for the lowest free
	 * number: it must not be replaced by the bus or property default. */
	{
		static short param[] = { -1 };
		short computed[2] = { 9, 9 };
		short *request;

		request = cxd2880_adapter_request(true, param, computed, 1, 0, 1);
		assert(request == param);
		assert(request[0] == -1);
	}

	/* Without the parameter the overlay property or SPI bus number is
	 * still the default, and the list is terminated for the DVB core. */
	{
		short computed[2] = { 9, 9 };
		short *request;

		request = cxd2880_adapter_request(false, NULL, computed, 1,
						  -EINVAL, 0);
		assert(request == computed);
		assert(request[0] == 1);
		assert(request[1] == -1);

		request = cxd2880_adapter_request(false, NULL, computed, 1, 0, 0);
		assert(request == computed);
		assert(request[0] == 0);
		assert(request[1] == -1);
	}

	puts("SPI adapter number tests passed.");
	return 0;
}
