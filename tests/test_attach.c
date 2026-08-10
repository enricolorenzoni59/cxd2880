// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>

#include "cxd2880_attach.h"

int main(void)
{
	/* A readable device tree property is used as is. */
	assert(cxd2880_spi_clock_hz(55000000, 0, 1000000) == 55000000);
	/* Without the property the SPI core value is used. */
	assert(cxd2880_spi_clock_hz(0, -EINVAL, 1000000) == 1000000);
	/* A property value of zero is still a value. */
	assert(cxd2880_spi_clock_hz(0, 0, 1000000) == 0);
	/* The fallback can be zero too, although the SPI core rejects it. */
	assert(cxd2880_spi_clock_hz(0, -EINVAL, 0) == 0);

	puts("SPI clock selection tests passed.");
	return 0;
}
