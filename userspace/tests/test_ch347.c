// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <libusb.h>

#include "cxd2880_ch347.h"
#include "cxd2880_spidev.h"

static unsigned int step;
static unsigned int divisor;
static int malformed;
static int reopen_fails;

/* One CH347T with a claimed SPI interface. No real USB calls are made. */
int libusb_init(libusb_context **ctx) { *ctx = NULL; return 0; }
void libusb_exit(libusb_context *ctx) { }

ssize_t libusb_get_device_list(libusb_context *ctx, libusb_device ***list)
{
	static int bridge;
	static libusb_device *devices[2];

	devices[0] = (libusb_device *)&bridge;
	*list = devices;
	return 1;
}

void libusb_free_device_list(libusb_device **list, int unref_devices) { }

int libusb_get_device_descriptor(libusb_device *dev,
				 struct libusb_device_descriptor *desc)
{
	desc->idVendor = 0x1a86;
	desc->idProduct = 0x55db;
	return 0;
}

int libusb_open(libusb_device *dev, libusb_device_handle **handle)
{
	if (reopen_fails)
		return LIBUSB_ERROR_NO_DEVICE;
	*handle = NULL;
	return 0;
}

int libusb_set_auto_detach_kernel_driver(libusb_device_handle *handle, int enable)
{
	return 0;
}

void libusb_close(libusb_device_handle *handle) { }

int libusb_claim_interface(libusb_device_handle *handle, int interface)
{
	assert(interface == 2);
	return 0;
}

int libusb_release_interface(libusb_device_handle *handle, int interface)
{
	assert(interface == 2);
	return 0;
}

static void check_out(unsigned char *data, int length)
{
	static const unsigned char prefix[] = { 0xc4, 3, 0, 0x10, 0, 5 };
	static const unsigned char read[] = { 0xc3, 4, 0, 0xe8, 3, 0, 0 };

	switch (step) {
	case 0:
		assert(length == 29 && data[0] == 0xc0 && data[15] == divisor << 3);
		break;
	case 2:
	case 3:
	case 8:
	case 9:
		assert(length == 13 && data[0] == 0xc1);
		assert(data[3] == (step == 3 ? 0x80 : 0xc0));
		break;
	case 4:
		assert(length == sizeof(prefix) && !memcmp(data, prefix, length));
		break;
	case 6:
		assert(length == sizeof(read) && !memcmp(data, read, length));
		break;
	default:
		assert(0);
	}
}

static int reply_in(unsigned char *data, int length)
{
	unsigned int size;
	unsigned char command, payload = 0;

	assert(length >= 510);
	if (step == 1 || step == 5) {
		command = step == 1 ? 0xc0 : 0xc4;
		size = 1;
	} else {
		assert(step == 7 || step == 8);
		command = 0xc3;
		size = step == 7 ? 507 : 493;
		payload = step == 7 ? 0xa5 : 0x5a;
		if (malformed)
			size = 0;
	}

	data[0] = command;
	data[1] = size & 0xff;
	data[2] = size >> 8;
	memset(data + 3, payload, size);
	return 3 + size;
}

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	if (endpoint == 0x06) {
		check_out(data, length);
		*transferred = length;
	} else {
		assert(endpoint == 0x86);
		*transferred = reply_in(data, length);
	}

	step++;
	return 0;
}

static void test_read(u32 speed, unsigned int expected_divisor, int bad_reply)
{
	const u8 prefix[] = { 0x10, 0, 5 };
	struct cxd2880_spidev sp;
	u8 data[1000];
	int ret;

	step = 0;
	divisor = expected_divisor;
	malformed = bad_reply;
	reopen_fails = 0;
	assert(cxd2880_spidev_open(&sp, "ch347", speed) == 0);
	/* Fail the reopen in the malformed-reply test: the fault must latch. */
	reopen_fails = bad_reply;
	ret = sp.spi.write_read(&sp.spi, prefix, sizeof(prefix), data, sizeof(data));
	if (bad_reply) {
		assert(ret == -EIO && step == 9);
		assert(sp.spi.write_read(&sp.spi, prefix, sizeof(prefix), data,
					 sizeof(data)) == -EIO);
		assert(step == 9);
	} else {
		assert(ret == 0 && step == 10);
		for (unsigned int i = 0; i < sizeof(data); i++)
			assert(data[i] == (i < 507 ? 0xa5 : 0x5a));
	}
	cxd2880_spidev_close(&sp);
	reopen_fails = 0;
}

int main(void)
{
	struct cxd2880_spidev sp;

	assert(cxd2880_spidev_open(&sp, "ch347", 60000001U) == -EINVAL);
	assert(cxd2880_ch347_timeout_ms(937500U, 188000U) >= 2500U);
	assert(cxd2880_ch347_timeout_ms(30000000U, 188000U) < 1500U);
	assert(cxd2880_ch347_timeout_ms(0, 0) >= 1000U);
	test_read(0, 1, 0);
	test_read(60000000U, 0, 0);
	test_read(30000000U, 1, 1);
	puts("ok: CH347 burst reads");
	return 0;
}
