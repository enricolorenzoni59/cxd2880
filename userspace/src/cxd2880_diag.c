// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_diag.c - register, mailbox and LNA diagnostics.
 *
 * This ports the kernel debugfs surface that is useful without a frontend
 * device node: raw register access, the internal-CPU mailbox and the LNA
 * threshold override. The parsers and formatters at the top are pure; the
 * device functions below use the same struct cxd2880_io as the portable core.
 */

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_diag.h"
#include "cxd2880_priv.h"

/* ------------------------------------------------------------------ */
/* Parsers and formatters                                              */
/* ------------------------------------------------------------------ */

int cxd2880_diag_parse_target(const char *name, enum cxd2880_reg_target *out)
{
	if (!name || !out)
		return -EINVAL;
	if (!strcmp(name, "sys")) {
		*out = CXD2880_REG_SYS;
		return 0;
	}
	if (!strcmp(name, "dmd")) {
		*out = CXD2880_REG_DMD;
		return 0;
	}
	return -EINVAL;
}

static int hex_value(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int cxd2880_diag_parse_hex(const char *text, uint8_t *out, size_t max,
			   size_t *count)
{
	const char *p;
	size_t n = 0;

	if (!text || !out || !count)
		return -EINVAL;

	p = text;
	for (;;) {
		const char *start;
		size_t digits, i;

		while (*p && (isspace((unsigned char)*p) || *p == ',' ||
			      *p == ':'))
			p++;
		if (!*p)
			break;

		if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
			p += 2;

		start = p;
		while (isxdigit((unsigned char)*p))
			p++;
		digits = (size_t)(p - start);
		if (digits == 0 || (digits > 1 && digits % 2))
			return -EINVAL;
		/* A lone digit is one byte with a zero high nibble. */
		if (n + (digits + 1) / 2 > max)
			return -E2BIG;

		if (digits == 1) {
			out[n++] = (uint8_t)hex_value((unsigned char)start[0]);
		} else {
			for (i = 0; i < digits; i += 2) {
				int hi = hex_value((unsigned char)start[i]);
				int lo = hex_value((unsigned char)start[i + 1]);

				out[n++] = (uint8_t)((hi << 4) | lo);
			}
		}

		if (*p && !isspace((unsigned char)*p) && *p != ',' && *p != ':')
			return -EINVAL;
	}

	if (n == 0)
		return -EINVAL;
	*count = n;
	return 0;
}

static int hex_dump(char *buf, size_t len, const uint8_t *data, size_t count,
		    size_t line_size)
{
	static const char hex[] = "0123456789abcdef";
	size_t i, pos = 0;

	if (!buf || !data)
		return -EINVAL;
	if (count > CXD2880_REG_BANK_SIZE)
		return -EINVAL;
	/* Two digits and one separator per byte, plus the trailing NUL. */
	if (len < count * 3 + 1)
		return -ENOSPC;

	for (i = 0; i < count; i++) {
		int last = i % line_size == line_size - 1 || i + 1 == count;

		buf[pos++] = hex[data[i] >> 4];
		buf[pos++] = hex[data[i] & 0x0f];
		buf[pos++] = last ? '\n' : ' ';
	}
	buf[pos] = '\0';

	return 0;
}

int cxd2880_diag_reg_format(char *buf, size_t len, const uint8_t *data,
			    size_t count)
{
	return hex_dump(buf, len, data, count, CXD2880_REG_LINE_SIZE);
}

int cxd2880_diag_cpu_format(char *buf, size_t len, const uint8_t *result,
			    size_t count)
{
	/* One line: no line breaks until the final newline. */
	return hex_dump(buf, len, result, count, count ? count : 1);
}

int cxd2880_diag_cpu_format_json(char *buf, size_t len, uint16_t command,
				 const uint8_t *result, size_t count)
{
	static const char hex[] = "0123456789abcdef";
	size_t i, pos;
	int n;

	if (!buf || !result)
		return -EINVAL;

	/* Payload: 3 hex characters per byte, then closing quote, brace and
	 * newline. The prefix is measured with snprintf. */
	n = snprintf(NULL, 0, "{\"command\":\"0x%04x\",\"result\":\"",
		     (unsigned int)command);
	if (n < 0)
		return -EINVAL;
	if ((size_t)n + count * 3 + 4 > len)
		return -ENOSPC;

	pos = (size_t)snprintf(buf, len, "{\"command\":\"0x%04x\",\"result\":\"",
			       (unsigned int)command);
	for (i = 0; i < count; i++) {
		if (i)
			buf[pos++] = ' ';
		buf[pos++] = hex[result[i] >> 4];
		buf[pos++] = hex[result[i] & 0x0f];
	}
	buf[pos++] = '"';
	buf[pos++] = '}';
	buf[pos++] = '\n';
	buf[pos] = '\0';

	return 0;
}

/* ------------------------------------------------------------------ */
/* Device access                                                       */
/* ------------------------------------------------------------------ */

static int diag_target(enum cxd2880_reg_target target,
		       enum cxd2880_io_tgt *tgt)
{
	switch (target) {
	case CXD2880_REG_SYS:
		*tgt = CXD2880_IO_TGT_SYS;
		return 0;
	case CXD2880_REG_DMD:
		*tgt = CXD2880_IO_TGT_DMD;
		return 0;
	default:
		return -EINVAL;
	}
}

int cxd2880_reg_read(struct cxd2880_dev *dev, enum cxd2880_reg_target target,
		     uint8_t bank, uint8_t address, uint8_t *buf, size_t len)
{
	enum cxd2880_io_tgt tgt;
	int ret;

	if (!dev || !buf || len == 0)
		return -EINVAL;
	if (len > CXD2880_REG_BANK_SIZE - (size_t)address)
		return -EINVAL;
	ret = diag_target(target, &tgt);
	if (ret)
		return ret;

	ret = dev->io.write_reg(&dev->io, tgt, 0x00, bank);
	if (ret)
		return ret;
	return dev->io.read_regs(&dev->io, tgt, address, buf, (u32)len);
}

int cxd2880_reg_write(struct cxd2880_dev *dev, enum cxd2880_reg_target target,
		      uint8_t bank, uint8_t address, const uint8_t *buf,
		      size_t len)
{
	enum cxd2880_io_tgt tgt;
	int ret;

	if (!dev || !buf || len == 0)
		return -EINVAL;
	if (len > CXD2880_REG_POKE_MAX)
		return -EINVAL;
	if (len > CXD2880_REG_BANK_SIZE - (size_t)address)
		return -EINVAL;
	ret = diag_target(target, &tgt);
	if (ret)
		return ret;

	ret = dev->io.write_reg(&dev->io, tgt, 0x00, bank);
	if (ret)
		return ret;
	return dev->io.write_regs(&dev->io, tgt, address, buf, (u32)len);
}

int cxd2880_cpu_command(struct cxd2880_dev *dev, uint16_t command,
			uint8_t *result, size_t result_len)
{
	u8 bytes[2];
	int ret;

	if (!dev || !result || result_len < CXD2880_CPU_RESULT_SIZE)
		return -EINVAL;

	bytes[0] = (u8)(command >> 8);
	bytes[1] = (u8)command;

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_SYS, 0x00, 0x10);
	if (ret)
		return ret;
	ret = dev->io.write_regs(&dev->io, CXD2880_IO_TGT_SYS, 0x5b, bytes,
				 sizeof(bytes));
	if (ret)
		return ret;

	/* The monitor commands use about 2 ms; keep the kernel's 3 ms. */
	usleep_range(3000, 3500);

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_SYS, 0x00, 0x1a);
	if (ret)
		return ret;
	return dev->io.read_regs(&dev->io, CXD2880_IO_TGT_SYS, 0x10, result,
				 CXD2880_CPU_RESULT_SIZE);
}

static void lna_fill(struct cxd2880_tnrdmd_lna_thrs_tbl_air *tbl,
		     unsigned int off_on, unsigned int on_off)
{
	unsigned int i;

	for (i = 0; i < CXD2880_LNA_AIR_ENTRIES; i++) {
		tbl->thrs[i].off_on = (u8)off_on;
		tbl->thrs[i].on_off = (u8)on_off;
	}
}

/*
 * Write the first threshold pair to the air-table registers the way rf_init1
 * lays them out: bank 0x12, two bytes at 0x10 + 6 * i.
 */
static int lna_program(struct cxd2880_dev *dev, const u8 data[2])
{
	unsigned int i;
	int ret;

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_SYS, 0x00, 0x12);
	if (ret)
		return ret;
	for (i = 0; i < CXD2880_LNA_AIR_ENTRIES; i++) {
		ret = dev->io.write_regs(&dev->io, CXD2880_IO_TGT_SYS,
					 (u8)(0x10 + 6 * i), data, 2);
		if (ret)
			return ret;
	}
	return 0;
}

int cxd2880_set_lna_thresholds(struct cxd2880_dev *dev, unsigned int off_on,
			       unsigned int on_off)
{
	u8 data[2];

	if (!dev || off_on > 0xff || on_off > 0xff)
		return -EINVAL;

	lna_fill(&dev->lna_air, off_on, on_off);
	dev->lna_override = 1;
	dev->tnr.lna_thrs_tbl_air = &dev->lna_air;

	if (dev->tnr.state == CXD2880_TNRDMD_STATE_UNKNOWN)
		return 0;

	data[0] = (u8)off_on;
	data[1] = (u8)on_off;
	return lna_program(dev, data);
}

int cxd2880_reset_lna_thresholds(struct cxd2880_dev *dev)
{
	u8 data[2] = { CXD2880_LNA_DEFAULT_OFF_ON, CXD2880_LNA_DEFAULT_ON_OFF };

	if (!dev)
		return -EINVAL;

	lna_fill(&dev->lna_air, data[0], data[1]);
	dev->lna_override = 0;
	dev->tnr.lna_thrs_tbl_air = NULL;

	if (dev->tnr.state == CXD2880_TNRDMD_STATE_UNKNOWN)
		return 0;

	return lna_program(dev, data);
}
