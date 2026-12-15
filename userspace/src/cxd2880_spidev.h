/* SPDX-License-Identifier: GPL-2.0 */
/* SPI transport handle shared by the spidev and CH347 backends. */

#ifndef CXD2880_SPIDEV_H
#define CXD2880_SPIDEV_H

#include "cxd2880_spi.h"

/* Defaults for a transient SPI transfer failure (one transfer, not a tune). */
#define CXD2880_SPI_DEFAULT_ATTEMPTS 3
#define CXD2880_SPI_RETRY_BACKOFF_MS 2
#define CXD2880_SPI_RETRY_BACKOFF_MAX_MS 20

/* Largest single spidev transfer the library asks for or trusts. */
#define CXD2880_SPIDEV_MAX_BUFSIZ (1U << 18)
#define CXD2880_SPIDEV_MIN_BUFSIZ 4096U
#define CXD2880_SPIDEV_PKT 188U

#ifdef CXD2880_HAVE_CH347
struct cxd2880_ch347;
#endif

struct cxd2880_spidev {
#ifdef CXD2880_HAVE_CH347
	struct cxd2880_ch347 *ch347;
#endif
	int fd;
	unsigned int max_xfer;	/* largest single read the driver accepts */
	unsigned int retry_attempts;
	struct cxd2880_spi spi;
};

/*
 * cxd2880_spi_retry_decision - classify a failed transfer for a retry.
 *
 * @err: the negative errno the transfer returned.
 * @attempt: 1-based number of the attempt that just failed.
 * @max_attempts: total attempts allowed, including the failed one.
 * @backoff_ms: receives the delay to wait before the next attempt.
 *
 * Only EINTR, EIO, ETIMEDOUT and EAGAIN are treated as transient. A bad
 * request (EINVAL, ENOTSUP) or a missing device (ENODEV) is never retried.
 *
 * Return: 1 to try again, 0 when the caller should fail with @err.
 */
int cxd2880_spi_retry_decision(int err, unsigned int attempt,
			       unsigned int max_attempts,
			       unsigned int *backoff_ms);

/*
 * cxd2880_spidev_trylock - take the exclusive advisory lock on an open fd.
 *
 * Return: 0 on success, -EBUSY when another caller holds the device, or the
 * negative errno from flock().
 */
int cxd2880_spidev_trylock(int fd);
int cxd2880_spidev_unlock(int fd);

/*
 * cxd2880_spidev_bufsiz_file - read a spidev bufsiz value from a sysfs file.
 *
 * Returns the transfer ceiling from @path clamped to
 * CXD2880_SPIDEV_MAX_BUFSIZ, or CXD2880_SPIDEV_MIN_BUFSIZ when the file is
 * missing or the value is not a usable transfer size (at least one packet).
 */
unsigned int cxd2880_spidev_bufsiz_file(const char *path);

int cxd2880_spidev_open(struct cxd2880_spidev *sp, const char *path,
			u32 speed_hz);
void cxd2880_spidev_close(struct cxd2880_spidev *sp);

#endif
