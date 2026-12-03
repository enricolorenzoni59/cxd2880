// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the SPI retry policy.
 *
 * The decision helper is driven with synthetic errno values, so the retry
 * classification and the backoff can be checked without a spidev node. What
 * remains hardware-only is the actual ioctl() transfer: a real EINTR/EIO from
 * the kernel, the chip-select timing across the command and data phases, and
 * the driver's buffer ceiling.
 */

#include <errno.h>
#include <stdio.h>

#include "cxd2880_spidev.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void check_transient(void)
{
	static const int transient[] = { EINTR, EIO, ETIMEDOUT, EAGAIN };
	size_t i;

	for (i = 0; i < sizeof(transient) / sizeof(transient[0]); i++) {
		unsigned int delay = 0;

		CHECK(cxd2880_spi_retry_decision(-transient[i], 1, 3,
						 &delay) == 1);
		CHECK(delay == CXD2880_SPI_RETRY_BACKOFF_MS);
	}
}

static void check_growing_backoff(void)
{
	unsigned int delay = 0;

	CHECK(cxd2880_spi_retry_decision(-EIO, 1, 3, &delay) == 1);
	CHECK(delay == 2);
	CHECK(cxd2880_spi_retry_decision(-EIO, 2, 3, &delay) == 1);
	CHECK(delay == 4);
	CHECK(cxd2880_spi_retry_decision(-EIO, 3, 3, &delay) == 0);

	/* The delay is capped for an implausibly high attempt count. */
	CHECK(cxd2880_spi_retry_decision(-EIO, 10, 20, &delay) == 1);
	CHECK(delay == CXD2880_SPI_RETRY_BACKOFF_MAX_MS);
}

static void check_permanent(void)
{
	static const int permanent[] = { EINVAL, ENOTSUP, ENODEV, ENOMEM };
	size_t i;

	for (i = 0; i < sizeof(permanent) / sizeof(permanent[0]); i++) {
		unsigned int delay = 1234;

		CHECK(cxd2880_spi_retry_decision(-permanent[i], 1, 3,
						 &delay) == 0);
		CHECK(delay == 1234);
	}
}

static void check_bounds(void)
{
	unsigned int delay = 0;

	/* Success is never retried, and a one-shot policy allows no retry. */
	CHECK(cxd2880_spi_retry_decision(0, 1, 3, &delay) == 0);
	CHECK(cxd2880_spi_retry_decision(-EIO, 1, 1, &delay) == 0);
	CHECK(cxd2880_spi_retry_decision(-EIO, 0, 0, &delay) == 0);

	/* A NULL delay pointer is allowed for callers that only want a yes/no. */
	CHECK(cxd2880_spi_retry_decision(-EIO, 1, 3, NULL) == 1);
}

int main(void)
{
	CHECK(CXD2880_SPI_DEFAULT_ATTEMPTS == 3);

	check_transient();
	check_growing_backoff();
	check_permanent();
	check_bounds();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: spi retry\n");
	return 0;
}
