// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/*
 * cxd2880_op_log() expands to dev_info or dev_dbg at the call site: record
 * which one ran, for which device and with which text.
 */
struct fake_dev {
	const char *name;
};

static int info_calls;
static int dbg_calls;
static const struct fake_dev *last_dev;
static char last[128];

static void record(int *calls, const struct fake_dev *dev, const char *fmt,
		   ...)
{
	va_list args;

	(*calls)++;
	last_dev = dev;
	va_start(args, fmt);
	vsnprintf(last, sizeof(last), fmt, args);
	va_end(args);
}

#define dev_info(dev, fmt, ...) record(&info_calls, dev, fmt, ##__VA_ARGS__)
#define dev_dbg(dev, fmt, ...) record(&dbg_calls, dev, fmt, ##__VA_ARGS__)

#include "cxd2880_log.h"

static void reset(void)
{
	info_calls = 0;
	dbg_calls = 0;
	last_dev = NULL;
	last[0] = '\0';
}

int main(void)
{
	const struct fake_dev spi = { "spi0.0" };
	bool tune_log = false;
	int evaluated = 0;

	/* Default: the per-tune line is a debug message. */
	reset();
	cxd2880_op_log(tune_log, &spi, "sys:%d freq:%u bw:%d\n", 16,
		       546000000u, 8);
	assert(info_calls == 0 && dbg_calls == 1);
	assert(last_dev == &spi);
	assert(!strcmp(last, "sys:16 freq:546000000 bw:8\n"));

	/* tune_log set: the same line at info level, same text. */
	tune_log = true;
	reset();
	cxd2880_op_log(tune_log, &spi, "sys:%d freq:%u bw:%d\n", 16,
		       546000000u, 8);
	assert(info_calls == 1 && dbg_calls == 0);
	assert(last_dev == &spi);
	assert(!strcmp(last, "sys:16 freq:546000000 bw:8\n"));

	/* A format without arguments, as in "plp mode is not Normal or HEM". */
	reset();
	cxd2880_op_log(tune_log, &spi, "plp mode is not Normal or HEM\n");
	assert(info_calls == 1);
	assert(!strcmp(last, "plp mode is not Normal or HEM\n"));

	/* Cleared again at runtime: back to debug. */
	tune_log = false;
	reset();
	cxd2880_op_log(tune_log, &spi, "tune result %d\n", 0);
	assert(info_calls == 0 && dbg_calls == 1);

	/* The switch is read once, so a side effect in it runs once. */
	reset();
	cxd2880_op_log((evaluated++, true), &spi, "x\n");
	assert(evaluated == 1 && info_calls == 1);

	/* As an if body without braces it is still one statement. */
	reset();
	if (tune_log)
		cxd2880_op_log(tune_log, &spi, "never\n");
	else
		cxd2880_op_log(tune_log, &spi, "else\n");
	assert(dbg_calls == 1 && !strcmp(last, "else\n"));

	puts("Operation log level tests passed.");
	return 0;
}
