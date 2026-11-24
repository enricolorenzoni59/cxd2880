// SPDX-License-Identifier: GPL-2.0
/*
 * Host-side tests for the debugfs "regs" command parser and dump formatter.
 *
 * The same header is compiled into the driver and into this test, so the
 * cases below run the code that handles real writes to the debugfs file.
 * Build with sanitizers through tests/Makefile.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel_shim.h"
#include "cxd2880_dbg_regs.h"

static unsigned int failures;

#define CHECK(cond)							\
	do {								\
		if (!(cond)) {						\
			fprintf(stderr, "%s:%d: check failed: %s\n",	\
				__FILE__, __LINE__, #cond);		\
			failures++;					\
		}							\
	} while (0)

/* The parser overwrites the command, so every case starts from a copy. */
static int parse_command(const char *command,
			 struct cxd2880_dbg_regs_request *req,
			 struct cxd2880_dbg_regs_poke *poke, bool *is_poke)
{
	char buf[160];

	snprintf(buf, sizeof(buf), "%s", command);
	memset(req, 0, sizeof(*req));
	memset(poke, 0, sizeof(*poke));
	*is_poke = false;

	return cxd2880_dbg_regs_parse(buf, req, poke, is_poke);
}

static void check_read(const char *command, enum cxd2880_io_tgt tgt,
		       u8 bank, u8 addr, u16 len)
{
	struct cxd2880_dbg_regs_request req;
	struct cxd2880_dbg_regs_poke poke;
	bool is_poke;

	CHECK(parse_command(command, &req, &poke, &is_poke) == 0);
	CHECK(!is_poke);
	CHECK(req.tgt == tgt);
	CHECK(req.bank == bank);
	CHECK(req.addr == addr);
	CHECK(req.len == len);
	CHECK(poke.len == 0);
}

static void check_poke(const char *command, enum cxd2880_io_tgt tgt, u8 bank,
		       u8 addr, const u8 *data, unsigned int len)
{
	struct cxd2880_dbg_regs_request req;
	struct cxd2880_dbg_regs_poke poke;
	bool is_poke;

	CHECK(parse_command(command, &req, &poke, &is_poke) == 0);
	CHECK(is_poke);
	CHECK(req.tgt == tgt);
	CHECK(req.bank == bank);
	CHECK(req.addr == addr);
	CHECK(req.len == 0);
	CHECK(poke.len == len);
	CHECK(memcmp(poke.data, data, len) == 0);
}

static void check_invalid(const char *command)
{
	struct cxd2880_dbg_regs_request req;
	struct cxd2880_dbg_regs_poke poke;
	bool is_poke;

	CHECK(parse_command(command, &req, &poke, &is_poke) == -EINVAL);
}

static void test_min_max(void)
{
	CHECK(kstrtou8("255", 0, &(u8){0}) == 0);
	CHECK(kstrtou8("256", 0, &(u8){0}) == -ERANGE);
	CHECK(kstrtou8("0x100", 0, &(u8){0}) == -ERANGE);
	CHECK(kstrtou8("0x", 0, &(u8){0}) == -EINVAL);
	CHECK(kstrtou8("-1", 0, &(u8){0}) == -EINVAL);
	CHECK(kstrtou8("", 0, &(u8){0}) == -EINVAL);
	CHECK(kstrtou8(" 1", 0, &(u8){0}) == -EINVAL);
	CHECK(kstrtou8("1x", 0, &(u8){0}) == -EINVAL);
	CHECK(kstrtou16("65535", 0, &(u16){0}) == 0);
	CHECK(kstrtou16("65536", 0, &(u16){0}) == -ERANGE);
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
	check_invalid("w");
	check_invalid("w sys");
	check_invalid("w sys 0");
	check_invalid("w sys 0 0");
}

static void test_pokes(void)
{
	const u8 first[] = { 0x01, 0x02, 0x03 };
	const u8 wide[16] = { 1, 2, 3, 4, 5, 6, 7, 8,
			      9, 10, 11, 12, 13, 14, 15, 16 };

	check_poke("w sys 0 0x10 0x01 02 3", CXD2880_IO_TGT_SYS, 0, 0x10,
		   first, sizeof(first));
	check_poke("w dmd 3 7 5", CXD2880_IO_TGT_DMD, 3, 7, (const u8[]){ 5 },
		   1);
	check_poke("w sys 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16",
		   CXD2880_IO_TGT_SYS, 0, 0, wide, sizeof(wide));
	check_poke("w sys 0 0xf0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16",
		   CXD2880_IO_TGT_SYS, 0, 0xf0, wide, sizeof(wide));
	check_poke("w sys 0 0xff 1", CXD2880_IO_TGT_SYS, 0, 0xff,
		   (const u8[]){ 1 }, 1);
}

static void test_invalid_pokes(void)
{
	check_invalid("w sys 0 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17");
	check_invalid("w sys 0 0xf1 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16");
	check_invalid("w sys 0 0xff 1 2");
	check_invalid("w sys 0 0 0x100");
	check_invalid("w sys 0 0 -1");
	check_invalid("w sys 0 0 1 garbage");
	check_invalid("w SYS 0 0 1");
}

static void test_format(void)
{
	char out[CXD2880_REG_DUMP_SIZE + 1];
	u8 data[CXD2880_REG_BANK_SIZE];
	unsigned int i;
	int len, newlines;

	memset(data, 0, sizeof(data));
	CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data, 1) == 3);
	CHECK(!strcmp(out, "00\n"));

	data[0] = 0xab;
	data[1] = 0x0f;
	CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data, 2) == 6);
	CHECK(!strcmp(out, "ab 0f\n"));

	for (i = 0; i < sizeof(data); i++)
		data[i] = i;
	CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data, 16) == 48);
	CHECK(!strcmp(out, "00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f\n"));

	CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data, 17) == 51);
	CHECK(!strcmp(out + 48, "10\n"));

	len = cxd2880_dbg_regs_format(out, sizeof(out), data, 256);
	CHECK(len == CXD2880_REG_DUMP_SIZE);
	CHECK(!strncmp(out, "00 01 02 03", 11));
	CHECK(!strcmp(out + len - 3, "ff\n"));
	for (i = 0, newlines = 0; i < (unsigned int)len; i++)
		newlines += out[i] == '\n';
	CHECK(newlines == 16);
	for (i = 0; i < (unsigned int)len; i++)
		CHECK(out[i] == '\n' || out[i] == ' ' ||
		      (out[i] >= '0' && out[i] <= '9') ||
		      (out[i] >= 'a' && out[i] <= 'f'));

	/* The output must fit exactly, trailing NUL included. */
	CHECK(cxd2880_dbg_regs_format(out, CXD2880_REG_DUMP_SIZE, data, 256)
	      == -EINVAL);
	CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data,
				      CXD2880_REG_BANK_SIZE + 1) == -EINVAL);

	CHECK(cxd2880_dbg_regs_format(out, 1, data, 0) == 0);
	CHECK(out[0] == '\0');
}

/*
 * Model of the file protocol: the request is published with a copy under a
 * lock and read back as a snapshot, the way ctx->request pairs with m->lock.
 * ThreadSanitizer fails if that discipline is broken. This tests the model,
 * not the driver's locks.
 */
struct shared_request {
	pthread_mutex_t lock;
	struct cxd2880_dbg_regs_request req;
	unsigned int dumps;
};

static void *publish_thread(void *arg)
{
	struct shared_request *shared = arg;
	unsigned int i;

	for (i = 0; i < 5000; i++) {
		char command[32];
		struct cxd2880_dbg_regs_request req;
		struct cxd2880_dbg_regs_poke poke;
		bool is_poke;

		snprintf(command, sizeof(command), "sys 0 0 %u", 1 + i % 32);
		if (cxd2880_dbg_regs_parse(command, &req, &poke, &is_poke))
			continue;

		pthread_mutex_lock(&shared->lock);
		shared->req = req;
		pthread_mutex_unlock(&shared->lock);
	}

	return NULL;
}

static void *consume_thread(void *arg)
{
	struct shared_request *shared = arg;
	unsigned int i;

	for (i = 0; i < 5000; i++) {
		struct cxd2880_dbg_regs_request snapshot;
		char out[CXD2880_REG_DUMP_SIZE + 1];
		u8 data[CXD2880_REG_BANK_SIZE] = { 0 };

		pthread_mutex_lock(&shared->lock);
		snapshot = shared->req;
		shared->dumps++;
		pthread_mutex_unlock(&shared->lock);

		if (!snapshot.len)
			continue;
		CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data,
					      snapshot.len) ==
		      (int)snapshot.len * 3);
	}

	return NULL;
}

static void test_file_protocol(void)
{
	struct shared_request shared;
	pthread_t publishers[2], consumers[2];
	unsigned int i;

	memset(&shared, 0, sizeof(shared));
	pthread_mutex_init(&shared.lock, NULL);

	for (i = 0; i < 2; i++)
		pthread_create(&publishers[i], NULL, publish_thread, &shared);
	for (i = 0; i < 2; i++)
		pthread_create(&consumers[i], NULL, consume_thread, &shared);
	for (i = 0; i < 2; i++)
		pthread_join(publishers[i], NULL);
	for (i = 0; i < 2; i++)
		pthread_join(consumers[i], NULL);

	CHECK(shared.dumps == 10000);
	pthread_mutex_destroy(&shared.lock);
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

	for (iter = 0; iter < 200000 && failures < 20; iter++) {
		struct cxd2880_dbg_regs_request req;
		struct cxd2880_dbg_regs_poke poke;
		unsigned int i, len = 0;
		unsigned int target = next_random(&state) % 40;
		bool is_poke;

		for (i = 0; i <= target; i++)
			command[len++] =
				alphabet[next_random(&state) %
					 (sizeof(alphabet) - 1)];
		command[len] = '\0';

		memset(&req, 0, sizeof(req));
		memset(&poke, 0, sizeof(poke));
		is_poke = false;

		if (cxd2880_dbg_regs_parse(command, &req, &poke, &is_poke))
			continue;

		/*
		 * Invariants the driver relies on: the dump fits the fixed
		 * buffer and a poke never leaves the selected bank.
		 */
		if (is_poke) {
			CHECK(poke.len >= 1);
			CHECK(poke.len <= CXD2880_REG_POKE_MAX);
			CHECK(poke.len <=
			      (unsigned int)(CXD2880_REG_BANK_SIZE - req.addr));
		} else {
			CHECK(req.len >= 1);
			CHECK(req.len <= CXD2880_REG_BANK_SIZE);
			CHECK(req.len <= CXD2880_REG_BANK_SIZE - req.addr);
			CHECK(cxd2880_dbg_regs_format(out, sizeof(out), data,
						      req.len) ==
			      (int)req.len * 3);
		}
	}
}

int main(void)
{
	test_min_max();
	test_reads();
	test_invalid_reads();
	test_pokes();
	test_invalid_pokes();
	test_format();
	test_file_protocol();
	test_fuzz();

	if (failures) {
		fprintf(stderr, "%u check(s) failed\n", failures);
		return EXIT_FAILURE;
	}

	printf("all checks passed\n");
	return EXIT_SUCCESS;
}
