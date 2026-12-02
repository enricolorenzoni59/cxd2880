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

int main(void)
{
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

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: cli parse\n");
	return 0;
}
