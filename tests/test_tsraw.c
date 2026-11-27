// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_tsraw.h"

static int parse(const char *command, u32 *want)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%s", command);
	*want = 0;

	return cxd2880_dbg_tsraw_parse(buf, want);
}

static void check_want(const char *command, u32 expected)
{
	u32 want;

	assert(parse(command, &want) == 0);
	assert(want == expected);
}

static void check_invalid(const char *command)
{
	u32 want;

	assert(parse(command, &want) == -EINVAL);
}

static void test_parse(void)
{
	check_want("1", 1);
	check_want("0x1000", 4096);
	check_want("4194304", CXD2880_DBG_TSRAW_MAX);
	check_want("010", 8);
	check_want("188\n", 188);
	check_want("  188  ", 188);

	check_invalid("");
	check_invalid("   ");
	check_invalid("0");
	check_invalid("4194305");
	check_invalid("-1");
	check_invalid("1x");
	check_invalid("0x");
	check_invalid("188 376");
}

static void test_take(void)
{
	/* Disarmed, or the capture is already complete: nothing to copy. */
	assert(cxd2880_dbg_tsraw_take(0, 0, 188) == 0);
	assert(cxd2880_dbg_tsraw_take(100, 100, 188) == 0);
	assert(cxd2880_dbg_tsraw_take(100, 150, 188) == 0);

	/* A block smaller than the request is copied whole ... */
	assert(cxd2880_dbg_tsraw_take(100, 0, 64) == 64);
	/* ... and the last block is cut at the request. */
	assert(cxd2880_dbg_tsraw_take(100, 50, 188) == 50);
	assert(cxd2880_dbg_tsraw_take(1000, 900, 188) == 100);
	/* The byte count is in whole TS packets, as the demux sees them. */
	assert(cxd2880_dbg_tsraw_take(100, 0, 188) == 100);
}

int main(void)
{
	test_parse();
	test_take();
	puts("tsraw command tests passed.");
	return 0;
}
