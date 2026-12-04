// SPDX-License-Identifier: GPL-2.0
/*
 * Transport selection for cxd2880_discover().
 *
 * The spidev paths cannot be created without root, and probing one needs a
 * real tuner. The CH347 transport is portable libusb, so a fake bridge can
 * answer the probe sequence in process: that covers the CH347 token, the
 * bus filter and the precedence of the CH347 path over the spidev glob.
 * The remaining cases assert that unknown spidev tokens and paths that do
 * not answer with a CXD2880 chip ID are not reported as tuners.
 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"

#ifdef CXD2880_HAVE_CH347
#include <libusb.h>

static unsigned char reply_command;
static unsigned int read_size;
static int reply_pending;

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
	static int bridge;

	*handle = (libusb_device_handle *)&bridge;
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

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	if (endpoint == 0x06) {
		switch (data[0]) {
		case 0xc0: /* configure SPI, expects a status byte */
		case 0xc4: /* SPI write, expects an ack */
			reply_command = data[0];
			reply_pending = 1;
			break;
		case 0xc3: /* SPI read: remember the requested length */
			reply_command = data[0];
			read_size = data[3] | (data[4] << 8) |
				    (data[5] << 16) | ((unsigned int)data[6] << 24);
			reply_pending = 1;
			break;
		default: /* chip select has no reply */
			reply_pending = 0;
			break;
		}
		*transferred = length;
		return 0;
	}

	assert(endpoint == 0x86);
	assert(reply_pending);
	if (reply_command == 0xc3) {
		assert((unsigned int)(length - 3) >= read_size);
		data[0] = reply_command;
		data[1] = read_size & 0xff;
		data[2] = read_size >> 8;
		/* Valid ES1.0x chip ID on every register read. */
		memset(data + 3, 0x62, read_size);
		*transferred = 3 + (int)read_size;
	} else {
		data[0] = reply_command;
		data[1] = 1;
		data[2] = 0;
		data[3] = 0;
		*transferred = 4;
	}
	reply_pending = 0;
	return 0;
}
#endif

static void check_invalid(void)
{
	char *paths[2];

	assert(cxd2880_discover(NULL, NULL, 1) == -EINVAL);
	assert(cxd2880_discover(NULL, paths, 0) == -EINVAL);
	paths[0] = NULL;
	paths[1] = NULL;
}

static void check_unknown_transport(void)
{
	char *paths[4] = { NULL, NULL, NULL, NULL };

	/* Unknown tokens must not select any spidev node. */
	assert(cxd2880_discover("/dev/spidev99.0", paths, 4) == 0);
	assert(cxd2880_discover("spi999", paths, 4) == 0);
	assert(cxd2880_discover("bogus", paths, 4) == 0);
	assert(paths[0] == NULL);
}

#ifdef CXD2880_HAVE_CH347
static void check_ch347(void)
{
	char *paths[2] = { NULL, NULL };

	/* The explicit token probes the bridge and returns its name. */
	assert(cxd2880_discover("ch347", paths, 2) == 1);
	assert(strcmp(paths[0], "ch347") == 0);
	free(paths[0]);

	/* A bus request for another transport must not fall back to CH347. */
	assert(cxd2880_discover("/dev/spidev99.0", paths, 2) == 0);

	/* With no bus filter the working CH347 comes first. */
	assert(cxd2880_discover(NULL, paths, 1) == 1);
	assert(strcmp(paths[0], "ch347") == 0);
	free(paths[0]);
}
#endif

int main(void)
{
	check_invalid();
	check_unknown_transport();
#ifdef CXD2880_HAVE_CH347
	check_ch347();
#endif
	puts("ok: discover transport selection");
	return 0;
}
