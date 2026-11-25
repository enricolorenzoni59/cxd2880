// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_regs.h"

static int parse_command(const char *command,
			 struct cxd2880_dbg_regs_request *req)
{
	char buf[160];

	snprintf(buf, sizeof(buf), "%s", command);
	memset(req, 0, sizeof(*req));

	return cxd2880_dbg_regs_parse(buf, req);
}

static void check_read(const char *command, enum cxd2880_io_tgt tgt, u8 bank,
		       u8 addr, u16 len)
{
	struct cxd2880_dbg_regs_request req;

	assert(parse_command(command, &req) == 0);
	assert(req.tgt == tgt);
	assert(req.bank == bank);
	assert(req.addr == addr);
	assert(req.len == len);
}

static void check_invalid(const char *command)
{
	struct cxd2880_dbg_regs_request req;

	assert(parse_command(command, &req) == -EINVAL);
}

static void test_reads(void)
{
	check_read("sys 0 0xfd 1", CXD2880_IO_TGT_SYS, 0, 0xfd, 1);
	check_read("dmd 15 0x8a 2\n", CXD2880_IO_TGT_DMD, 15, 0x8a, 2);
	check_read(" \t sys   0x2  0x10 \t 4 \r\n", CXD2880_IO_TGT_SYS, 2,
		   0x10, 4);
	check_read("sys 255 0 1", CXD2880_IO_TGT_SYS, 255, 0, 1);
	check_read("sys 0 1 255", CXD2880_IO_TGT_SYS, 0, 1, 255);
	check_read("sys 0 0 256", CXD2880_IO_TGT_SYS, 0, 0, 256);
	check_read("sys 0 0 0x100", CXD2880_IO_TGT_SYS, 0, 0, 256);
	check_read("sys 0 0 0400", CXD2880_IO_TGT_SYS, 0, 0, 256);
	check_read("sys 0 0 +16", CXD2880_IO_TGT_SYS, 0, 0, 16);
}

static void test_invalid_reads(void)
{
	check_invalid("");
	check_invalid("   \t ");
	check_invalid("sys");
	check_invalid("sys 0");
	check_invalid("sys 0 0");
	check_invalid("sys 0 0 0");
	check_invalid("sys 0 0 257");
	check_invalid("sys 0 0 65536");
	check_invalid("sys 0 0 0x10000");
	check_invalid("sys 0 0 -1");
	check_invalid("sys 0 0 1 2");
	check_invalid("sys 0 0 1x");
	check_invalid("sys 0 0x 1");
	check_invalid("sys 0 0 0x");
	check_invalid("sys 0 255 2");
	check_invalid("sys 0 256 1");
	check_invalid("sys -1 0 1");
	check_invalid("sys 0x 0 1");
	check_invalid("SYS 0 0 1");
	check_invalid("dmd0 0 0 1");
	check_invalid("w sys 0 0 1 2");
}

static void test_format(void)
{
	char out[CXD2880_REG_DUMP_SIZE + 1];
	u8 data[CXD2880_REG_BANK_SIZE];
	unsigned int i;
	int len, newlines;

	memset(data, 0, sizeof(data));
	assert(cxd2880_dbg_regs_format(out, sizeof(out), data, 1) == 3);
	assert(!strcmp(out, "00\n"));

	data[0] = 0xab;
	data[1] = 0x0f;
	assert(cxd2880_dbg_regs_format(out, sizeof(out), data, 2) == 6);
	assert(!strcmp(out, "ab 0f\n"));

	for (i = 0; i < sizeof(data); i++)
		data[i] = i;
	assert(cxd2880_dbg_regs_format(out, sizeof(out), data, 16) == 48);
	assert(!strcmp(out,
		       "00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f\n"));

	assert(cxd2880_dbg_regs_format(out, sizeof(out), data, 17) == 51);
	assert(!strcmp(out + 48, "10\n"));

	len = cxd2880_dbg_regs_format(out, sizeof(out), data, 256);
	assert(len == CXD2880_REG_DUMP_SIZE);
	assert(!strncmp(out, "00 01 02 03", 11));
	assert(!strcmp(out + len - 3, "ff\n"));
	for (i = 0, newlines = 0; i < (unsigned int)len; i++)
		newlines += out[i] == '\n';
	assert(newlines == 16);

	/* The output must fit exactly, trailing NUL included. */
	assert(cxd2880_dbg_regs_format(out, CXD2880_REG_DUMP_SIZE, data, 256) ==
	       -EINVAL);
	assert(cxd2880_dbg_regs_format(out, sizeof(out), data,
				       CXD2880_REG_BANK_SIZE + 1) == -EINVAL);

	assert(cxd2880_dbg_regs_format(out, 1, data, 0) == 0);
	assert(out[0] == '\0');
}

static unsigned int next_random(unsigned int *state)
{
	unsigned int x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;

	return x;
}

static void test_fuzz(void)
{
	static const char alphabet[] =
		"sysdmw0123456789abcdefxXABCDEF +-\t\r\n/";
	char command[160];
	char out[CXD2880_REG_DUMP_SIZE + 1];
	u8 data[CXD2880_REG_BANK_SIZE] = { 0 };
	unsigned int state = 0x12345678;
	unsigned int iter;

	for (iter = 0; iter < 200000; iter++) {
		struct cxd2880_dbg_regs_request req;
		unsigned int i, len = 0;
		unsigned int target = next_random(&state) % 40;

		for (i = 0; i <= target; i++)
			command[len++] =
				alphabet[next_random(&state) %
					 (sizeof(alphabet) - 1)];
		command[len] = '\0';

		memset(&req, 0, sizeof(req));
		if (cxd2880_dbg_regs_parse(command, &req))
			continue;

		/*
		 * Invariants the driver relies on: the dump fits the fixed
		 * buffer and a request never leaves the selected bank.
		 */
		assert(req.len >= 1);
		assert(req.len <= CXD2880_REG_BANK_SIZE);
		assert(req.len <= CXD2880_REG_BANK_SIZE - req.addr);
		assert(cxd2880_dbg_regs_format(out, sizeof(out), data,
					       req.len) == (int)req.len * 3);
	}
}

int main(void)
{
	test_reads();
	test_invalid_reads();
	test_format();
	test_fuzz();
	puts("regs command tests passed.");
	return 0;
}
