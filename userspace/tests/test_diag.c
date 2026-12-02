// SPDX-License-Identifier: GPL-2.0
/*
 * Unit tests for the diagnostic parsers, formatters and the register
 * helpers. The device-level tests drive a fake cxd2880_io, so no tuner is
 * needed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880_diag.h"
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

static void check_parse_target(void)
{
	enum cxd2880_reg_target t = CXD2880_REG_DMD;

	CHECK(cxd2880_diag_parse_target("sys", &t) == 0);
	CHECK(t == CXD2880_REG_SYS);
	CHECK(cxd2880_diag_parse_target("dmd", &t) == 0);
	CHECK(t == CXD2880_REG_DMD);
	CHECK(cxd2880_diag_parse_target("foo", &t) == -EINVAL);
	CHECK(cxd2880_diag_parse_target(NULL, &t) == -EINVAL);
	CHECK(cxd2880_diag_parse_target("sys", NULL) == -EINVAL);
}

static void check_parse_hex(void)
{
	uint8_t buf[16];
	size_t n = 0;

	CHECK(cxd2880_diag_parse_hex("01 02 ff", buf, sizeof(buf), &n) == 0);
	CHECK(n == 3);
	CHECK(buf[0] == 0x01 && buf[1] == 0x02 && buf[2] == 0xff);

	CHECK(cxd2880_diag_parse_hex("0x01,0x02", buf, sizeof(buf), &n) == 0);
	CHECK(n == 2);
	CHECK(buf[0] == 0x01 && buf[1] == 0x02);

	CHECK(cxd2880_diag_parse_hex("0102ff", buf, sizeof(buf), &n) == 0);
	CHECK(n == 3);
	CHECK(buf[0] == 0x01 && buf[1] == 0x02 && buf[2] == 0xff);

	CHECK(cxd2880_diag_parse_hex("0x1", buf, sizeof(buf), &n) == 0);
	CHECK(n == 1 && buf[0] == 0x01);

	CHECK(cxd2880_diag_parse_hex("abc", buf, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex("", buf, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex("zz", buf, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex("0x", buf, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex(NULL, buf, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex("01", NULL, sizeof(buf), &n) == -EINVAL);
	CHECK(cxd2880_diag_parse_hex("01", buf, sizeof(buf), NULL) == -EINVAL);

	n = 0;
	CHECK(cxd2880_diag_parse_hex("01 02 03", buf, 2, &n) == -E2BIG);
}

static void check_reg_format(void)
{
	char buf[128];
	uint8_t data[17];
	int i, ret;

	for (i = 0; i < 17; i++)
		data[i] = (uint8_t)i;

	ret = cxd2880_diag_reg_format(buf, sizeof(buf), data, 3);
	CHECK(ret == 0);
	CHECK(strcmp(buf, "00 01 02\n") == 0);

	ret = cxd2880_diag_reg_format(buf, sizeof(buf), data, 16);
	CHECK(ret == 0);
	CHECK(strlen(buf) == 48);
	CHECK(buf[47] == '\n');
	CHECK(strstr(buf, "0f\n") != NULL);

	/* The seventeenth byte starts a new line. */
	ret = cxd2880_diag_reg_format(buf, sizeof(buf), data, 17);
	CHECK(ret == 0);
	CHECK(strstr(buf, "0f\n10\n") != NULL);

	CHECK(cxd2880_diag_reg_format(buf, 4, data, 3) == -ENOSPC);
	CHECK(cxd2880_diag_reg_format(buf, sizeof(buf), NULL, 3) == -EINVAL);
	CHECK(cxd2880_diag_reg_format(NULL, sizeof(buf), data, 3) == -EINVAL);
	CHECK(cxd2880_diag_reg_format(buf, sizeof(buf), data, 0) == 0);
	CHECK(buf[0] == '\0');
}

static void check_cpu_format(void)
{
	char buf[256];
	uint8_t res[CXD2880_CPU_RESULT_SIZE];
	int ret, i;

	for (i = 0; i < CXD2880_CPU_RESULT_SIZE; i++)
		res[i] = (uint8_t)i;

	ret = cxd2880_diag_cpu_format(buf, sizeof(buf), res,
				      CXD2880_CPU_RESULT_SIZE);
	CHECK(ret == 0);
	CHECK(strlen(buf) == CXD2880_CPU_RESULT_SIZE * 3);
	CHECK(buf[0] == '0' && buf[1] == '0' && buf[2] == ' ');
	CHECK(buf[strlen(buf) - 1] == '\n');
	CHECK(strstr(buf, "1f\n") != NULL);

	CHECK(cxd2880_diag_cpu_format(buf, 8, res, 4) == -ENOSPC);
	CHECK(cxd2880_diag_cpu_format(buf, sizeof(buf), NULL, 4) == -EINVAL);
}

static void check_cpu_format_json(void)
{
	char buf[256];
	uint8_t res[CXD2880_CPU_RESULT_SIZE];
	int ret, i;

	for (i = 0; i < CXD2880_CPU_RESULT_SIZE; i++)
		res[i] = (uint8_t)i;

	ret = cxd2880_diag_cpu_format_json(buf, sizeof(buf), 0x1234, res,
					   CXD2880_CPU_RESULT_SIZE);
	CHECK(ret == 0);
	CHECK(strstr(buf, "\"command\":\"0x1234\"") != NULL);
	CHECK(strstr(buf, "\"result\":\"00 01 02") != NULL);
	CHECK(strstr(buf, "1f\"}\n") != NULL);
	CHECK(buf[strlen(buf) - 1] == '\n');

	CHECK(cxd2880_diag_cpu_format_json(buf, 8, 0x1234, res, 4) == -ENOSPC);
	CHECK(cxd2880_diag_cpu_format_json(buf, sizeof(buf), 0x1234, NULL,
					  4) == -EINVAL);
}

/* ------------------------------------------------------------------ */
/* Device helpers over a fake register transport                       */
/* ------------------------------------------------------------------ */

struct fake_io {
	int sys_bank;
	int dmd_bank;
	int last_target;		/* target of the last transfer */
	u8 last_addr;
	u8 last_data[64];
	u32 last_len;
	u8 read_data[256];
	int reads;
	int writes;
	int write_blocks;
	/* The block written at 0x5b, for the cpucmd mailbox. */
	u8 cmd_data[8];
	u32 cmd_len;
	int saw_cmd;
};

static void fake_set_bank(struct fake_io *f, enum cxd2880_io_tgt tgt, u8 bank)
{
	if (tgt == CXD2880_IO_TGT_SYS)
		f->sys_bank = bank;
	else
		f->dmd_bank = bank;
}

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	struct fake_io *f = io->user;

	f->last_target = (int)tgt;
	f->last_addr = sub;
	f->last_len = size;
	f->reads++;
	if (size)
		memcpy(data, f->read_data + sub, size);
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	struct fake_io *f = io->user;

	f->last_target = (int)tgt;
	f->last_addr = sub;
	f->last_len = size;
	if (size > sizeof(f->last_data))
		size = sizeof(f->last_data);
	memcpy(f->last_data, data, size);
	f->writes++;
	f->write_blocks++;
	if (sub == 0x5b) {
		f->cmd_len = size > sizeof(f->cmd_data) ?
			     sizeof(f->cmd_data) : size;
		memcpy(f->cmd_data, data, f->cmd_len);
		f->saw_cmd = 1;
	}
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	struct fake_io *f = io->user;

	f->last_target = (int)tgt;
	f->last_addr = sub;
	f->last_len = 1;
	f->last_data[0] = data;
	f->writes++;
	if (sub == 0x00)
		fake_set_bank(f, tgt, data);
	return 0;
}

static void fake_init(struct fake_io *f)
{
	int i;

	memset(f, 0, sizeof(*f));
	f->sys_bank = -1;
	f->dmd_bank = -1;
	for (i = 0; i < (int)sizeof(f->read_data); i++)
		f->read_data[i] = (u8)i;
}

static void dev_init(struct cxd2880_dev *dev, struct cxd2880_io *io)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->io = *io;
	dev->tnr.io = &dev->io;
	dev->tnr.state = CXD2880_TNRDMD_STATE_ACTIVE;
}

static void check_reg_read(void)
{
	struct fake_io f;
	struct cxd2880_io io = { 0 };
	struct cxd2880_dev dev;
	uint8_t buf[4];

	fake_init(&f);
	io.user = &f;
	io.read_regs = fake_read_regs;
	io.write_reg = fake_write_reg;
	io.write_regs = fake_write_regs;
	dev_init(&dev, &io);

	memset(buf, 0, sizeof(buf));
	CHECK(cxd2880_reg_read(&dev, CXD2880_REG_SYS, 0x12, 0x10, buf,
			       sizeof(buf)) == 0);
	CHECK(f.sys_bank == 0x12);
	CHECK(f.last_target == CXD2880_IO_TGT_SYS);
	CHECK(f.last_addr == 0x10);
	CHECK(f.last_len == sizeof(buf));
	CHECK(buf[0] == 0x10 && buf[1] == 0x11 && buf[3] == 0x13);
	CHECK(f.reads == 1);

	CHECK(cxd2880_reg_read(&dev, CXD2880_REG_DMD, 0x03, 0x20, buf, 2) == 0);
	CHECK(f.dmd_bank == 0x03);

	CHECK(cxd2880_reg_read(NULL, CXD2880_REG_SYS, 0, 0, buf, 1) == -EINVAL);
	CHECK(cxd2880_reg_read(&dev, CXD2880_REG_SYS, 0, 0, NULL, 1) == -EINVAL);
	CHECK(cxd2880_reg_read(&dev, CXD2880_REG_SYS, 0, 0, buf, 0) == -EINVAL);
	CHECK(cxd2880_reg_read(&dev, (enum cxd2880_reg_target)7, 0, 0, buf,
			       1) == -EINVAL);
	/* The access must stay inside the 256-byte bank. */
	CHECK(cxd2880_reg_read(&dev, CXD2880_REG_SYS, 0, 0xfe, buf,
			       sizeof(buf)) == -EINVAL);
}

static void check_reg_write(void)
{
	struct fake_io f;
	struct cxd2880_io io = { 0 };
	struct cxd2880_dev dev;
	const uint8_t data[3] = { 0xaa, 0xbb, 0xcc };
	uint8_t too_many[CXD2880_REG_POKE_MAX + 1] = { 0 };

	fake_init(&f);
	io.user = &f;
	io.read_regs = fake_read_regs;
	io.write_reg = fake_write_reg;
	io.write_regs = fake_write_regs;
	dev_init(&dev, &io);

	CHECK(cxd2880_reg_write(&dev, CXD2880_REG_DMD, 0x1b, 0x40, data,
				sizeof(data)) == 0);
	CHECK(f.dmd_bank == 0x1b);
	CHECK(f.last_target == CXD2880_IO_TGT_DMD);
	CHECK(f.last_addr == 0x40);
	CHECK(f.last_len == sizeof(data));
	CHECK(f.last_data[0] == 0xaa && f.last_data[2] == 0xcc);

	CHECK(cxd2880_reg_write(&dev, CXD2880_REG_SYS, 0, 0xff, data, 2) ==
	      -EINVAL);
	CHECK(cxd2880_reg_write(&dev, CXD2880_REG_SYS, 0, 0, too_many,
				sizeof(too_many)) == -EINVAL);
	CHECK(cxd2880_reg_write(&dev, CXD2880_REG_SYS, 0, 0, NULL, 1) ==
	      -EINVAL);
	CHECK(cxd2880_reg_write(NULL, CXD2880_REG_SYS, 0, 0, data, 1) ==
	      -EINVAL);
}

static void check_cpu_command(void)
{
	struct fake_io f;
	struct cxd2880_io io = { 0 };
	struct cxd2880_dev dev;
	uint8_t result[CXD2880_CPU_RESULT_SIZE];
	int i;

	fake_init(&f);
	io.user = &f;
	io.read_regs = fake_read_regs;
	io.write_reg = fake_write_reg;
	io.write_regs = fake_write_regs;
	dev_init(&dev, &io);

	CHECK(cxd2880_cpu_command(&dev, 0x1234, result, sizeof(result)) == 0);
	CHECK(f.sys_bank == 0x1a);
	CHECK(f.last_addr == 0x10);
	CHECK(f.last_len == CXD2880_CPU_RESULT_SIZE);
	for (i = 0; i < CXD2880_CPU_RESULT_SIZE; i++)
		CHECK(result[i] == (uint8_t)(0x10 + i));

	/* The two command bytes land at 0x5b-0x5c in bank 0x10. */
	CHECK(f.saw_cmd == 1);
	CHECK(f.cmd_len == 2);
	CHECK(f.cmd_data[0] == 0x12 && f.cmd_data[1] == 0x34);

	CHECK(cxd2880_cpu_command(&dev, 0x12, result,
				  CXD2880_CPU_RESULT_SIZE - 1) == -EINVAL);
	CHECK(cxd2880_cpu_command(&dev, 0x12, NULL,
				  CXD2880_CPU_RESULT_SIZE) == -EINVAL);
	CHECK(cxd2880_cpu_command(NULL, 0x12, result,
				  CXD2880_CPU_RESULT_SIZE) == -EINVAL);
}

static void check_lna(void)
{
	struct fake_io f;
	struct cxd2880_io io = { 0 };
	struct cxd2880_dev dev;
	int i;

	fake_init(&f);
	io.user = &f;
	io.read_regs = fake_read_regs;
	io.write_reg = fake_write_reg;
	io.write_regs = fake_write_regs;
	dev_init(&dev, &io);

	CHECK(cxd2880_set_lna_thresholds(&dev, 0x0a, 0x0b) == 0);
	CHECK(dev.lna_override == 1);
	CHECK(dev.tnr.lna_thrs_tbl_air == &dev.lna_air);
	for (i = 0; i < 24; i++) {
		CHECK(dev.lna_air.thrs[i].off_on == 0x0a);
		CHECK(dev.lna_air.thrs[i].on_off == 0x0b);
	}
	CHECK(f.sys_bank == 0x12);
	CHECK(f.last_addr == 0x10 + 6 * 23);
	CHECK(f.last_len == 2);
	CHECK(f.last_data[0] == 0x0a && f.last_data[1] == 0x0b);

	CHECK(cxd2880_reset_lna_thresholds(&dev) == 0);
	CHECK(dev.lna_override == 0);
	CHECK(dev.tnr.lna_thrs_tbl_air == NULL);
	CHECK(dev.lna_air.thrs[0].off_on == CXD2880_LNA_DEFAULT_OFF_ON);
	CHECK(dev.lna_air.thrs[0].on_off == CXD2880_LNA_DEFAULT_ON_OFF);

	CHECK(cxd2880_set_lna_thresholds(&dev, 256, 0) == -EINVAL);
	CHECK(cxd2880_set_lna_thresholds(NULL, 1, 2) == -EINVAL);
	CHECK(cxd2880_reset_lna_thresholds(NULL) == -EINVAL);
}

int main(void)
{
	check_parse_target();
	check_parse_hex();
	check_reg_format();
	check_cpu_format();
	check_cpu_format_json();
	check_reg_read();
	check_reg_write();
	check_cpu_command();
	check_lna();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: diag\n");
	return 0;
}
