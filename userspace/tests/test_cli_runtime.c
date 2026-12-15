// SPDX-License-Identifier: GPL-2.0
/*
 * CLI streaming runtime helpers: the periodic stats writer must never let a
 * blocked log hold up the TS reader, and the stdout pipe enlargement must be
 * best-effort.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cli_runtime.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static uint64_t now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
}

static int read_line(int fd, char *buf, size_t len, int timeout_ms)
{
	size_t got = 0;
	uint64_t deadline = now_us() + (uint64_t)timeout_ms * 1000ull;

	while (got + 1 < len) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int r = poll(&pfd, 1, (timeout_ms > 0 ? timeout_ms : 0));

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		{
			ssize_t n = read(fd, buf + got, len - 1 - got);

			if (n <= 0)
				break;
			got += (size_t)n;
			if (memchr(buf, '\n', got))
				break;
		}
		if (timeout_ms > 0 && now_us() > deadline)
			break;
	}
	buf[got] = '\0';
	return (int)got;
}

static void test_writer_basic(void)
{
	struct cxd2880_cli_stats_writer w;
	int p[2];
	char line[128];

	CHECK(pipe(p) == 0);
	CHECK(cxd2880_cli_stats_writer_init(&w, p[1]) == 0);
	cxd2880_cli_stats_writer_post(&w, "pkts=1\n");
	CHECK(read_line(p[0], line, sizeof(line), 2000) > 0);
	CHECK(strcmp(line, "pkts=1\n") == 0);
	cxd2880_cli_stats_writer_post(&w, "pkts=2\n");
	CHECK(read_line(p[0], line, sizeof(line), 2000) > 0);
	CHECK(strcmp(line, "pkts=2\n") == 0);
	cxd2880_cli_stats_writer_stop(&w);
	close(p[0]);
	close(p[1]);
}

/*
 * Fill the pipe so the writer thread blocks in write(2). Posting the next
 * snapshot from the TS reader must still return immediately: it only replaces
 * the pending line and signals the condition variable.
 */
static void test_writer_blocked_does_not_block_post(void)
{
	struct cxd2880_cli_stats_writer w;
	char filler[4096];
	uint64_t t0, dt;
	int p[2], flags;

	memset(filler, 'x', sizeof(filler));
	CHECK(pipe(p) == 0);
	flags = fcntl(p[1], F_GETFL);
	CHECK(flags >= 0);
	CHECK(fcntl(p[1], F_SETFL, flags | O_NONBLOCK) == 0);
	for (;;) {
		ssize_t n = write(p[1], filler, sizeof(filler));

		if (n < 0) {
			CHECK(errno == EAGAIN || errno == EWOULDBLOCK);
			break;
		}
	}
	/* Back to blocking: the writer thread will now block on a full pipe. */
	CHECK(fcntl(p[1], F_SETFL, flags & ~O_NONBLOCK) == 0);

	CHECK(cxd2880_cli_stats_writer_init(&w, p[1]) == 0);
	cxd2880_cli_stats_writer_post(&w, "blocked\n");
	usleep(50000);

	t0 = now_us();
	cxd2880_cli_stats_writer_post(&w, "latest\n");
	dt = now_us() - t0;
	CHECK(dt < 50000);

	/* Drain the filler so the writer can finish and stop() can join. */
	{
		uint64_t deadline = now_us() + 2000000ull;

		CHECK(fcntl(p[0], F_SETFL, O_NONBLOCK) == 0);
		while (now_us() < deadline) {
			char scratch[4096];

			if (read(p[0], scratch, sizeof(scratch)) <= 0)
				break;
		}
	}
	cxd2880_cli_stats_writer_stop(&w);
	close(p[0]);
	close(p[1]);
}

/*
 * If the log sink stops draining, stop() must still let the CLI exit instead
 * of joining a writer that is blocked in write(2) forever.
 */
static void test_writer_stop_interrupts_blocked_output(void)
{
	struct cxd2880_cli_stats_writer w;
	char filler[4096];
	uint64_t t0, dt;
	int p[2], flags;

	memset(filler, 'x', sizeof(filler));
	CHECK(pipe(p) == 0);
	flags = fcntl(p[1], F_GETFL);
	CHECK(flags >= 0);
	CHECK(fcntl(p[1], F_SETFL, flags | O_NONBLOCK) == 0);
	for (;;) {
		ssize_t n = write(p[1], filler, sizeof(filler));

		if (n < 0) {
			CHECK(errno == EAGAIN || errno == EWOULDBLOCK);
			break;
		}
	}
	CHECK(fcntl(p[1], F_SETFL, flags & ~O_NONBLOCK) == 0);

	CHECK(cxd2880_cli_stats_writer_init(&w, p[1]) == 0);
	cxd2880_cli_stats_writer_post(&w, "blocked\n");
	usleep(50000);

	t0 = now_us();
	cxd2880_cli_stats_writer_stop(&w);
	dt = now_us() - t0;
	CHECK(dt < 1000000);
	close(p[0]);
	close(p[1]);
}

static void test_enlarge_pipe(void)
{
	int p[2];
	int ret;

	CHECK(pipe(p) == 0);
	CHECK(cxd2880_cli_enlarge_pipe(-1, 1 << 20) == -EINVAL);
	CHECK(cxd2880_cli_enlarge_pipe(p[0], 0) == -EINVAL);
#if defined(F_SETPIPE_SZ) && defined(F_GETPIPE_SZ)
	{
		int old = fcntl(p[0], F_GETPIPE_SZ);

		CHECK(old > 0);
		/* Already large enough: no kernel call needed, always 0. */
		if (old > 0)
			CHECK(cxd2880_cli_enlarge_pipe(p[0], old) == 0);
		ret = cxd2880_cli_enlarge_pipe(p[0], 1 << 20);
		/* Best effort: a host quota/limit can refuse the resize. */
		CHECK(ret == 0 || ret == -EPERM || ret == -ENOMEM);
		if (ret == 0)
			CHECK(fcntl(p[0], F_GETPIPE_SZ) >= old);
	}
#else
	ret = cxd2880_cli_enlarge_pipe(p[0], 1 << 20);
	CHECK(ret == -ENOTSUP);
#endif
	close(p[0]);
	close(p[1]);
}

int main(void)
{
	test_writer_basic();
	test_writer_blocked_does_not_block_post();
	test_writer_stop_interrupts_blocked_output();
	test_enlarge_pipe();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok: cli runtime\n");
	return 0;
}
