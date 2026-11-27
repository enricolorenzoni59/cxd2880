// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_cpucmd.h"

static int parse(const char *command, struct cxd2880_dbg_cpucmd_cmd *cmd)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%s", command);
	memset(cmd, 0, sizeof(*cmd));

	return cxd2880_dbg_cpucmd_parse(buf, cmd);
}

static void check_cmd(const char *command, unsigned int b5b, unsigned int b5c,
		      unsigned int wait_us)
{
	struct cxd2880_dbg_cpucmd_cmd cmd;

	assert(parse(command, &cmd) == 0);
	assert(cmd.b5b == b5b);
	assert(cmd.b5c == b5c);
	assert(cmd.wait_us == wait_us);
}

static void check_invalid(const char *command)
{
	struct cxd2880_dbg_cpucmd_cmd cmd;

	assert(parse(command, &cmd) == -EINVAL);
}

static void test_parse(void)
{
	/* The wait is optional and defaults to the RF level monitor's. */
	check_cmd("0x80 0x00", 0x80, 0x00, CXD2880_DBG_CPUCMD_WAIT_US);
	check_cmd("128 0\n", 128, 0, CXD2880_DBG_CPUCMD_WAIT_US);
	check_cmd("0x80 0x00 5000", 0x80, 0x00, 5000);
	check_cmd("255 255 100000", 255, 255, 100000);
	check_cmd("16 0 0", 16, 0, 0);
	check_cmd(" 0x10\t0x20 \r\n", 0x10, 0x20,
		  CXD2880_DBG_CPUCMD_WAIT_US);

	check_invalid("");
	check_invalid("   ");
	check_invalid("128");
	check_invalid("256 0");
	check_invalid("128 256");
	check_invalid("-1 0");
	check_invalid("128 0 -1");
	check_invalid("128 0 100001");
	check_invalid("128 0 0x");
	check_invalid("128 0 5000 junk");
	check_invalid("0x 0");
}

static void test_format(void)
{
	char out[128];
	u8 res[CXD2880_DBG_CPUCMD_RESULT_SIZE];
	unsigned int i;

	for (i = 0; i < sizeof(res); i++)
		res[i] = i;

	/* 32 bytes as two hex digits: 31 "xx " plus "xx\n". */
	assert(cxd2880_dbg_cpucmd_format(out, sizeof(out), 0, res) == 96);
	assert(!strncmp(out, "00 01 02 03", 11));
	assert(!strcmp(out + 93, "1f\n"));
	assert(cxd2880_dbg_cpucmd_format(out, 97, 0, res) == 96);
	assert(cxd2880_dbg_cpucmd_format(out, 96, 0, res) == -EINVAL);

	assert(cxd2880_dbg_cpucmd_format(out, sizeof(out), -EIO, res) == 7);
	assert(!strcmp(out, "err=-5\n"));
	assert(cxd2880_dbg_cpucmd_format(out, 8, -EIO, res) == 7);
	assert(cxd2880_dbg_cpucmd_format(out, 7, -EIO, res) == -EINVAL);
	assert(cxd2880_dbg_cpucmd_format(out, 0, -EIO, res) == -EINVAL);
	assert(cxd2880_dbg_cpucmd_format(out, 5, -EIO, res) == -EINVAL);
}

static void test_publish(void)
{
	struct cxd2880_dbg_cpucmd_state state;
	u8 res[CXD2880_DBG_CPUCMD_RESULT_SIZE];
	loff_t pos = 96;
	unsigned int i;

	memset(&state, 0, sizeof(state));
	for (i = 0; i < sizeof(res); i++)
		res[i] = i + 1;

	/* A new result rewinds the descriptor so the whole reply is readable. */
	assert(cxd2880_dbg_cpucmd_publish(&state, 0, res, &pos) == 0);
	assert(pos == 0);
	assert(state.ret == 0);
	assert(!memcmp(state.res, res, sizeof(res)));

	/* A failed read rewinds too and keeps the previous bytes untouched. */
	pos = 96;
	assert(cxd2880_dbg_cpucmd_publish(&state, -EIO, NULL, &pos) == -EIO);
	assert(pos == 0);
	assert(state.ret == -EIO);
	assert(state.res[0] == 1);
}

int main(void)
{
	test_parse();
	test_format();
	test_publish();
	puts("cpucmd command tests passed.");
	return 0;
}
