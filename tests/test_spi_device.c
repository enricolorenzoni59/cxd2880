// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <linux/spi/spi.h>

#include "cxd2880_spi_device.h"

int cxd2880_test_spi_setup_result;
int cxd2880_test_spi_sync_result;
int cxd2880_test_spi_write_read_result;
int cxd2880_test_spi_sync_calls;
int cxd2880_test_spi_write_read_calls;
u32 cxd2880_test_spi_last_len;
u32 cxd2880_test_spi_last_tx_size;
u32 cxd2880_test_spi_last_rx_size;

int spi_setup(struct spi_device *spi)
{
	(void)spi;
	return cxd2880_test_spi_setup_result;
}

int spi_sync(struct spi_device *spi, struct spi_message *message)
{
	(void)spi;
	cxd2880_test_spi_sync_calls++;
	cxd2880_test_spi_last_len = message->transfers[0]->len;
	return cxd2880_test_spi_sync_result;
}

int spi_write_then_read(struct spi_device *spi, const void *tx_buf,
			unsigned int n_tx, void *rx_buf, unsigned int n_rx)
{
	(void)spi;
	(void)tx_buf;
	(void)rx_buf;
	cxd2880_test_spi_write_read_calls++;
	cxd2880_test_spi_last_tx_size = n_tx;
	cxd2880_test_spi_last_rx_size = n_rx;
	return cxd2880_test_spi_write_read_result;
}

static void reset_stubs(void)
{
	cxd2880_test_spi_setup_result = 0;
	cxd2880_test_spi_sync_result = 0;
	cxd2880_test_spi_write_read_result = 0;
	cxd2880_test_spi_sync_calls = 0;
	cxd2880_test_spi_write_read_calls = 0;
	cxd2880_test_spi_last_len = 0;
	cxd2880_test_spi_last_tx_size = 0;
	cxd2880_test_spi_last_rx_size = 0;
}

static void test_initialize(void)
{
	struct cxd2880_spi_device device;
	struct spi_device spi;
	int mode;

	memset(&device, 0, sizeof(device));
	memset(&spi, 0, sizeof(spi));
	device.spi = &spi;

	reset_stubs();
	for (mode = CXD2880_SPI_MODE_0; mode <= CXD2880_SPI_MODE_3; mode++) {
		spi.mode = 0xff;
		assert(cxd2880_spi_device_initialize(&device, mode, 55000000) == 0);
		assert(spi.mode == (unsigned int)mode);
		assert(spi.max_speed_hz == 55000000);
		assert(spi.bits_per_word == 8);
	}

	reset_stubs();
	spi.mode = 0xff;
	assert(cxd2880_spi_device_initialize(&device, CXD2880_SPI_MODE_3 + 1,
					     1000) == -EINVAL);
	assert(spi.mode == 0xff);

	reset_stubs();
	cxd2880_test_spi_setup_result = -EBUSY;
	assert(cxd2880_spi_device_initialize(&device, CXD2880_SPI_MODE_0,
					     1000) == -EINVAL);
}

static void test_create_spi(void)
{
	struct cxd2880_spi_device device;
	struct cxd2880_spi spi;

	memset(&device, 0, sizeof(device));
	memset(&spi, 0, sizeof(spi));

	assert(cxd2880_spi_device_create_spi(NULL, &device) == -EINVAL);
	assert(cxd2880_spi_device_create_spi(&spi, NULL) == -EINVAL);
	assert(cxd2880_spi_device_create_spi(&spi, &device) == 0);
	assert(spi.read == NULL);
	assert(spi.write != NULL);
	assert(spi.write_read != NULL);
	assert(spi.flags == 0);
	assert(spi.user == &device);
}

static void test_write(void)
{
	struct cxd2880_spi_device device;
	struct cxd2880_spi spi;
	u8 data[4] = { 0x0a, 0x00, 0x00, 0x00 };

	memset(&device, 0, sizeof(device));
	memset(&spi, 0, sizeof(spi));
	assert(cxd2880_spi_device_create_spi(&spi, &device) == 0);

	reset_stubs();
	assert(spi.write(NULL, data, sizeof(data)) == -EINVAL);
	assert(spi.write(&spi, NULL, sizeof(data)) == -EINVAL);
	assert(spi.write(&spi, data, 0) == -EINVAL);

	spi.user = NULL;
	assert(spi.write(&spi, data, sizeof(data)) == -EINVAL);
	spi.user = &device;

	reset_stubs();
	assert(spi.write(&spi, data, sizeof(data)) == 0);
	assert(cxd2880_test_spi_sync_calls == 1);
	assert(cxd2880_test_spi_last_len == sizeof(data));

	reset_stubs();
	cxd2880_test_spi_sync_result = -EIO;
	assert(spi.write(&spi, data, sizeof(data)) == -EIO);
}

static void test_write_read(void)
{
	struct cxd2880_spi_device device;
	struct cxd2880_spi spi;
	u8 tx[4] = { 0x0b, 0x00, 0x00, 0x00 };
	u8 rx[2] = { 0 };

	memset(&device, 0, sizeof(device));
	memset(&spi, 0, sizeof(spi));
	assert(cxd2880_spi_device_create_spi(&spi, &device) == 0);

	reset_stubs();
	assert(spi.write_read(NULL, tx, sizeof(tx), rx, sizeof(rx)) == -EINVAL);
	assert(spi.write_read(&spi, NULL, sizeof(tx), rx, sizeof(rx)) == -EINVAL);
	assert(spi.write_read(&spi, tx, 0, rx, sizeof(rx)) == -EINVAL);
	assert(spi.write_read(&spi, tx, sizeof(tx), NULL, sizeof(rx)) == -EINVAL);
	assert(spi.write_read(&spi, tx, sizeof(tx), rx, 0) == -EINVAL);

	spi.user = NULL;
	assert(spi.write_read(&spi, tx, sizeof(tx), rx, sizeof(rx)) == -EINVAL);
	spi.user = &device;

	reset_stubs();
	assert(spi.write_read(&spi, tx, sizeof(tx), rx, sizeof(rx)) == 0);
	assert(cxd2880_test_spi_write_read_calls == 1);
	assert(cxd2880_test_spi_last_tx_size == sizeof(tx));
	assert(cxd2880_test_spi_last_rx_size == sizeof(rx));

	reset_stubs();
	cxd2880_test_spi_write_read_result = -EIO;
	assert(spi.write_read(&spi, tx, sizeof(tx), rx, sizeof(rx)) == -EIO);
}

int main(void)
{
	test_initialize();
	test_create_spi();
	test_write();
	test_write_read();
	puts("SPI device tests passed.");
	return 0;
}
