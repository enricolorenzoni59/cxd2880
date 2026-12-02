// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the scan checkpoint parser and atomic append. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880_checkpoint.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void check_parse(void)
{
	FILE *fp = tmpfile();
	uint32_t freqs[8];
	int n;

	CHECK(fp != NULL);
	if (!fp)
		return;
	fputs("{\"frequency_hz\":602000000,\"system\":\"DVB-T\"}\n", fp);
	fputs("\n", fp);
	fputs("not json\n", fp);
	fputs("{\"frequency_hz\": 482000000 }\n", fp);
	fputs("{\"provider\":\"x\"}\n", fp);
	fputs("{\"frequency_hz\":oops}\n", fp);
	rewind(fp);

	n = cxd2880_checkpoint_parse(fp, freqs, 8);
	CHECK(n == 2);
	CHECK(freqs[0] == 602000000);
	CHECK(freqs[1] == 482000000);
	fclose(fp);
}

static void check_parse_limit(void)
{
	FILE *fp = tmpfile();
	uint32_t freqs[2];
	int n;

	CHECK(fp != NULL);
	if (!fp)
		return;
	fputs("{\"frequency_hz\":1}\n{\"frequency_hz\":2}\n"
	      "{\"frequency_hz\":3}\n", fp);
	rewind(fp);
	n = cxd2880_checkpoint_parse(fp, freqs, 2);
	CHECK(n == 2);
	fclose(fp);
}

static void check_contains(void)
{
	uint32_t freqs[] = { 474000000, 602000000 };

	CHECK(cxd2880_checkpoint_contains(freqs, 2, 602000000));
	CHECK(!cxd2880_checkpoint_contains(freqs, 2, 610000000));
	CHECK(!cxd2880_checkpoint_contains(NULL, 2, 602000000));
	CHECK(!cxd2880_checkpoint_contains(freqs, 0, 474000000));
}

static void check_file_roundtrip(void)
{
	char dir[] = "/tmp/cxd2880-cp-XXXXXX";
	char path[256];
	uint32_t freqs[8];
	size_t count;
	FILE *fp;
	int ret;

	CHECK(mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/scan.jsonl", dir);

	/* Missing file starts fresh. */
	ret = cxd2880_checkpoint_load(path, freqs, 8, &count);
	CHECK(ret == 0);
	CHECK(count == 0);

	ret = cxd2880_checkpoint_append(path,
		"{\"frequency_hz\":602000000,\"system\":\"DVB-T\"}");
	CHECK(ret == 0);
	ret = cxd2880_checkpoint_append(path,
		"{\"frequency_hz\":482000000,\"system\":\"DVB-T2\"}\n");
	CHECK(ret == 0);

	ret = cxd2880_checkpoint_load(path, freqs, 8, &count);
	CHECK(ret == 0);
	CHECK(count == 2);
	CHECK(freqs[0] == 602000000);
	CHECK(freqs[1] == 482000000);
	CHECK(cxd2880_checkpoint_contains(freqs, count, 482000000));

	/* Both appends added a single trailing newline each. */
	fp = fopen(path, "r");
	CHECK(fp != NULL);
	if (fp) {
		char buf[512];
		size_t n = fread(buf, 1, sizeof(buf) - 1, fp);

		buf[n] = '\0';
		CHECK(strchr(buf, '\n') != NULL);
		CHECK(buf[n - 1] == '\n');
		CHECK(strstr(buf, "602000000") != NULL);
		CHECK(strstr(buf, "482000000") != NULL);
		fclose(fp);
	}

	unlink(path);
	rmdir(dir);
}

int main(void)
{
	check_parse();
	check_parse_limit();
	check_contains();
	check_file_roundtrip();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: checkpoint\n");
	return 0;
}
