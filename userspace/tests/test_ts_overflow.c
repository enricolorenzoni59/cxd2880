// SPDX-License-Identifier: GPL-2.0
/*
 * The TS buffer overflow flag stays set once the chip has dropped packets,
 * so the per-read overflow counter grows by one on every buffer poll until
 * the stream restarts. overflow_events counts the times the flag turns on,
 * which is the number a consumer can alert on.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static const u8 *flags;
static size_t nflags, pos;

static int fake_spi_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	return 0;
}

/* Buffer information reads return the next scripted flag, no packets. */
static int fake_spi_write_read(struct cxd2880_spi *spi, const u8 *tx,
			       u32 tx_size, u8 *rx, u32 rx_size)
{
	(void)spi;
	if (tx_size != 1 || tx[0] != 0x20 || rx_size < 2)
		return -EINVAL;
	rx[0] = pos < nflags ? flags[pos++] : 0;
	rx[1] = 0;
	return 0;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->sp.spi.write = fake_spi_write;
	dev->sp.spi.write_read = fake_spi_write_read;
	dev->ts_started = 1;
}

static void poll_all(struct cxd2880_dev *dev, const u8 *script, size_t n)
{
	u8 buf[188];

	flags = script;
	nflags = n;
	pos = 0;
	while (pos < nflags)
		CHECK(cxd2880_read_ts(dev, buf, sizeof(buf), 0) == 0);
}

int main(void)
{
	/* overflow 0x10, underflow 0x08 */
	static const u8 script[] = { 0, 0x10, 0x10, 0x10, 0, 0x10, 0x10, 0x08 };
	struct cxd2880_dev dev;
	struct cxd2880_ts_stats st;
	uint32_t events = 0;

	/* Caller-allocated ABI: appending a field here would break old binaries. */
	_Static_assert(sizeof(struct cxd2880_ts_stats) == 40,
		       "cxd2880_ts_stats layout is part of the ABI");

	init_dev(&dev);
	poll_all(&dev, script, sizeof(script));
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(cxd2880_get_ts_overflow_events(&dev, &events) == 0);
	CHECK(st.overflow == 5);
	CHECK(events == 2);
	CHECK(st.underflow == 1);

	/*
	 * A new stream clears the buffer and the counters: a flag that is
	 * still set at the first poll is a new event.
	 */
	{
		static const u8 again[] = { 0x10, 0x10 };

		dev.ts_started = 0;
		poll_all(&dev, again, sizeof(again));
	}
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(cxd2880_get_ts_overflow_events(&dev, &events) == 0);
	CHECK(st.overflow == 2);
	CHECK(events == 1);

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: ts overflow events\n");
	return 0;
}
