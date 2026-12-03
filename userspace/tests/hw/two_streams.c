// SPDX-License-Identifier: GPL-2.0
/*
 * two_streams - stream two CXD2880 tuners from one process.
 *
 * Both SPI nodes must be bound to spidev (unbind the kernel driver first).
 * Each thread opens its own handle, tunes the same mux and reads until the
 * deadline; the tool prints per-thread packet counts and checks that both
 * streams produced data.
 *
 *   cc -O2 -o two_streams two_streams.c $(pkg-config --cflags --libs cxd2880)
 *   ./two_streams /dev/spidev0.0 /dev/spidev1.0 594M t 10
 */

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cxd2880.h"

struct worker {
	const char *path;
	uint32_t freq_hz;
	enum cxd2880_std std;
	unsigned int seconds;
	int ret;
	uint64_t packets;
	uint32_t overflow;
	uint32_t read_errors;
};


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

static void *run(void *arg)
{
	struct worker *w = arg;
	struct cxd2880_dev *dev = NULL;
	unsigned char buf[188 * 500];
	int64_t deadline;

	w->ret = cxd2880_open(&dev, w->path, 50000000);
	if (w->ret) {
		fprintf(stderr, "%s: open: %s\n", w->path,
			cxd2880_strerror(w->ret));
		return NULL;
	}

	w->ret = cxd2880_tune(dev, w->freq_hz, 8000000, w->std, 0);
	if (w->ret) {
		fprintf(stderr, "%s: tune: %s\n", w->path,
			cxd2880_strerror(w->ret));
		cxd2880_close(dev);
		return NULL;
	}

	deadline = now_ms() + (int64_t)w->seconds * 1000;
	while (now_ms() < deadline) {
		ssize_t n = cxd2880_read_ts(dev, buf, sizeof(buf), 200);

		if (n < 0) {
			fprintf(stderr, "%s: read: %s\n", w->path,
				cxd2880_strerror((int)n));
			break;
		}
		w->packets += (uint64_t)n / 188;
	}

	{
		struct cxd2880_ts_stats st;

		if (cxd2880_get_ts_stats(dev, &st) == 0) {
			w->overflow = st.overflow;
			w->read_errors = st.read_errors;
		}
	}
	cxd2880_close(dev);
	return NULL;
}

int main(int argc, char **argv)
{
	struct worker w[2];
	pthread_t th[2];
	unsigned int i;
	int bad = 0;

	if (argc < 5) {
		fprintf(stderr,
			"usage: %s BUS_A BUS_B FREQ t|t2 SECONDS\n", argv[0]);
		return 2;
	}

	memset(w, 0, sizeof(w));
	for (i = 0; i < 2; i++) {
		w[i].path = argv[1 + i];
		w[i].freq_hz = parse_hz(argv[3]);
		w[i].std = !strcmp(argv[4], "t2") ? CXD2880_DVBT2 :
			CXD2880_DVBT;
		w[i].seconds = (unsigned int)strtoul(argv[5], NULL, 0);
		if (pthread_create(&th[i], NULL, run, &w[i]) != 0) {
			perror("pthread_create");
			return 1;
		}
	}
	for (i = 0; i < 2; i++)
		pthread_join(th[i], NULL);

	for (i = 0; i < 2; i++) {
		printf("%s: ret=%d packets=%llu overflow=%u read_errors=%u\n",
		       w[i].path, w[i].ret,
		       (unsigned long long)w[i].packets, w[i].overflow,
		       w[i].read_errors);
		if (w[i].ret || w[i].packets == 0 || w[i].read_errors)
			bad = 1;
	}
	if (bad)
		return 1;
	printf("ok: two streams\n");
	return 0;
}
