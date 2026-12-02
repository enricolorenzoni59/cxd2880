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
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/spi/spidev.h>
#endif

#include "cxd2880_spidev.h"

#define CXD2880_DEFAULT_SPEED_HZ 50000000U
#define CXD2880_SPIDEV_BUFSIZ (1U << 18)
#define CXD2880_SPIDEV_MIN_BUFSIZ 4096U

/* Newer than the header shipped by some distributions. */
#ifndef SPI_IOC_WR_BUFSIZ
#define SPI_IOC_WR_BUFSIZ _IOW(SPI_IOC_MAGIC, 7, __u32)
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

	if (ioctl(sp->fd, SPI_IOC_MESSAGE(1), &tr) < 0)
		return -errno;
	return 0;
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

	if (ioctl(sp->fd, SPI_IOC_MESSAGE(2), tr) < 0)
		return -errno;
	return 0;
#else
	(void)sp;
	(void)tx_data;
	(void)tx_size;
	(void)rx_data;
	(void)rx_size;
	return -ENOTSUP;
#endif
}

int cxd2880_spidev_open(struct cxd2880_spidev *sp, const char *path,
			u32 speed_hz)
{
	int fd;
#ifdef __linux__
	u8 mode = SPI_MODE_0;
	u8 bits = 8;
	u32 bufsiz = CXD2880_SPIDEV_BUFSIZ;
#endif

	if (!sp || !path)
		return -EINVAL;

	memset(sp, 0, sizeof(*sp));
	if (speed_hz == 0)
		speed_hz = CXD2880_DEFAULT_SPEED_HZ;

	fd = open(path, O_RDWR);
	if (fd < 0)
		return -errno;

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
	 * when the kernel offers the ioctl, and remember the ceiling either
	 * way so the caller never asks for more than one transfer can hold.
	 */
	sp->max_xfer = CXD2880_SPIDEV_MIN_BUFSIZ;
	if (ioctl(fd, SPI_IOC_WR_BUFSIZ, &bufsiz) == 0)
		sp->max_xfer = bufsiz;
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
	if (sp->fd > 0)
		close(sp->fd);
	sp->fd = -1;
}
