// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the command-line parsers. */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include "cli_parse.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void check_freq(const char *text, uint32_t want)
{
	uint32_t got = 0;
	int ret = cxd2880_parse_freq(text, &got);

	CHECK(ret == 0);
	CHECK(got == want);
}

static void check_bad(const char *text)
{
	uint32_t got = 0;

	CHECK(cxd2880_parse_freq(text, &got) == -EINVAL);
}

static void check_channels(const char *text, const char *band,
			   const uint32_t *want, size_t want_n)
{
	uint32_t got[64];
	size_t n = 0;
	size_t i;
	int ret = cxd2880_parse_channels(text, band, got, 64, &n);

	CHECK(ret == 0);
	CHECK(n == want_n);
	for (i = 0; i < n && i < want_n; i++)
		CHECK(got[i] == want[i]);
}

static void check_channels_bad(const char *text, const char *band)
{
	uint32_t got[64];
	size_t n = 0;

	CHECK(cxd2880_parse_channels(text, band, got, 64, &n) < 0);
}

static void check_log_level(const char *text, enum cxd2880_log_level want)
{
	enum cxd2880_log_level got = CXD2880_LOG_NONE;

	CHECK(cxd2880_parse_log_level(text, &got) == 0);
	CHECK(got == want);
}

static void check_log_level_bad(const char *text)
{
	enum cxd2880_log_level got = CXD2880_LOG_DEBUG;

	CHECK(cxd2880_parse_log_level(text, &got) == -EINVAL);
	CHECK(got == CXD2880_LOG_DEBUG);
}

static void check_lna_pair(const char *off_on, const char *on_off,
			   unsigned int want_off, unsigned int want_on)
{
	unsigned int off = 0, on = 0;

	CHECK(cxd2880_parse_lna_pair(off_on, on_off, &off, &on) == 0);
	CHECK(off == want_off);
	CHECK(on == want_on);
}

static void check_lna_pair_bad(const char *off_on, const char *on_off)
{
	unsigned int off = 0, on = 0;

	CHECK(cxd2880_parse_lna_pair(off_on, on_off, &off, &on) == -EINVAL);
}

int main(void)
{
	static const uint32_t uhf_mix[] = {
		474000000, 482000000, 490000000, 498000000,
		546000000, 594000000, 602000000, 610000000,
	};
	static const uint32_t uhf_one[] = { 474000000 };
	static const uint32_t uhf_reversed[] = {
		474000000, 482000000, 490000000, 498000000,
	};
	static const uint32_t vhf[] = {
		177500000, 184500000, 191500000,
	};
	static const uint32_t uhf_order[] = { 610000000, 474000000 };
	uint32_t small[4];
	size_t n = 0;

	check_freq("608M", 608000000);
	check_freq("608MHz", 608000000);
	check_freq("608mhz", 608000000);
	check_freq("608000000", 608000000);
	check_freq("608.5M", 608500000);
	check_freq("8M", 8000000);
	check_freq("1.712M", 1712000);
	check_freq("0.5M", 500000);

	check_bad("");
	check_bad("abc");
	check_bad("608x");
	check_bad("-608M");
	check_bad("0");

	check_channels("21-24,30,36-38", "uhf", uhf_mix,
		       sizeof(uhf_mix) / sizeof(uhf_mix[0]));
	check_channels("21", "uhf", uhf_one, 1);
	check_channels("24-21", "uhf", uhf_reversed, 4);
	check_channels("5-7", "vhf3", vhf, 3);
	check_channels("38,21", "uhf", uhf_order, 2);

	check_channels_bad("20", "uhf");
	check_channels_bad("70", "uhf");
	check_channels_bad("21-70", "uhf");
	check_channels_bad("4", "vhf3");
	check_channels_bad("13", "vhf3");
	check_channels_bad("abc", "uhf");
	check_channels_bad("", "uhf");
	check_channels_bad("21-", "uhf");
	check_channels_bad("-24", "uhf");
	check_channels_bad("21", "vhf2");
	CHECK(cxd2880_parse_channels("21-25", "uhf", small, 4, &n) == -E2BIG);

	check_log_level("none", CXD2880_LOG_NONE);
	check_log_level("off", CXD2880_LOG_NONE);
	check_log_level("0", CXD2880_LOG_NONE);
	check_log_level("error", CXD2880_LOG_ERROR);
	check_log_level("warn", CXD2880_LOG_WARN);
	check_log_level("warning", CXD2880_LOG_WARN);
	check_log_level("info", CXD2880_LOG_INFO);
	check_log_level("debug", CXD2880_LOG_DEBUG);
	check_log_level("DBG", CXD2880_LOG_DEBUG);
	check_log_level("4", CXD2880_LOG_DEBUG);
	check_log_level_bad("");
	check_log_level_bad("verbose");
	check_log_level_bad("5");
	check_log_level_bad("-1");
	check_log_level_bad("1x");
	CHECK(cxd2880_parse_log_level("debug", NULL) == -EINVAL);
	{
		enum cxd2880_log_level level;

		CHECK(cxd2880_parse_log_level(NULL, &level) == -EINVAL);
	}

	check_lna_pair("6", "7", 6, 7);
	check_lna_pair("0", "8", 0, 8);
	check_lna_pair("0x0a", "0x0b", 10, 11);
	check_lna_pair("0", "255", 0, 255);
	check_lna_pair_bad("", "7");
	check_lna_pair_bad("6", "");
	check_lna_pair_bad("256", "7");
	check_lna_pair_bad("6", "256");
	check_lna_pair_bad("-1", "7");
	check_lna_pair_bad("6", "7x");
	check_lna_pair_bad("abc", "7");
	CHECK(cxd2880_parse_lna_pair(NULL, "7", NULL, NULL) == -EINVAL);

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: cli parse\n");
	return 0;
}
