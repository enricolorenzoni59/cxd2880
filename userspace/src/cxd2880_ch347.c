// SPDX-License-Identifier: GPL-2.0
/*
 * CH347 bulk SPI protocol. Configuration and USB interface details follow
 * Nicholas Chin's CH347 driver in flashrom (programmers/ch347_spi.c).
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <libusb.h>

#include "cxd2880_ch347.h"

#define CH347_VID 0x1a86
#define CH347T_PID 0x55db
#define CH347F_PID 0x55de
#define CH347_EP_OUT 0x06
#define CH347_EP_IN 0x86
#define CH347_HEADER 3
#define CH347_PAYLOAD 507
#define CH347_PACKET (CH347_HEADER + CH347_PAYLOAD)
#define CH347_SET_CONFIG 0xc0
#define CH347_SET_CS 0xc1
#define CH347_READ 0xc3
#define CH347_WRITE 0xc4
#define CH347_MAX_XFER 188000U /* Up to 1000 MPEG-TS packets. */
#define CH347_TIMEOUT_BASE_MS 1000U
#define CH347_TIMEOUT_MAX_MS 15000U

struct cxd2880_ch347 {
	libusb_context *context;
	libusb_device_handle *handle;
	int interface;
	int fault;
	unsigned int speed_hz;
};

unsigned int cxd2880_ch347_timeout_ms(unsigned int speed_hz,
				      unsigned int bytes)
{
	unsigned long long ms;

	if (!speed_hz)
		speed_hz = 30000000U;
	ms = (unsigned long long)bytes * 8ULL * 1000ULL / speed_hz;
	if (ms > CH347_TIMEOUT_MAX_MS - CH347_TIMEOUT_BASE_MS)
		return CH347_TIMEOUT_MAX_MS;
	return CH347_TIMEOUT_BASE_MS + (unsigned int)ms;
}

static int usb_error(int ret)
{
	switch (ret) {
	case LIBUSB_ERROR_ACCESS: return -EACCES;
	case LIBUSB_ERROR_NO_DEVICE: return -ENODEV;
	case LIBUSB_ERROR_BUSY: return -EBUSY;
	case LIBUSB_ERROR_TIMEOUT: return -ETIMEDOUT;
	case LIBUSB_ERROR_INTERRUPTED: return -EINTR;
	case LIBUSB_ERROR_NO_MEM: return -ENOMEM;
	default: return -EIO;
	}
}

static int send_packet(struct cxd2880_ch347 *usb, u8 *packet, int len)
{
	int transferred = 0;
	int ret = libusb_bulk_transfer(usb->handle, CH347_EP_OUT, packet, len,
				       &transferred, CH347_TIMEOUT_BASE_MS);

	if (ret)
		return usb_error(ret);
	return transferred == len ? 0 : -EIO;
}

/* Return the payload length of one reply, or a negative errno. */
static int receive_packet(struct cxd2880_ch347 *usb, u8 command, u8 *data,
			  unsigned int capacity)
{
	u8 packet[CH347_PACKET];
	unsigned int timeout = cxd2880_ch347_timeout_ms(usb->speed_hz,
							capacity);
	int transferred = 0;
	unsigned int len;
	int ret = libusb_bulk_transfer(usb->handle, CH347_EP_IN, packet,
				       sizeof(packet), &transferred, timeout);

	if (ret)
		return usb_error(ret);
	if (transferred <= CH347_HEADER || packet[0] != command)
		return -EIO;
	len = packet[1] | (packet[2] << 8);
	if (len != (unsigned int)(transferred - CH347_HEADER) || len > capacity)
		return -EIO;
	memcpy(data, packet + CH347_HEADER, len);
	return len;
}

static int send_with_ack(struct cxd2880_ch347 *usb, u8 *packet, int len)
{
	u8 status;
	int ret = send_packet(usb, packet, len);

	if (ret)
		return ret;
	ret = receive_packet(usb, packet[0], &status, sizeof(status));
	if (ret < 0)
		return ret;
	return status == 0 ? 0 : -EIO;
}

static int select_chip(struct cxd2880_ch347 *usb, int active)
{
	u8 packet[13] = {
		[0] = CH347_SET_CS,
		[1] = 10,
		[3] = active ? 0x80 : 0xc0, /* Change CS0, active low. */
	};

	return send_packet(usb, packet, sizeof(packet));
}

static int write_spi(struct cxd2880_ch347 *usb, const u8 *data, u32 size)
{
	u8 packet[CH347_PACKET];

	while (size > 0) {
		u32 len = size > CH347_PAYLOAD ? CH347_PAYLOAD : size;
		int ret;

		packet[0] = CH347_WRITE;
		packet[1] = len & 0xff;
		packet[2] = len >> 8;
		memcpy(packet + CH347_HEADER, data, len);
		ret = send_with_ack(usb, packet, CH347_HEADER + len);
		if (ret)
			return ret;
		data += len;
		size -= len;
	}
	return 0;
}

static int read_spi(struct cxd2880_ch347 *usb, u8 *data, u32 size)
{
	u8 command[] = { CH347_READ, 4, 0, size & 0xff, (size >> 8) & 0xff,
			(size >> 16) & 0xff, size >> 24 };
	int ret;

	if (!size)
		return 0;
	ret = send_packet(usb, command, sizeof(command));
	if (ret)
		return ret;
	/* One SPI read request can return several short USB packets. */
	while (size > 0) {
		ret = receive_packet(usb, CH347_READ, data, size);
		if (ret < 0)
			return ret;
		data += ret;
		size -= ret;
	}
	return 0;
}

static int configure_spi(struct cxd2880_ch347 *usb, u32 speed_hz);
static int open_bridge(struct cxd2880_ch347 *usb);

static int ch347_do_transfer(struct cxd2880_ch347 *usb, const u8 *tx,
			     u32 tx_size, u8 *rx, u32 rx_size)
{
	int ret, end;

	ret = select_chip(usb, 1);
	if (!ret)
		ret = write_spi(usb, tx, tx_size);
	if (!ret)
		ret = read_spi(usb, rx, rx_size);
	end = select_chip(usb, 0);

	return ret ? ret : end;
}

/*
 * A failed transfer can leave an unread reply or a stalled endpoint. Close
 * and reopen the bridge, reconfigure SPI and retry the transfer once. This is
 * the USB equivalent of the spidev retry; a second failure latches the fault.
 */
static int recover_bridge(struct cxd2880_ch347 *usb)
{
	int ret;

	if (usb->handle) {
		libusb_release_interface(usb->handle, usb->interface);
		libusb_close(usb->handle);
		usb->handle = NULL;
	}
	ret = open_bridge(usb);
	if (ret)
		return ret;
	/* Linux may bind ch341 to the interface; detach it before claiming. */
	(void)libusb_set_auto_detach_kernel_driver(usb->handle, 1);
	ret = libusb_claim_interface(usb->handle, usb->interface);
	if (ret) {
		libusb_close(usb->handle);
		usb->handle = NULL;
		return usb_error(ret);
	}
	ret = configure_spi(usb, usb->speed_hz);
	if (!ret)
		ret = select_chip(usb, 0);
	if (ret) {
		libusb_release_interface(usb->handle, usb->interface);
		libusb_close(usb->handle);
		usb->handle = NULL;
	}
	return ret;
}

static int ch347_transfer(struct cxd2880_spi *spi, const u8 *tx, u32 tx_size,
			  u8 *rx, u32 rx_size)
{
	struct cxd2880_ch347 *usb = spi->user;
	int ret;

	if (usb->fault)
		return usb->fault;
	if (tx_size > CH347_MAX_XFER || rx_size > CH347_MAX_XFER)
		return -EMSGSIZE;

	ret = ch347_do_transfer(usb, tx, tx_size, rx, rx_size);
	if (!ret)
		return 0;
	if (ret == -EINVAL || ret == -EMSGSIZE)
		return usb->fault = ret;

	usb->fault = ret;
	if (recover_bridge(usb) == 0) {
		ret = ch347_do_transfer(usb, tx, tx_size, rx, rx_size);
		usb->fault = ret;
	}
	return usb->fault;
}

static int ch347_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	return ch347_transfer(spi, data, size, NULL, 0);
}

static int configure_spi(struct cxd2880_ch347 *usb, u32 speed_hz)
{
	/* WCH configuration block for mode 0, MSB first, active-low CS. */
	u8 packet[29] = {
		[0] = CH347_SET_CONFIG,
		[1] = 26,
		[5] = 4,
		[6] = 1,
		[14] = 2,
		[19] = 7,
	};
	unsigned int divisor = 0;

	/* Use the fastest supported rate at or below the request. */
	while (divisor < 7 && (60000000U >> divisor) > speed_hz)
		divisor++;
	packet[15] = divisor << 3;
	usb->speed_hz = 60000000U >> divisor;
	return send_with_ack(usb, packet, sizeof(packet));
}

static int open_bridge(struct cxd2880_ch347 *usb)
{
	libusb_device **devices;
	libusb_device *match = NULL;
	ssize_t count = libusb_get_device_list(usb->context, &devices);
	int ret = -ENODEV;

	if (count < 0)
		return usb_error(count);

	for (ssize_t i = 0; i < count; i++) {
		struct libusb_device_descriptor desc;

		if (libusb_get_device_descriptor(devices[i], &desc) ||
		    desc.idVendor != CH347_VID ||
		    (desc.idProduct != CH347T_PID && desc.idProduct != CH347F_PID))
			continue;
		if (match) {
			ret = -EBUSY;
			goto out;
		}
		match = devices[i];
		usb->interface = desc.idProduct == CH347T_PID ? 2 : 4;
	}

	if (match) {
		ret = libusb_open(match, &usb->handle);
		if (ret)
			ret = usb_error(ret);
	}
out:
	libusb_free_device_list(devices, 1);
	return ret;
}

int cxd2880_ch347_open(struct cxd2880_spidev *sp, u32 speed_hz)
{
	struct cxd2880_ch347 *usb;
	int ret;

	if (!speed_hz)
		speed_hz = 50000000U;
	if (speed_hz < 468750U || speed_hz > 60000000U)
		return -EINVAL;

	usb = calloc(1, sizeof(*usb));
	if (!usb)
		return -ENOMEM;
	ret = libusb_init(&usb->context);
	if (ret) {
		ret = usb_error(ret);
		goto free_usb;
	}
	ret = open_bridge(usb);
	if (ret)
		goto exit_usb;

	/* Linux may bind ch341 to the interface; detach it before claiming. */
	(void)libusb_set_auto_detach_kernel_driver(usb->handle, 1);
	ret = libusb_claim_interface(usb->handle, usb->interface);
	if (ret) {
		ret = usb_error(ret);
		goto close_usb;
	}
	ret = configure_spi(usb, speed_hz);
	if (!ret)
		ret = select_chip(usb, 0);
	if (ret)
		goto release_usb;

	sp->ch347 = usb;
	sp->max_xfer = CH347_MAX_XFER;
	sp->spi.flags = usb->speed_hz;
	sp->spi.write = ch347_write;
	sp->spi.write_read = ch347_transfer;
	sp->spi.user = usb;
	return 0;

release_usb:
	libusb_release_interface(usb->handle, usb->interface);
close_usb:
	libusb_close(usb->handle);
exit_usb:
	libusb_exit(usb->context);
free_usb:
	free(usb);
	return ret;
}

void cxd2880_ch347_close(struct cxd2880_spidev *sp)
{
	struct cxd2880_ch347 *usb = sp->ch347;

	if (!usb)
		return;
	if (usb->handle) {
		libusb_release_interface(usb->handle, usb->interface);
		libusb_close(usb->handle);
	}
	libusb_exit(usb->context);
	free(usb);
	sp->ch347 = NULL;
}
