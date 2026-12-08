// SPDX-License-Identifier: GPL-2.0
/*
 * Scan identification over a fake transport.
 *
 * The PAT, the SDT, the NIT and the EIT for the first service arrive in one
 * read; the EIT for the second service only shows up in the next one. The
 * identification must not stop at the first EIT section, or the second
 * service loses its event even though it arrived inside the grace period.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_io.h"
#include "cxd2880_priv.h"
#include "cxd2880_psi.h"
#include "cxd2880_tnrdmd.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define MAX_PKTS 16

static uint8_t stream[MAX_PKTS][CXD2880_PSI_PKT_SIZE];
static size_t stream_len;
static size_t stream_pos;
static size_t stream_split;

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	(void)io;
	memset(data, 0, size);
	if (tgt == CXD2880_IO_TGT_SYS && sub == 0xfd && size >= 1)
		data[0] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	(void)size;
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	return 0;
}

/*
 * The SPI transport exposes the queued packets only up to stream_split, so
 * the first read ends after the first batch. The rest becomes visible on the
 * following information read, as it would on a live multiplex.
 */
static int fake_spi_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	return 0;
}

static int fake_spi_write_read(struct cxd2880_spi *spi, const u8 *tx,
			       u32 tx_size, u8 *rx, u32 rx_size)
{
	size_t left;
	size_t i, n;

	(void)spi;
	left = stream_pos < stream_split ? stream_split - stream_pos :
					   stream_len - stream_pos;
	if (tx_size == 1 && tx[0] == 0x20) {
		if (rx_size < 2)
			return -EINVAL;
		rx[0] = (u8)((left >> 8) & 0x07);
		rx[1] = (u8)(left & 0xff);
		return 0;
	}
	if (tx_size == 3 && tx[0] == 0x10) {
		size_t want = ((size_t)tx[1] << 8) | tx[2];

		n = rx_size / CXD2880_PSI_PKT_SIZE;
		if (n > want)
			n = want;
		if (n > left)
			n = left;
		for (i = 0; i < n; i++)
			memcpy(rx + i * CXD2880_PSI_PKT_SIZE,
			       stream[stream_pos + i], CXD2880_PSI_PKT_SIZE);
		stream_pos += n;
		return 0;
	}
	return -EINVAL;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->sp.max_xfer = 1u << 18;
	dev->sp.spi.write = fake_spi_write;
	dev->sp.spi.write_read = fake_spi_write_read;
	dev->io.read_regs = fake_read_regs;
	dev->io.write_regs = fake_write_regs;
	dev->io.write_reg = fake_write_reg;
	dev->tnr.io = &dev->io;
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = CXD2880_TNRDMD_STATE_ACTIVE;
	dev->ts_started = 1;
}

static void make_packet(uint8_t *pkt, int pid, int pusi,
			const uint8_t *payload, size_t plen)
{
	size_t off = 4;

	memset(pkt, 0xff, CXD2880_PSI_PKT_SIZE);
	pkt[0] = 0x47;
	pkt[1] = (uint8_t)((pusi ? 0x40 : 0) | ((pid >> 8) & 0x1f));
	pkt[2] = (uint8_t)(pid & 0xff);
	pkt[3] = 0x10;			/* payload only, continuity 0 */
	if (pusi) {
		pkt[4] = 0;		/* pointer field */
		off = 5;
	}
	if (plen > CXD2880_PSI_PKT_SIZE - off)
		plen = CXD2880_PSI_PKT_SIZE - off;
	memcpy(pkt + off, payload, plen);
}

static size_t build_pat(uint8_t *sec, int tsid, int nit_pid, int pmt_pid)
{
	size_t slen = 9 + 8;		/* 2 programs, CRC */

	sec[0] = 0x00;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = 0;
	sec[9] = 0;
	sec[10] = (uint8_t)(0xe0 | ((nit_pid >> 8) & 0x1f));
	sec[11] = (uint8_t)(nit_pid & 0xff);
	sec[12] = 0;
	sec[13] = 1;
	sec[14] = (uint8_t)(0xe0 | ((pmt_pid >> 8) & 0x1f));
	sec[15] = (uint8_t)(pmt_pid & 0xff);
	memset(sec + 16, 0, 4);		/* CRC is not validated */
	return 3 + slen;
}

static size_t build_nit(uint8_t *sec, int network_id)
{
	size_t slen = 11;		/* no descriptors, CRC */

	sec[0] = 0x40;
	sec[1] = (uint8_t)(0xf0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(network_id >> 8);
	sec[4] = (uint8_t)(network_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = 0xf0;
	sec[9] = 0;
	memset(sec + 10, 0, 4);
	return 14;
}

static size_t build_sdt(uint8_t *sec, int tsid, int onid, const int *ids,
			size_t n)
{
	size_t body = 5 * n;
	size_t slen = 12 + body;
	size_t p = 11;
	size_t i;

	sec[0] = 0x42;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(onid >> 8);
	sec[9] = (uint8_t)(onid & 0xff);
	sec[10] = 0xff;
	for (i = 0; i < n; i++) {
		sec[p++] = (uint8_t)(ids[i] >> 8);
		sec[p++] = (uint8_t)(ids[i] & 0xff);
		sec[p++] = 0xfc;
		sec[p++] = 0x80;
		sec[p++] = 0;
	}
	memset(sec + p, 0, 4);
	return p + 4;
}

static size_t add_short_event_desc(uint8_t *out, const char *name)
{
	size_t nn = strlen(name);
	size_t p = 0;

	out[p++] = 0x4d;
	out[p++] = (uint8_t)(5 + nn);
	memcpy(out + p, "eng", 3);
	p += 3;
	out[p++] = (uint8_t)nn;
	memcpy(out + p, name, nn);
	p += nn;
	out[p++] = 0;
	return p;
}

static size_t build_eit(uint8_t *sec, int service_id, int table_id,
			int tsid, int onid, const uint8_t *descs, size_t ndesc)
{
	size_t body = 12 + ndesc;
	size_t slen = 15 + body;
	size_t p = 14;

	sec[0] = (uint8_t)table_id;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(service_id >> 8);
	sec[4] = (uint8_t)(service_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(tsid >> 8);
	sec[9] = (uint8_t)(tsid & 0xff);
	sec[10] = (uint8_t)(onid >> 8);
	sec[11] = (uint8_t)(onid & 0xff);
	sec[12] = 0;
	sec[13] = (uint8_t)table_id;
	sec[p++] = 0;
	sec[p++] = 1;
	memset(sec + p, 0, 5);		/* start time */
	p += 5;
	memset(sec + p, 0, 3);		/* duration */
	p += 3;
	sec[p++] = 0x80 | ((ndesc >> 8) & 0x0f);
	sec[p++] = (uint8_t)(ndesc & 0xff);
	memcpy(sec + p, descs, ndesc);
	p += ndesc;
	memset(sec + p, 0, 4);
	return p + 4;
}

/* An EIT section with only the header and the CRC: no event loop. */
static size_t build_eit_empty(uint8_t *sec, int service_id, int table_id,
			      int tsid, int onid)
{
	size_t slen = 15;
	size_t p = 14;

	sec[0] = (uint8_t)table_id;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(service_id >> 8);
	sec[4] = (uint8_t)(service_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(tsid >> 8);
	sec[9] = (uint8_t)(tsid & 0xff);
	sec[10] = (uint8_t)(onid >> 8);
	sec[11] = (uint8_t)(onid & 0xff);
	sec[12] = 0;
	sec[13] = (uint8_t)table_id;
	memset(sec + p, 0, 4);
	return p + 4;
}

/* Append one whole section as its own TS packet. */
static void queue_section(int pid, const uint8_t *sec, size_t len)
{
	CHECK(stream_len < MAX_PKTS);
	make_packet(stream[stream_len++], pid, 1, sec, len);
}

static void check_eit_second_service_later_read(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_scan_result r;
	uint8_t sec[256], descs[64];
	int ids[2] = { 1, 2 };
	size_t dlen;

	memset(stream, 0, sizeof(stream));
	stream_len = 0;
	stream_pos = 0;
	stream_split = 0;

	queue_section(0x0000, sec, build_pat(sec, 0x0101, 0x0010, 0x0100));
	queue_section(0x0011, sec, build_sdt(sec, 0x0101, 0x0202, ids, 2));
	queue_section(0x0010, sec, build_nit(sec, 0x0202));

	dlen = add_short_event_desc(descs, "One Now");
	queue_section(0x0012, sec,
		      build_eit(sec, 1, 0x4e, 0x0101, 0x0202, descs, dlen));
	stream_split = stream_len;

	dlen = add_short_event_desc(descs, "Two Now");
	queue_section(0x0012, sec,
		      build_eit(sec, 2, 0x4e, 0x0101, 0x0202, descs, dlen));

	init_dev(&dev);
	memset(&r, 0, sizeof(r));
	r.ts_lock = 1;
	cxd2880_scan_identify(&dev, &r, 3000);

	CHECK(r.tsid == 0x0101);
	CHECK(r.onid == 0x0202);
	CHECK(dev.scan_service_count == 2);
	CHECK(dev.scan_services[0].service_id == 1);
	CHECK(dev.scan_services[0].has_event);
	CHECK(strcmp(dev.scan_services[0].event_name, "One Now") == 0);
	CHECK(dev.scan_services[1].service_id == 2);
	CHECK(dev.scan_services[1].has_event);
	CHECK(strcmp(dev.scan_services[1].event_name, "Two Now") == 0);
	CHECK(stream_pos == stream_len);	/* the later read was collected */
}

/*
 * A service can send an EIT section with no events. Receiving it still
 * covers the service, so identification must finish after the first read
 * instead of waiting the full EIT grace and reading the later batch.
 */
static void check_empty_eit_completes_identification(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_scan_result r;
	uint8_t sec[256], descs[64];
	int ids[2] = { 1, 2 };
	size_t dlen;

	memset(stream, 0, sizeof(stream));
	stream_len = 0;
	stream_pos = 0;
	stream_split = 0;

	queue_section(0x0000, sec, build_pat(sec, 0x0101, 0x0010, 0x0100));
	queue_section(0x0011, sec, build_sdt(sec, 0x0101, 0x0202, ids, 2));
	queue_section(0x0010, sec, build_nit(sec, 0x0202));
	queue_section(0x0012, sec,
		      build_eit_empty(sec, 1, 0x4e, 0x0101, 0x0202));
	queue_section(0x0012, sec,
		      build_eit_empty(sec, 2, 0x4e, 0x0101, 0x0202));
	stream_split = stream_len;

	dlen = add_short_event_desc(descs, "Too Late");
	queue_section(0x0012, sec,
		      build_eit(sec, 1, 0x4e, 0x0101, 0x0202, descs, dlen));

	init_dev(&dev);
	memset(&r, 0, sizeof(r));
	r.ts_lock = 1;
	cxd2880_scan_identify(&dev, &r, 3000);

	CHECK(stream_pos == stream_split);	/* no grace wait, no extra read */
	CHECK(dev.scan_service_count == 2);
	CHECK(!dev.scan_services[0].has_event);
	CHECK(!dev.scan_services[1].has_event);
}

int main(void)
{
	check_eit_second_service_later_read();
	check_empty_eit_completes_identification();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: identify\n");
	return 0;
}
