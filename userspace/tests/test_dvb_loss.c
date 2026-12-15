// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the DVB shim's TS loss accounting.
 *
 * The pipe tests use a real non-blocking pipe with nobody reading it, the
 * same state the dvr pipe is in when Tvheadend stops reading: the shim must
 * drop what does not fit, count it, and report how full the pipe got.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880.h"
#include "cxd2880_dvb_loss.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static long long field(const char *text, const char *key)
{
	char pat[64];
	const char *p;

	snprintf(pat, sizeof(pat), "%s=", key);
	for (p = text; (p = strstr(p, pat)); p++)
		if (p == text || p[-1] == '\n')
			return atoll(p + strlen(pat));
	return -1;
}

static void test_max(void)
{
	uint32_t v = 0;

	cxd_dvb_loss_max(&v, 5);
	CHECK(v == 5);
	cxd_dvb_loss_max(&v, 3);
	CHECK(v == 5);
	cxd_dvb_loss_max(&v, 9);
	CHECK(v == 9);
	cxd_dvb_loss_max(&v, 1ULL << 40);
	CHECK(v == UINT32_MAX);
}

static void test_pipe_fits(void)
{
	struct cxd_dvb_loss l;
	uint8_t buf[188 * 10];
	int p[2];

	memset(&l, 0, sizeof(l));
	memset(buf, 0x47, sizeof(buf));
	CHECK(pipe2(p, O_NONBLOCK) == 0);
	CHECK(cxd_dvb_pipe_write(p[1], buf, sizeof(buf), &l) == 0);
	CHECK(l.dvr_drops == 0);
	CHECK(l.dvr_drop_bytes == 0);
	CHECK(l.dvr_fill_max == sizeof(buf));
	close(p[0]);
	close(p[1]);
}

static void test_pipe_full_drops(void)
{
	struct cxd_dvb_loss l;
	size_t len = 1 << 20;
	uint8_t *buf = calloc(1, len);
	int p[2], size;

	memset(&l, 0, sizeof(l));
	CHECK(buf != NULL);
	CHECK(pipe2(p, O_NONBLOCK) == 0);
	fcntl(p[1], F_SETPIPE_SZ, 4096);
	size = fcntl(p[1], F_GETPIPE_SZ);
	CHECK(size > 0 && (size_t)size < len);

	/*
	 * Nobody reads: only whole packet-aligned chunks that fit are queued
	 * (21 packets = 3948 bytes, below PIPE_BUF) and the rest is dropped.
	 */
	CHECK(cxd_dvb_pipe_write(p[1], buf, len, &l) == 0);
	CHECK(l.dvr_drops == 1);
	CHECK(l.dvr_drop_bytes == len - 21 * 188);
	CHECK(l.dvr_fill_max == 21 * 188);
	/*
	 * A short cumulative wait before dropping, well under the tuner's
	 * ~68 ms FIFO at 24.7 Mbit/s, so a full dvr pipe cannot cause
	 * chip-level loss.
	 */
	CHECK(l.dvr_write_max_us >= 3000);
	CHECK(l.dvr_write_max_us < 80000);

	CHECK(cxd_dvb_pipe_write(p[1], buf, 188, &l) == 0);
	CHECK(l.dvr_drops == 2);
	CHECK(l.dvr_drop_bytes == len - 21 * 188 + 188);
	free(buf);
	close(p[0]);
	close(p[1]);
}

struct slow_reader {
	int fd;
	volatile int stop;
	uint8_t *buf;
	size_t cap;
	size_t len;
};

static void *slow_reader_main(void *arg)
{
	struct slow_reader *r = arg;

	while (!r->stop) {
		ssize_t n = read(r->fd, r->buf + r->len, r->cap - r->len);

		if (n > 0)
			r->len += (size_t)n;
		usleep(5000);
	}
	return NULL;
}

/*
 * A slowly draining consumer must neither reset the wait budget on each
 * partial write nor leave a partial TS packet in the pipe. A 188 kB block
 * (the drained backlog from one read) takes at most the cumulative ~5 ms
 * budget, and what stays in the pipe is a multiple of 188 bytes.
 */
static void test_pipe_slow_consumer(void)
{
	struct cxd_dvb_loss l;
	struct slow_reader r;
	pthread_t tid;
	size_t len = 1000 * 188, i;
	uint8_t *buf = malloc(len);
	uint64_t t0, dt;
	int p[2];

	memset(&l, 0, sizeof(l));
	CHECK(buf != NULL);
	if (!buf)
		return;
	for (i = 0; i < len; i++)
		buf[i] = (uint8_t)(i * 31 + 7);
	CHECK(pipe2(p, O_NONBLOCK) == 0);
	fcntl(p[1], F_SETPIPE_SZ, 4096);
	memset(&r, 0, sizeof(r));
	r.fd = p[0];
	r.buf = malloc(len);
	r.cap = len;
	CHECK(r.buf != NULL);
	CHECK(pthread_create(&tid, NULL, slow_reader_main, &r) == 0);

	t0 = cxd_dvb_now_us();
	CHECK(cxd_dvb_pipe_write(p[1], buf, len, &l) == 0);
	dt = cxd_dvb_now_us() - t0;

	/* Let the reader collect whatever the writer queued. */
	{
		uint64_t deadline = cxd_dvb_now_us() + 2000000ull;

		while (r.len + l.dvr_drop_bytes < len &&
		       cxd_dvb_now_us() < deadline)
			usleep(1000);
	}
	r.stop = 1;
	pthread_join(tid, NULL);

	CHECK(dt < 100000);
	CHECK(l.dvr_drop_bytes % 188 == 0);
	CHECK(r.len % 188 == 0);
	CHECK(r.len + l.dvr_drop_bytes == len);
	CHECK(r.len > 0);
	CHECK(memcmp(r.buf, buf, r.len) == 0);

	free(r.buf);
	free(buf);
	close(p[0]);
	close(p[1]);
}

static void test_pipe_closed_reader(void)
{
	struct cxd_dvb_loss l;
	uint8_t buf[188];
	int p[2];

	memset(&l, 0, sizeof(l));
	memset(buf, 0x47, sizeof(buf));
	CHECK(pipe2(p, O_NONBLOCK) == 0);
	close(p[0]);
	signal(SIGPIPE, SIG_IGN);
	CHECK(cxd_dvb_pipe_write(p[1], buf, sizeof(buf), &l) < 0);
	CHECK(errno == EPIPE);
	CHECK(l.dvr_drops == 0);
	close(p[1]);
}

static void test_fill_after_original_reader_closed(void)
{
	struct cxd_dvb_loss l;
	uint8_t buf[188 * 10];
	int p[2], dup_rd;

	memset(&l, 0, sizeof(l));
	memset(buf, 0x47, sizeof(buf));
	CHECK(pipe2(p, O_NONBLOCK) == 0);
	/*
	 * net_dup() + net_close() leave the adapter's dvr_rd closed while the
	 * stream continues through the duplicate. The fill level must still be
	 * sampled from the stable write end.
	 */
	dup_rd = dup(p[0]);
	CHECK(dup_rd >= 0);
	close(p[0]);
	CHECK(cxd_dvb_pipe_write(p[1], buf, sizeof(buf), &l) == 0);
	CHECK(l.dvr_drops == 0);
	CHECK(l.dvr_fill_max == sizeof(buf));
	close(dup_rd);
	close(p[1]);
}

static void test_text(void)
{
	struct cxd_dvb_loss l;
	struct cxd2880_ts_stats ts;
	char buf[1024];
	int n;

	memset(&l, 0, sizeof(l));
	memset(&ts, 0, sizeof(ts));
	ts.packets = 1234;
	ts.starts = 2;
	ts.info_errors = 3;
	ts.read_errors = 4;
	ts.overflow = 5;
	ts.underflow = 6;
	ts.max_backlog = 1999;
	l.dvr_drops = 7;
	l.dvr_drop_bytes = 7 * 188;
	l.dvr_fill_max = 65536;
	uint32_t overflow_events = 2;
	l.dvr_write_max_us = 101000;
	l.ts_lock_wait_max_us = 250;
	l.mon_hold_max_us = 4200;

	n = cxd_dvb_loss_text(&l, &ts, overflow_events, 1048576, buf, sizeof(buf));
	CHECK(n > 0 && (size_t)n == strlen(buf));
	CHECK(field(buf, "pkts") == 1234);
	CHECK(field(buf, "starts") == 2);
	CHECK(field(buf, "info_err") == 3);
	CHECK(field(buf, "read_err") == 4);
	CHECK(field(buf, "overflow") == 5);
	CHECK(field(buf, "overflow_events") == 2);
	CHECK(field(buf, "underflow") == 6);
	CHECK(field(buf, "max_backlog") == 1999);
	CHECK(field(buf, "dvr_drops") == 7);
	CHECK(field(buf, "dvr_drop_bytes") == 7 * 188);
	CHECK(field(buf, "dvr_fill_max") == 65536);
	CHECK(field(buf, "dvr_pipe_size") == 1048576);
	CHECK(field(buf, "dvr_write_max_us") == 101000);
	CHECK(field(buf, "ts_lock_wait_max_us") == 250);
	CHECK(field(buf, "mon_hold_max_us") == 4200);

	/* The maxima cover the time since the previous report... */
	CHECK(l.dvr_fill_max == 0);
	CHECK(l.dvr_write_max_us == 0);
	CHECK(l.ts_lock_wait_max_us == 0);
	CHECK(l.mon_hold_max_us == 0);
	/* ...the drops are totals. */
	CHECK(l.dvr_drops == 7);
	CHECK(l.dvr_drop_bytes == 7 * 188);

	/* A closed adapter has no TS counters. */
	n = cxd_dvb_loss_text(&l, NULL, 0, -1, buf, sizeof(buf));
	CHECK(n > 0);
	CHECK(field(buf, "pkts") == -1);
	CHECK(field(buf, "overflow") == -1);
	CHECK(field(buf, "overflow_events") == -1);
	CHECK(field(buf, "dvr_pipe_size") == -1);
	CHECK(field(buf, "dvr_drops") == 7);

	CHECK(cxd_dvb_loss_text(&l, &ts, overflow_events, 1, buf, 16) == -ENOSPC);
	CHECK(cxd_dvb_loss_text(NULL, &ts, overflow_events, 1, buf, sizeof(buf)) == -EINVAL);
	CHECK(cxd_dvb_loss_text(&l, &ts, overflow_events, 1, NULL, 0) == -EINVAL);
}

int main(void)
{
	test_max();
	test_pipe_fits();
	test_pipe_full_drops();
	test_pipe_slow_consumer();
	test_pipe_closed_reader();
	test_fill_after_original_reader_closed();
	test_text();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("test_dvb_loss: ok\n");
	return 0;
}
