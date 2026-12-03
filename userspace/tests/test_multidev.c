// SPDX-License-Identifier: GPL-2.0
/*
 * Two devices in one process, over fake transports.
 *
 * The library keeps all per-tuner state in the handle, never in globals. This
 * test opens two handles, gives them different PID filters and TS payloads,
 * reads them interleaved and checks that counters and filters never leak from
 * one handle to the other. It is the host half of the two-HAT story; the
 * hardware run is tests/hw/two_streams.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

struct fake {
	unsigned int index;
	unsigned char pid_hi;
	unsigned int reads;
};

static int fake_io_read(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			u8 sub, u8 *data, u32 size)
{
	(void)io;
	memset(data, 0, size);
	if (tgt == CXD2880_IO_TGT_SYS && (sub == 0x10 || sub == 0x11))
		data[0] = 0x01;
	if (tgt == CXD2880_IO_TGT_DMD && sub == 0xb2)
		data[0] = 0x01;
	return 0;
}

static int fake_io_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			     u8 sub, u8 data)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	return 0;
}

static int fake_io_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			      u8 sub, const u8 *data, u32 size)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	(void)size;
	return 0;
}

static int fake_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	return 0;
}

static int fake_write_read(struct cxd2880_spi *spi, const u8 *tx,
			   u32 tx_size, u8 *rx, u32 rx_size)
{
	struct fake *f = spi->user;

	if (tx_size == 1 && tx[0] == 0x20 && rx_size == 2) {
		rx[0] = 0x00;
		rx[1] = 0x01;
		return 0;
	}
	if (tx_size == 3 && tx[0] == 0x10) {
		u32 i;

		for (i = 0; i + 188 <= rx_size; i += 188) {
			rx[i] = 0x47;
			rx[i + 1] = f->pid_hi;
			rx[i + 2] = (u8)(0x10 + f->index);
			rx[i + 3] = (u8)(f->reads++ & 0x0f);
		}
		return 0;
	}
	memset(rx, 0, rx_size);
	return 0;
}

static void init_dev(struct cxd2880_dev *dev, struct fake *f)
{
	memset(dev, 0, sizeof(*dev));
	memset(f, 0, sizeof(*f));
	dev->sp.fd = -1;
	dev->sp.max_xfer = 4096;
	dev->sp.spi.write = fake_write;
	dev->sp.spi.write_read = fake_write_read;
	dev->sp.spi.user = f;
	dev->sp.spi.flags = 50000000;
	dev->io.read_regs = fake_io_read;
	dev->io.write_reg = fake_io_write_reg;
	dev->io.write_regs = fake_io_write_regs;
}

int main(void)
{
	struct cxd2880_dev *a = calloc(1, sizeof(*a));
	struct cxd2880_dev *b = calloc(1, sizeof(*b));
	struct fake fa, fb;
	struct cxd2880_ts_stats sa, sb;
	struct cxd2880_pid_stats pa, pb;
	uint16_t apids[] = { 0x0100 };
	uint16_t bpids[] = { 0x0200 };
	unsigned char buf[188];
	ssize_t n;

	if (!a || !b)
		return 1;
	init_dev(a, &fa);
	init_dev(b, &fb);
	fa.pid_hi = 0x01;
	fb.pid_hi = 0x02;

	a->tnr.io = &a->io;
	b->tnr.io = &b->io;

	CHECK(cxd2880_set_pid_filter(a, apids, 1, 0) == 0);
	CHECK(cxd2880_set_pid_filter(b, bpids, 1, 0) == 0);

	/* Interleave reads: handle A must never see B's packets. */
	n = cxd2880_read_ts(a, buf, sizeof(buf), 0);
	CHECK(n == 188);
	CHECK(buf[1] == 0x01);
	n = cxd2880_read_ts(b, buf, sizeof(buf), 0);
	CHECK(n == 188);
	CHECK(buf[1] == 0x02);
	n = cxd2880_read_ts(a, buf, sizeof(buf), 0);
	CHECK(n == 188);
	CHECK(buf[1] == 0x01);

	CHECK(cxd2880_get_ts_stats(a, &sa) == 0);
	CHECK(cxd2880_get_ts_stats(b, &sb) == 0);
	CHECK(sa.packets == 2);
	CHECK(sb.packets == 1);
	CHECK(sa.starts == 1);
	CHECK(sb.starts == 1);

	CHECK(cxd2880_get_pid_stats(a, &pa) == 0);
	CHECK(cxd2880_get_pid_stats(b, &pb) == 0);
	CHECK(pa.count == 1 && pa.pid[0].pid == 0x0100);
	CHECK(pb.count == 1 && pb.pid[0].pid == 0x0200);
	CHECK(pa.total_packets == 2);
	CHECK(pb.total_packets == 1);

	/* Cancelling one handle must not cancel the other. */
	cxd2880_cancel(a);
	CHECK(cxd2880_read_ts(a, buf, sizeof(buf), 0) == -ECANCELED);
	n = cxd2880_read_ts(b, buf, sizeof(buf), 0);
	CHECK(n == 188);

	cxd2880_clear_pid_filter(a);
	cxd2880_clear_pid_filter(b);
	cxd2880_close(a);
	cxd2880_close(b);

	if (failures) {
		fprintf(stderr, "multidev: %d failure(s)\n", failures);
		return 1;
	}
	printf("ok: multidev\n");
	return 0;
}
