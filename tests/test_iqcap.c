// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_iqcap.h"

static int parse(const char *command, unsigned int *count)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "%s", command);
	*count = 0;

	return cxd2880_dbg_iqcap_parse(buf, count);
}

static void check_count(const char *command, unsigned int expected)
{
	unsigned int count;

	assert(parse(command, &count) == 0);
	assert(count == expected);
}

static void check_invalid(const char *command)
{
	unsigned int count;

	assert(parse(command, &count) == -EINVAL);
}

static void test_parse(void)
{
	check_count("1", 1);
	check_count("0x1000", 4096);
	check_count("262144", CXD2880_DBG_IQCAP_MAX);
	check_count("010", 8);
	check_count("42\n", 42);
	check_count("  42  ", 42);

	check_invalid("");
	check_invalid("   ");
	check_invalid("0");
	check_invalid("262145");
	check_invalid("-1");
	check_invalid("1x");
	check_invalid("0x");
	check_invalid("12 3");
	check_invalid("0x262145");
}

static void test_s12(void)
{
	assert(cxd2880_dbg_iqcap_s12(0x00, 0x00) == 0);
	assert(cxd2880_dbg_iqcap_s12(0x07, 0xff) == 2047);
	assert(cxd2880_dbg_iqcap_s12(0x08, 0x00) == -2048);
	assert(cxd2880_dbg_iqcap_s12(0x0f, 0xff) == -1);
	/* Only the low nibble of the first byte belongs to the sample. */
	assert(cxd2880_dbg_iqcap_s12(0xf7, 0xff) == 2047);
	assert(cxd2880_dbg_iqcap_s12(0x18, 0x00) == -2048);
}

static void test_record(void)
{
	/* User space reads 8-byte records: u32 ns, s16 I, s16 Q. */
	assert(sizeof(struct cxd2880_dbg_iqcap_rec) == 8);
}

int main(void)
{
	test_parse();
	test_s12();
	test_record();
	puts("iqcap command tests passed.");
	return 0;
}
