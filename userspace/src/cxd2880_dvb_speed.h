/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dvb_speed.h - SPI clock selection for the DVB shim.
 *
 * The shim defaults to a 50 MHz request, the same clock as the rest of the
 * library. On a CH347 that request rounds down to 30 MHz, which tops out
 * around 28 Mbit/s, so a consumer can set CXD2880_DVB_SPEED_HZ to the tested
 * 60 MHz for a high-bitrate multiplex. The value is bounded to the clocks
 * the CH347 accepts; anything else is reported and ignored, leaving the
 * default in place.
 */
#ifndef CXD2880_DVB_SPEED_H
#define CXD2880_DVB_SPEED_H

#include <stdint.h>

struct cxd2880_dev;

#define CXD2880_DVB_SPEED_ENV		"CXD2880_DVB_SPEED_HZ"
#define CXD_DVB_SPEED_HZ_DEFAULT	50000000U
#define CXD_DVB_SPEED_HZ_MIN		468750U
#define CXD_DVB_SPEED_HZ_MAX		60000000U

/*
 * Parse a CXD2880_DVB_SPEED_HZ value.
 *
 * A NULL or empty string selects the default. Returns 0 when the value was
 * accepted, -EINVAL for a non-numeric, out-of-range or trailing-junk value;
 * in that case @speed_hz is left at the default.
 */
int cxd_dvb_speed_parse(const char *value, uint32_t *speed_hz);

/*
 * Resolve the clock for one open, reporting a rejected override once.
 * @value is the environment string, or NULL when it is unset.
 */
uint32_t cxd_dvb_speed_hz(const char *value);

/*
 * Open one tuner with the configured clock. This is the shim's only
 * cxd2880_open() call site, so the parsed clock is what reaches the bus.
 */
int cxd_dvb_open(struct cxd2880_dev **dev, const char *spi_path,
		 const char *speed_value);

#endif /* CXD2880_DVB_SPEED_H */
