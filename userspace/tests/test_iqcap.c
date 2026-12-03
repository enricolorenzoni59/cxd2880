// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the I/Q capture port.
 *
 * The pure parser/decoder/formatter are checked directly. The device capture
 * runs against a fake cxd2880_io, so no tuner is needed.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880_iqcap.h"
#include "cxd2880_priv.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* ------------------------------------------------------------------ */
/* Pure helpers                                                        */
/* ------------------------------------------------------------------ */

static void check_parse_samples(void)
{
	uint32_t n = 0;

	CHECK(cxd2880_iqcap_parse_samples("1", &n) == 0 && n == 1);
	CHECK(cxd2880_iqcap_parse_samples("262144", &n) == 0 &&
	      n == CXD2880_IQCAP_MAX_SAMPLES);
	CHECK(cxd2880_iqcap_parse_samples("0x100", &n) == 0 && n == 256);

	CHECK(cxd2880_iqcap_parse_samples("0", &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples("262145", &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples("-1", &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples("12x", &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples("", &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples(NULL, &n) == -EINVAL);
	CHECK(cxd2880_iqcap_parse_samples("1", NULL) == -EINVAL);
}

static void check_decode_encode(void)
{
	struct cxd2880_iqcap_record rec;
	uint8_t data[4];
	uint8_t raw[CXD2880_IQCAP_RECORD_SIZE];

	CHECK(cxd2880_iqcap_s12(0x00, 0x00) == 0);
	CHECK(cxd2880_iqcap_s12(0x07, 0xff) == 2047);
	CHECK(cxd2880_iqcap_s12(0x08, 0x00) == -2048);
	CHECK(cxd2880_iqcap_s12(0x0f, 0xff) == -1);
	CHECK(cxd2880_iqcap_s12(0x0f, 0x00) == -256);
	/* The high nibble of the first byte is not part of the sample. */
	CHECK(cxd2880_iqcap_s12(0xf7, 0xff) == 2047);

	data[0] = 0x08;
	data[1] = 0x00;
	data[2] = 0x07;
	data[3] = 0xff;
	cxd2880_iqcap_decode(&rec, 0x11223344, data);
	CHECK(rec.t_ns == 0x11223344);
	CHECK(rec.i == -2048);
	CHECK(rec.q == 2047);

	cxd2880_iqcap_encode(raw, &rec);
	CHECK(raw[0] == 0x44 && raw[1] == 0x33 && raw[2] == 0x22 &&
	      raw[3] == 0x11);
	CHECK(raw[4] == 0x00 && raw[5] == 0xf8);
	CHECK(raw[6] == 0xff && raw[7] == 0x07);

	rec.t_ns = 1;
	rec.i = -2;
	rec.q = 0x1234;
	cxd2880_iqcap_encode(raw, &rec);
	CHECK(raw[0] == 1 && raw[1] == 0 && raw[2] == 0 && raw[3] == 0);
	CHECK(raw[4] == 0xfe && raw[5] == 0xff);
	CHECK(raw[6] == 0x34 && raw[7] == 0x12);
}

static void check_format_json(void)
{
	struct cxd2880_iqcap_summary s;
	char buf[128];

	memset(&s, 0, sizeof(s));
	s.requested = 300;
	s.captured = 256;
	s.bytes = 2048;
	s.cancelled = 1;

	CHECK(cxd2880_iqcap_format_json(buf, sizeof(buf), &s) == 0);
	CHECK(strcmp(buf,
		     "{\"requested\":300,\"captured\":256,\"bytes\":2048,"
		     "\"cancelled\":true}\n") == 0);

	s.cancelled = 0;
	CHECK(cxd2880_iqcap_format_json(buf, sizeof(buf), &s) == 0);
	CHECK(strstr(buf, "\"cancelled\":false") != NULL);

	CHECK(cxd2880_iqcap_format_json(buf, 8, &s) == -ENOSPC);
	CHECK(cxd2880_iqcap_format_json(buf, sizeof(buf), NULL) == -EINVAL);
	CHECK(cxd2880_iqcap_format_json(NULL, sizeof(buf), &s) == -EINVAL);
}

/* ------------------------------------------------------------------ */
/* Device capture over a fake register transport                       */
/* ------------------------------------------------------------------ */

struct fake_io {
	struct cxd2880_dev *dev;
	int sys_bank;
	int dmd_bank;
	int reads;
	int writes;
	int bank_selects;
	int last_addr;
	int fail_read_at;	/* 1-based read number that returns -EIO */
	int fail_bank_at;	/* 1-based bank select that returns -EIO */
	int cancel_at;		/* 1-based read that requests cancellation */
};

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	struct fake_io *f = io->user;
	int idx = f->reads;
	int i, q;
	unsigned int raw_i, raw_q;

	f->last_addr = sub;
	f->reads++;

	if (f->fail_read_at && f->reads == f->fail_read_at)
		return -EIO;

	if (f->cancel_at && f->reads == f->cancel_at)
		cxd2880_iqcap_cancel(f->dev);

	i = (idx % 2048) - 1024;
	q = 1024 - (idx % 2048);
	raw_i = (unsigned int)i & 0xfff;
	raw_q = (unsigned int)q & 0xfff;

	if (size >= 4) {
		data[0] = (u8)((raw_i >> 8) & 0x0f);
		data[1] = (u8)(raw_i & 0xff);
		data[2] = (u8)((raw_q >> 8) & 0x0f);
		data[3] = (u8)(raw_q & 0xff);
	} else {
		for (i = 0; i < (int)size; i++)
			data[i] = 0;
	}

	(void)tgt;
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	struct fake_io *f = io->user;

	f->writes++;
	f->last_addr = sub;
	if (sub == 0x00) {
		f->bank_selects++;
		if (f->fail_bank_at && f->bank_selects == f->fail_bank_at)
			return -EIO;
		if (tgt == CXD2880_IO_TGT_SYS)
			f->sys_bank = data;
		else
			f->dmd_bank = data;
	}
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

static void fake_init(struct fake_io *f, struct cxd2880_dev *dev)
{
	memset(f, 0, sizeof(*f));
	f->dev = dev;
	f->sys_bank = -1;
	f->dmd_bank = -1;
}

static void dev_init(struct cxd2880_dev *dev, struct cxd2880_io *io)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->io = *io;
	dev->tnr.io = &dev->io;
	dev->tnr.state = CXD2880_TNRDMD_STATE_ACTIVE;
}

static void setup(struct fake_io *f, struct cxd2880_io *io,
		  struct cxd2880_dev *dev)
{
	memset(io, 0, sizeof(*io));
	io->user = f;
	io->read_regs = fake_read_regs;
	io->write_reg = fake_write_reg;
	io->write_regs = fake_write_regs;
	dev_init(dev, io);
	fake_init(f, dev);
}

static void check_capture(void)
{
	struct fake_io f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	struct cxd2880_iqcap *cap = NULL;
	struct cxd2880_iqcap_summary sum;
	uint8_t *raw;
	size_t got = 0;
	ssize_t n;
	int ret;

	setup(&f, &io, &dev);

	ret = cxd2880_iqcap_start(&dev, 300, &cap);
	CHECK(ret == 0);
	CHECK(cap != NULL);
	CHECK(f.reads == 300);
	CHECK(f.bank_selects == 2);	/* 256 + 44 samples */
	CHECK(f.dmd_bank == CXD2880_IQCAP_DMD_BANK);
	CHECK(f.last_addr == CXD2880_IQCAP_MON_ADDR);

	CHECK(cxd2880_iqcap_stop(cap, &sum) == 0);
	CHECK(sum.requested == 300);
	CHECK(sum.captured == 300);
	CHECK(sum.bytes == 300 * CXD2880_IQCAP_RECORD_SIZE);
	CHECK(sum.cancelled == 0);

	raw = malloc(300 * CXD2880_IQCAP_RECORD_SIZE);
	CHECK(raw != NULL);
	while ((n = cxd2880_iqcap_read(cap, raw + got, 37)) > 0)
		got += (size_t)n;
	CHECK(n == 0);
	CHECK(got == 300 * CXD2880_IQCAP_RECORD_SIZE);
	CHECK(cxd2880_iqcap_read(cap, raw, 8) == 0);

	/* The raw stream is little-endian: t_ns, int16 I, int16 Q. */
	CHECK((int16_t)((uint16_t)raw[4] | (uint16_t)raw[5] << 8) == -1024);
	CHECK((int16_t)((uint16_t)raw[6] | (uint16_t)raw[7] << 8) == 1024);

	{
		const uint8_t *last =
			raw + 299 * CXD2880_IQCAP_RECORD_SIZE;

		CHECK((int16_t)((uint16_t)last[4] |
				(uint16_t)last[5] << 8) == 299 - 1024);
		CHECK((int16_t)((uint16_t)last[6] |
				(uint16_t)last[7] << 8) == 1024 - 299);
	}

	{
		uint32_t prev = 0;
		int k;

		for (k = 0; k < 300; k++) {
			const uint8_t *r =
				raw + k * CXD2880_IQCAP_RECORD_SIZE;
			uint32_t t = (uint32_t)r[0] |
				     (uint32_t)r[1] << 8 |
				     (uint32_t)r[2] << 16 |
				     (uint32_t)r[3] << 24;

			CHECK(t >= prev);
			prev = t;
		}
	}

	free(raw);
	cxd2880_iqcap_free(cap);
}

static void check_capture_error(void)
{
	struct fake_io f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	struct cxd2880_iqcap *cap = NULL;
	struct cxd2880_iqcap_summary sum;
	uint8_t raw[64];
	int ret;

	/* A failed sample read keeps the partial capture readable. */
	setup(&f, &io, &dev);
	f.fail_read_at = 5;
	ret = cxd2880_iqcap_start(&dev, 100, &cap);
	CHECK(ret == -EIO);
	CHECK(cap != NULL);
	CHECK(cxd2880_iqcap_stop(cap, &sum) == 0);
	CHECK(sum.requested == 100);
	CHECK(sum.captured == 4);
	CHECK(sum.bytes == 4 * CXD2880_IQCAP_RECORD_SIZE);
	CHECK(sum.cancelled == 0);
	CHECK(cxd2880_iqcap_read(cap, raw, sizeof(raw)) ==
	      4 * CXD2880_IQCAP_RECORD_SIZE);
	cxd2880_iqcap_free(cap);

	/* A failed bank select aborts before any sample is read. */
	setup(&f, &io, &dev);
	f.fail_bank_at = 1;
	ret = cxd2880_iqcap_start(&dev, 100, &cap);
	CHECK(ret == -EIO);
	CHECK(cap != NULL);
	CHECK(f.reads == 0);
	CHECK(cxd2880_iqcap_stop(cap, &sum) == 0);
	CHECK(sum.captured == 0);
	CHECK(sum.bytes == 0);
	cxd2880_iqcap_free(cap);
}

static void check_capture_cancel(void)
{
	struct fake_io f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	struct cxd2880_iqcap *cap = NULL;
	struct cxd2880_iqcap_summary sum;
	int ret;

	setup(&f, &io, &dev);
	f.cancel_at = 10;
	ret = cxd2880_iqcap_start(&dev, 100, &cap);
	CHECK(ret == -ECANCELED);
	CHECK(cap != NULL);
	CHECK(cxd2880_iqcap_stop(cap, &sum) == 0);
	CHECK(sum.captured == 10);
	CHECK(sum.requested == 100);
	CHECK(sum.cancelled == 1);
	cxd2880_iqcap_free(cap);

	/* The next capture starts with a clean cancel flag. */
	setup(&f, &io, &dev);
	ret = cxd2880_iqcap_start(&dev, 20, &cap);
	CHECK(ret == 0);
	CHECK(cap != NULL);
	CHECK(cxd2880_iqcap_stop(cap, &sum) == 0);
	CHECK(sum.captured == 20);
	CHECK(sum.cancelled == 0);
	cxd2880_iqcap_free(cap);
}

static void check_validation(void)
{
	struct fake_io f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	struct cxd2880_iqcap *cap = (struct cxd2880_iqcap *)0x1;

	setup(&f, &io, &dev);

	CHECK(cxd2880_iqcap_start(NULL, 1, &cap) == -EINVAL);
	CHECK(cap == (struct cxd2880_iqcap *)0x1);

	cap = NULL;
	CHECK(cxd2880_iqcap_start(&dev, 0, &cap) == -EINVAL);
	CHECK(cap == NULL);
	CHECK(cxd2880_iqcap_start(&dev, CXD2880_IQCAP_MAX_SAMPLES + 1,
				  &cap) == -EINVAL);
	CHECK(cap == NULL);
	CHECK(cxd2880_iqcap_start(&dev, 1, NULL) == -EINVAL);

	CHECK(cxd2880_iqcap_stop(NULL, NULL) == -EINVAL);
	CHECK(cxd2880_iqcap_read(NULL, &f, 1) == -EINVAL);
	cxd2880_iqcap_cancel(NULL);
	cxd2880_iqcap_free(NULL);
}

int main(void)
{
	check_parse_samples();
	check_decode_encode();
	check_format_json();
	check_capture();
	check_capture_error();
	check_capture_cancel();
	check_validation();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: iqcap\n");
	return 0;
}
