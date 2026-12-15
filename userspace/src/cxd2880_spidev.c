// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_spidev.c - SPI transfers over /dev/spidevB.C.
 *
 * The Sony part uses SPI mode 0, 8 bits per word, and the board caps the bus
 * at 50 MHz. Reads are a command/address write immediately followed by the
 * data read, with the chip select held low across both transfers.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/spi/spidev.h>
#endif

#include "cxd2880_spidev.h"
#ifdef CXD2880_HAVE_CH347
#include "cxd2880_ch347.h"
#endif

#define CXD2880_DEFAULT_SPEED_HZ 50000000U

/* Newer than the header shipped by some distributions. */
#ifndef SPI_IOC_WR_BUFSIZ
#define SPI_IOC_WR_BUFSIZ _IOW(SPI_IOC_MAGIC, 7, __u32)
#endif

static int cxd2880_spi_transient(int err)
{
	switch (err) {
	case -EINTR:
	case -EIO:
	case -ETIMEDOUT:
	case -EAGAIN:
		return 1;
	default:
		return 0;
	}
}

int cxd2880_spi_retry_decision(int err, unsigned int attempt,
			       unsigned int max_attempts,
			       unsigned int *backoff_ms)
{
	unsigned int delay;
	unsigned int i;

	if (err >= 0 || !cxd2880_spi_transient(err))
		return 0;
	if (max_attempts < 2 || attempt >= max_attempts)
		return 0;

	/* Exponential backoff, short and capped: 2, 4, 8, 16, 20 ms. */
	delay = CXD2880_SPI_RETRY_BACKOFF_MS;
	for (i = 1; i < attempt && delay < CXD2880_SPI_RETRY_BACKOFF_MAX_MS; i++)
		delay *= 2;
	if (delay > CXD2880_SPI_RETRY_BACKOFF_MAX_MS)
		delay = CXD2880_SPI_RETRY_BACKOFF_MAX_MS;
	if (backoff_ms)
		*backoff_ms = delay;
	return 1;
}

#ifdef __linux__
static void cxd2880_spi_backoff(unsigned int ms)
{
	struct timespec ts = {
		.tv_sec = (time_t)(ms / 1000),
		.tv_nsec = (long)(ms % 1000) * 1000000L,
	};

	while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
		;
}
#endif

static int cxd2880_spidev_write(struct cxd2880_spi *spi,
				const u8 *data, u32 size)
{
	struct cxd2880_spidev *sp = spi->user;
#ifdef __linux__
	struct spi_ioc_transfer tr = {
		.tx_buf = (unsigned long)data,
		.len = size,
		.speed_hz = spi->flags,
		.bits_per_word = 8,
	};
	unsigned int attempt;

	for (attempt = 1; ; attempt++) {
		unsigned int backoff = 0;
		int err;

		if (ioctl(sp->fd, SPI_IOC_MESSAGE(1), &tr) >= 0)
			return 0;
		err = -errno;
		if (!cxd2880_spi_retry_decision(err, attempt,
						 sp->retry_attempts,
						 &backoff))
			return err;
		cxd2880_spi_backoff(backoff);
	}
#else
	(void)sp;
	(void)data;
	(void)size;
	return -ENOTSUP;
#endif
}

static int cxd2880_spidev_write_read(struct cxd2880_spi *spi,
				     const u8 *tx_data, u32 tx_size,
				     u8 *rx_data, u32 rx_size)
{
	struct cxd2880_spidev *sp = spi->user;
#ifdef __linux__
	struct spi_ioc_transfer tr[2] = {
		{
			.tx_buf = (unsigned long)tx_data,
			.len = tx_size,
			.speed_hz = spi->flags,
			.bits_per_word = 8,
		},
		{
			.rx_buf = (unsigned long)rx_data,
			.len = rx_size,
			.speed_hz = spi->flags,
			.bits_per_word = 8,
		},
	};
	unsigned int attempt;

	for (attempt = 1; ; attempt++) {
		unsigned int backoff = 0;
		int err;

		if (ioctl(sp->fd, SPI_IOC_MESSAGE(2), tr) >= 0)
			return 0;
		err = -errno;
		if (!cxd2880_spi_retry_decision(err, attempt,
						 sp->retry_attempts,
						 &backoff))
			return err;
		cxd2880_spi_backoff(backoff);
	}
#else
	(void)sp;
	(void)tx_data;
	(void)tx_size;
	(void)rx_data;
	(void)rx_size;
	return -ENOTSUP;
#endif
}

int cxd2880_spidev_trylock(int fd)
{
	if (flock(fd, LOCK_EX | LOCK_NB) == 0)
		return 0;
	if (errno == EWOULDBLOCK || errno == EAGAIN)
		return -EBUSY;
	return -errno;
}

int cxd2880_spidev_unlock(int fd)
{
	return flock(fd, LOCK_UN) == 0 ? 0 : -errno;
}

unsigned int cxd2880_spidev_bufsiz_file(const char *path)
{
	FILE *f;
	char line[32];
	const char *p;
	char *end;
	unsigned long v;

	if (!path)
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	f = fopen(path, "r");
	if (!f)
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	if (!fgets(line, sizeof(line), f)) {
		fclose(f);
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	}
	fclose(f);

	p = line;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '-' || *p == '\0')
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	errno = 0;
	v = strtoul(p, &end, 0);
	if (errno || end == p)
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
		end++;
	if (*end != '\0' || v < CXD2880_SPIDEV_PKT)
		return CXD2880_SPIDEV_MIN_BUFSIZ;
	if (v > CXD2880_SPIDEV_MAX_BUFSIZ)
		return CXD2880_SPIDEV_MAX_BUFSIZ;
	return (unsigned int)v;
}

int cxd2880_spidev_open(struct cxd2880_spidev *sp, const char *path,
			u32 speed_hz)
{
	int fd;
#ifdef __linux__
	u8 mode = SPI_MODE_0;
	u8 bits = 8;
	u32 bufsiz = CXD2880_SPIDEV_MAX_BUFSIZ;
#endif

	if (!sp || !path)
		return -EINVAL;

	memset(sp, 0, sizeof(*sp));
	sp->fd = -1;
#ifdef CXD2880_HAVE_CH347
	if (strcmp(path, CXD2880_CH347_PATH) == 0)
		return cxd2880_ch347_open(sp, speed_hz);
#endif
	sp->retry_attempts = CXD2880_SPI_DEFAULT_ATTEMPTS;
	if (speed_hz == 0)
		speed_hz = CXD2880_DEFAULT_SPEED_HZ;

	fd = open(path, O_RDWR);
	if (fd < 0)
		return -errno;

	/* One writer per tuner: a second open fails fast with -EBUSY. */
	{
		int lock = cxd2880_spidev_trylock(fd);

		if (lock) {
			close(fd);
			return lock;
		}
	}

#ifdef __linux__
	if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
	    ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
	    ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed_hz) < 0) {
		int err = -errno;

		close(fd);
		return err;
	}

	/*
	 * The default spidev buffer is 4 KiB. Enlarge it for a full TS block
	 * when the kernel offers the ioctl; otherwise honour the bufsiz
	 * module parameter, which may have been raised on the command line or
	 * in modprobe.d. The caller never asks for more than one transfer can
	 * hold.
	 */
	if (ioctl(fd, SPI_IOC_WR_BUFSIZ, &bufsiz) == 0)
		sp->max_xfer = bufsiz;
	else
		sp->max_xfer = cxd2880_spidev_bufsiz_file(
			"/sys/module/spidev/parameters/bufsiz");
#else
	sp->max_xfer = CXD2880_SPIDEV_MIN_BUFSIZ;
#endif

	sp->fd = fd;
	sp->spi.read = NULL;
	sp->spi.write = cxd2880_spidev_write;
	sp->spi.write_read = cxd2880_spidev_write_read;
	sp->spi.flags = speed_hz;
	sp->spi.user = sp;

	return 0;
}

void cxd2880_spidev_close(struct cxd2880_spidev *sp)
{
	if (!sp)
		return;

#ifdef CXD2880_HAVE_CH347
	if (sp->ch347) {
		cxd2880_ch347_close(sp);
		return;
	}
#endif
	if (sp->fd > 0)
		close(sp->fd);
	sp->fd = -1;
}
