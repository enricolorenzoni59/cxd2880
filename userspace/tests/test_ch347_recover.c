// SPDX-License-Identifier: GPL-2.0
/*
 * CH347 recovery test: a transient bulk-read timeout must reopen the bridge
 * and retry the transfer once, rather than latching a fault.
 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <libusb.h>

#include "cxd2880_ch347.h"
#include "cxd2880_spidev.h"

static int opens;
static int releases;
static int fail_read;
static unsigned int read_left;
static unsigned char last_command;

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
	static int bridge;
	*handle = (libusb_device_handle *)&bridge;
	opens++;
	return 0;
}

int libusb_set_auto_detach_kernel_driver(libusb_device_handle *handle, int enable)
{
	return 0;
}

void libusb_close(libusb_device_handle *handle) { }

int libusb_claim_interface(libusb_device_handle *handle, int interface)
{
	return interface == 2 ? 0 : LIBUSB_ERROR_NOT_FOUND;
}

int libusb_release_interface(libusb_device_handle *handle, int interface)
{
	if (interface == 2)
		releases++;
	return interface == 2 ? 0 : LIBUSB_ERROR_NOT_FOUND;
}

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	if (endpoint == 0x06) {
		last_command = data[0];
		if (last_command == 0xc3)
			read_left = (unsigned int)data[3] |
				    ((unsigned int)data[4] << 8) |
				    ((unsigned int)data[5] << 16) |
				    ((unsigned int)data[6] << 24);
		*transferred = length;
		return 0;
	}

	assert(endpoint == 0x86);
	if (last_command == 0xc3 && read_left) {
		unsigned int n = read_left > 507 ? 507 : read_left;

		if (fail_read) {
			fail_read = 0;
			return LIBUSB_ERROR_TIMEOUT;
		}
		data[0] = 0xc3;
		data[1] = n & 0xff;
		data[2] = n >> 8;
		for (unsigned int i = 0; i < n; i++)
			data[3 + i] = 0x5a;
		*transferred = 3 + n;
		read_left -= n;
		return 0;
	}

	/* Status reply for a configuration, CS or write packet. */
	data[0] = last_command;
	data[1] = 1;
	data[2] = 0;
	data[3] = 0;
	*transferred = 4;
	return 0;
}

int main(void)
{
	static const u8 prefix[] = { 0x10, 0, 5 };
	struct cxd2880_spidev sp;
	u8 data[1000];
	int ret;

	fail_read = 1;
	opens = 0;
	releases = 0;
	assert(cxd2880_spidev_open(&sp, "ch347", 30000000U) == 0);
	ret = sp.spi.write_read(&sp.spi, prefix, sizeof(prefix), data,
				sizeof(data));
	assert(ret == 0);
	assert(opens == 2);	/* initial open plus the recovery reopen */
	assert(releases >= 1);
	for (unsigned int i = 0; i < sizeof(data); i++)
		assert(data[i] == 0x5a);
	cxd2880_spidev_close(&sp);

	puts("ok: CH347 recovery");
	return 0;
}
