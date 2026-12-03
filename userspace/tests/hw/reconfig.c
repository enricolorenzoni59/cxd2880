// SPDX-License-Identifier: GPL-2.0
/*
 * reconfig - change the PID filter in the middle of a stream.
 *
 * Opens one tuner (spidev), tunes, streams for a while, installs a different
 * PID filter while the stream is running and streams again. The stream must
 * not restart (ts_starts stays 1) and packets must keep arriving after the
 * reconfiguration.
 *
 *   cc -O2 -o reconfig reconfig.c $(pkg-config --cflags --libs cxd2880)
 *   ./reconfig /dev/spidev1.0 594M t
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cxd2880.h"


static uint32_t parse_hz(const char *s)
{
	char *end;
	unsigned long v = strtoul(s, &end, 0);

	if (*end == 'M' || *end == 'm')
		v *= 1000000UL;
	else if (*end == 'k' || *end == 'K')
		v *= 1000UL;
	else if (*end == 'G' || *end == 'g')
		v *= 1000000000UL;
	return (uint32_t)v;
}

static int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint64_t stream_for(struct cxd2880_dev *dev, unsigned int ms)
{
	unsigned char buf[188 * 500];
	int64_t deadline = now_ms() + ms;
	uint64_t packets = 0;

	while (now_ms() < deadline) {
		ssize_t n = cxd2880_read_ts(dev, buf, sizeof(buf), 200);

		if (n < 0)
			break;
		packets += (uint64_t)n / 188;
	}
	return packets;
}

int main(int argc, char **argv)
{
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_ts_stats before, after;
	struct cxd2880_pid_stats pid;
	uint16_t first[] = { 0x0000, 0x0011 };
	uint16_t second[] = { 0x0000, 0x0011, 0x0101, 0x0102 };
	uint64_t a, b;
	int ret;

	if (argc < 4) {
		fprintf(stderr, "usage: %s BUS FREQ t|t2\n", argv[0]);
		return 2;
	}

	ret = cxd2880_open(&dev, argv[1], 50000000);
	if (ret) {
		fprintf(stderr, "open: %s\n", cxd2880_strerror(ret));
		return 1;
	}
	ret = cxd2880_tune(dev, parse_hz(argv[2]), 8000000,
			   !strcmp(argv[3], "t2") ? CXD2880_DVBT2 :
			   CXD2880_DVBT, 0);
	if (ret) {
		fprintf(stderr, "tune: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	ret = cxd2880_set_pid_filter(dev, first, 2, 0);
	if (ret) {
		fprintf(stderr, "filter 1: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}
	a = stream_for(dev, 2000);
	cxd2880_get_ts_stats(dev, &before);

	ret = cxd2880_set_pid_filter(dev, second, 4, 0);
	if (ret) {
		fprintf(stderr, "filter 2: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}
	b = stream_for(dev, 2000);
	cxd2880_get_ts_stats(dev, &after);
	cxd2880_get_pid_stats(dev, &pid);

	printf("before=%llu after=%llu starts=%u->%u count=%zu pids=%u,%u,%u,%u\n",
	       (unsigned long long)a, (unsigned long long)b,
	       before.starts, after.starts, pid.count,
	       pid.pid[0].pid, pid.pid[1].pid,
	       pid.count > 2 ? pid.pid[2].pid : 0,
	       pid.count > 3 ? pid.pid[3].pid : 0);

	cxd2880_close(dev);

	if (a == 0 || b == 0 || after.starts != before.starts ||
	    pid.count != 4) {
		fprintf(stderr, "FAIL: reconfiguration disturbed the stream\n");
		return 1;
	}
	printf("ok: reconfigure while streaming\n");
	return 0;
}
