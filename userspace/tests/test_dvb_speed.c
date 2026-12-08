// SPDX-License-Identifier: GPL-2.0
/*
 * SPI clock selection for the DVB shim.
 *
 * libcxd2880-dvb.so used to hard-code a 50 MHz request on both open paths.
 * On a CH347 that rounds down to 30 MHz, which tops out around 28 Mbit/s and
 * overflows on the 40.21 Mbit/s test multiplex. CXD2880_DVB_SPEED_HZ lets the
 * consumer ask for a faster clock, bounded to what the CH347 accepts
 * (468750..60000000 Hz); anything else falls back to the 50 MHz default.
 *
 * cxd2880_open() is replaced here so the test can assert the clock that the
 * shim actually passes down, not only what the parser returned.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_dvb_speed.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static uint32_t opened_speed;
static const char *opened_path;
static int opened_calls;
static int open_ret;

/* Stand-in for the real transport; records what the shim requested. */
int
cxd2880_open(struct cxd2880_dev **dev, const char *spi_path, uint32_t speed_hz)
{
	opened_calls++;
	opened_path = spi_path;
	opened_speed = speed_hz;
	if (!open_ret)
		*dev = (struct cxd2880_dev *)&opened_speed;
	return open_ret;
}

static void
check_parse(void)
{
	uint32_t hz;

	/* Unset or empty keeps today's 50 MHz request. */
	hz = 0;
	CHECK(cxd_dvb_speed_parse(NULL, &hz) == 0);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	hz = 0;
	CHECK(cxd_dvb_speed_parse("", &hz) == 0);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);

	/* The tested CH347 clock, and both ends of the accepted range. */
	hz = 0;
	CHECK(cxd_dvb_speed_parse("60000000", &hz) == 0);
	CHECK(hz == 60000000U);
	hz = 0;
	CHECK(cxd_dvb_speed_parse("468750", &hz) == 0);
	CHECK(hz == 468750U);

	/* Out of range, non-numeric or trailing junk: reject, keep default. */
	CHECK(cxd_dvb_speed_parse("468749", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("60000001", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("0", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("-1", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("60M", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("60000000x", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse(" ", &hz) == -EINVAL);
	CHECK(hz == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_parse("60000000", NULL) == -EINVAL);
}

static void
check_speed_hz(void)
{
	CHECK(cxd_dvb_speed_hz(NULL) == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_hz("") == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_hz("60000000") == 60000000U);
	CHECK(cxd_dvb_speed_hz("30000000") == 30000000U);
	CHECK(cxd_dvb_speed_hz("60000001") == CXD_DVB_SPEED_HZ_DEFAULT);
	CHECK(cxd_dvb_speed_hz("nonsense") == CXD_DVB_SPEED_HZ_DEFAULT);
}

static void
reset_open(void)
{
	opened_speed = 0;
	opened_path = NULL;
	opened_calls = 0;
	open_ret = 0;
}

static void
check_open(void)
{
	struct cxd2880_dev *dev = NULL;

	reset_open();
	CHECK(cxd_dvb_open(&dev, "ch347", "60000000") == 0);
	CHECK(opened_calls == 1);
	CHECK(opened_path && !strcmp(opened_path, "ch347"));
	CHECK(opened_speed == 60000000U);
	CHECK(dev != NULL);

	/* No override: the shim must keep requesting 50 MHz. */
	dev = NULL;
	reset_open();
	CHECK(cxd_dvb_open(&dev, "/dev/spidev0.0", NULL) == 0);
	CHECK(opened_speed == CXD_DVB_SPEED_HZ_DEFAULT);

	/* An invalid value must not reach the transport. */
	dev = NULL;
	reset_open();
	CHECK(cxd_dvb_open(&dev, "ch347", "1000") == 0);
	CHECK(opened_speed == CXD_DVB_SPEED_HZ_DEFAULT);

	/* A failed transport open is reported unchanged. */
	dev = NULL;
	reset_open();
	open_ret = -EIO;
	CHECK(cxd_dvb_open(&dev, "ch347", "60000000") == -EIO);
	CHECK(opened_speed == 60000000U);
	CHECK(dev == NULL);

	reset_open();
	CHECK(cxd_dvb_open(NULL, "ch347", NULL) == -EINVAL);
	CHECK(cxd_dvb_open(&dev, NULL, NULL) == -EINVAL);
	CHECK(opened_calls == 0);
}

int
main(void)
{
	check_parse();
	check_speed_hz();
	check_open();
	if (failures)
		return 1;
	puts("ok: DVB shim SPI clock selection");
	return 0;
}
