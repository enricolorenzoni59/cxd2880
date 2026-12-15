// SPDX-License-Identifier: GPL-2.0
/*
 * On kernels without SPI_IOC_WR_BUFSIZ the spidev limit is the module
 * parameter, readable from sysfs. The library must honour a raised limit
 * instead of assuming the 4 KiB default, and ignore a missing or unusable
 * value.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880_spidev.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void write_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

static unsigned int read_text(const char *text)
{
	char path[] = "/tmp/cxd2880-bufsiz-XXXXXX";
	unsigned int got;
	int fd = mkstemp(path);

	CHECK(fd >= 0);
	if (fd < 0)
		return 0;
	close(fd);
	write_file(path, text);
	got = cxd2880_spidev_bufsiz_file(path);
	unlink(path);
	return got;
}

int main(void)
{
	unsigned int def = CXD2880_SPIDEV_MIN_BUFSIZ;

	CHECK(read_text("262144\n") == 262144);
	CHECK(read_text("8192") == 8192);
	CHECK(read_text(" 65536 \n") == 65536);

	/* Missing, malformed or too small for one packet: the 4 KiB default. */
	CHECK(cxd2880_spidev_bufsiz_file("/nonexistent/spidev/bufsiz") == def);
	CHECK(cxd2880_spidev_bufsiz_file(NULL) == def);
	CHECK(read_text("") == def);
	CHECK(read_text("not a number\n") == def);
	CHECK(read_text("0\n") == def);
	CHECK(read_text("-4096\n") == def);
	CHECK(read_text("187\n") == def);

	/* Larger than the library's own ceiling is clamped to it. */
	CHECK(read_text("999999999\n") == CXD2880_SPIDEV_MAX_BUFSIZ);

	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok: spidev bufsiz\n");
	return 0;
}
