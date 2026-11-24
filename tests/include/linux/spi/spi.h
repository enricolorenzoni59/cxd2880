/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal SPI core for the host tests: the test defines spi_setup(),
 * spi_sync() and spi_write_then_read() and decides the results.
 */
#ifndef CXD2880_TEST_LINUX_SPI_SPI_H
#define CXD2880_TEST_LINUX_SPI_SPI_H

#include <stdio.h>

#include <linux/types.h>

#define pr_err(fmt, ...) fprintf(stderr, fmt, ##__VA_ARGS__)

#define SPI_MODE_0 0x00
#define SPI_MODE_1 0x01
#define SPI_MODE_2 0x02
#define SPI_MODE_3 0x03

struct spi_device {
	u32 max_speed_hz;
	unsigned int mode;
	u8 bits_per_word;
};

struct spi_transfer {
	const void *tx_buf;
	void *rx_buf;
	unsigned int len;
};

#define CXD2880_TEST_SPI_MAX_TRANSFERS 4

struct spi_message {
	struct spi_transfer *transfers[CXD2880_TEST_SPI_MAX_TRANSFERS];
	unsigned int count;
};

#define spi_message_init(message) ((message)->count = 0)
#define spi_message_add_tail(transfer, message) \
	((message)->transfers[(message)->count++] = (transfer))

int spi_setup(struct spi_device *spi);
int spi_sync(struct spi_device *spi, struct spi_message *message);
int spi_write_then_read(struct spi_device *spi, const void *tx_buf,
			unsigned int n_tx, void *rx_buf, unsigned int n_rx);

#endif /* CXD2880_TEST_LINUX_SPI_SPI_H */
