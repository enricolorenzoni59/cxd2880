// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_dvb_speed.c - SPI clock selection for the DVB shim.
 *
 * Both shim open paths used to request a fixed 50 MHz. A CH347 rounds that
 * down to 30 MHz, which loses transport-stream packets on muxes above about
 * 28 Mbit/s; the CLI offers --speed for exactly that reason. Expose the same
 * choice to the library consumer through CXD2880_DVB_SPEED_HZ, without
 * silently going past the documented 50 MHz tuner limit: the override is
 * explicit, bounded to the CH347 range, and documented as experimental at
 * 60 MHz.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include "cxd2880.h"
#include "cxd2880_dvb_speed.h"

int
cxd_dvb_speed_parse(const char *value, uint32_t *speed_hz)
{
	unsigned long hz;
	char *end;

	if (!speed_hz)
		return -EINVAL;
	*speed_hz = CXD_DVB_SPEED_HZ_DEFAULT;
	if (!value || !*value)
		return 0;

	errno = 0;
	hz = strtoul(value, &end, 10);
	if (errno || end == value || *end != '\0')
		return -EINVAL;
	if (hz < CXD_DVB_SPEED_HZ_MIN || hz > CXD_DVB_SPEED_HZ_MAX)
		return -EINVAL;

	*speed_hz = (uint32_t)hz;
	return 0;
}

uint32_t
cxd_dvb_speed_hz(const char *value)
{
	/* The TS thread retries open every 10 ms; do not repeat the warning. */
	static int warned;
	uint32_t hz;

	if (!cxd_dvb_speed_parse(value, &hz))
		return hz;
	if (!warned) {
		warned = 1;
		fprintf(stderr,
			"cxd2880_dvb: ignoring %s=%s (expected %u..%u Hz), "
			"using %u Hz\n",
			CXD2880_DVB_SPEED_ENV, value,
			CXD_DVB_SPEED_HZ_MIN, CXD_DVB_SPEED_HZ_MAX,
			CXD_DVB_SPEED_HZ_DEFAULT);
	}
	return CXD_DVB_SPEED_HZ_DEFAULT;
}

int
cxd_dvb_open(struct cxd2880_dev **dev, const char *spi_path,
	     const char *speed_value)
{
	if (!dev || !spi_path)
		return -EINVAL;
	return cxd2880_open(dev, spi_path, cxd_dvb_speed_hz(speed_value));
}
