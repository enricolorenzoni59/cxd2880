// SPDX-License-Identifier: GPL-2.0
/*
 * stream.c - minimal third-party program for libcxd2880.
 *
 * Opens one spidev tuner, tunes a frequency and copies the MPEG-TS packets to
 * a file or stdout. It uses only the public header and the installed library:
 *
 *   cc $(pkg-config --cflags cxd2880) stream.c $(pkg-config --libs cxd2880)
 *
 * It is intentionally smaller than the demo CLI: no scan, no diagnostics and
 * no option parsing beyond what is needed to pick a mux and an output file.
 */

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cxd2880.h"

static volatile sig_atomic_t stop_requested;

static void on_signal(int sig)
{
	(void)sig;
	stop_requested = 1;
}

static void usage(FILE *out)
{
	fprintf(out,
		"usage: stream [options] BUS FREQUENCY [FILE]\n"
		"\n"
		"  BUS        spidev node, e.g. /dev/spidev1.0 or spi1.0\n"
		"  FREQUENCY  centre frequency, e.g. 602M or 602000000\n"
		"  FILE       output file (default: stdout)\n"
		"\n"
		"  -s SYS     auto, t or t2 (default: auto)\n"
		"  -p PLP     DVB-T2 data PLP id (default: 0)\n"
		"  -b HZ      bandwidth, 8M by default\n"
		"  -t SEC     stop after SEC seconds (default: until SIGINT)\n"
		"  -h         this text\n"
		"\n"
		"Exit status: 0 clean stop, 1 runtime error, 2 usage error.\n");
}

static int parse_freq(const char *s, uint32_t *hz)
{
	char *end = NULL;
	unsigned long long v;

	errno = 0;
	v = strtoull(s, &end, 0);
	if (errno || end == s)
		return -1;
	if (*end == 'M' || *end == 'm') {
		v *= 1000000ULL;
		end++;
		if (*end == 'H' || *end == 'h')
			end++;
		if (*end == 'z' || *end == 'Z')
			end++;
	}
	if (*end != '\0' || v == 0 || v > UINT32_MAX)
		return -1;
	*hz = (uint32_t)v;
	return 0;
}

/* Resolve "spi1.0" to a spidev path; leave an explicit path alone. */
static int resolve_bus(const char *bus, char *out, size_t outlen)
{
	unsigned int b, c;

	if (strchr(bus, '/')) {
		if (snprintf(out, outlen, "%s", bus) >= (int)outlen)
			return -1;
		return 0;
	}
	if (sscanf(bus, "spi%u.%u", &b, &c) == 2) {
		if (snprintf(out, outlen, "/dev/spidev%u.%u", b, c) >=
		    (int)outlen)
			return -1;
		return 0;
	}
	return -1;
}

static int write_all(FILE *fp, const unsigned char *buf, size_t len)
{
	size_t done = 0;

	while (done < len) {
		size_t n = fwrite(buf + done, 1, len - done, fp);

		if (n == 0) {
			if (ferror(fp))
				return -1;
			continue;
		}
		done += n;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *bus = NULL;
	const char *out_path = NULL;
	uint32_t freq = 0, bw = 8000000;
	enum cxd2880_std system = CXD2880_AUTO;
	unsigned int plp = 0;
	long seconds = 0;
	unsigned char *buf = NULL;
	char path[256];
	struct cxd2880_dev *dev = NULL;
	FILE *out = stdout;
	int opt, ret = 0;

	if (argc > 1 && !strcmp(argv[1], "--help")) {
		usage(stdout);
		return 0;
	}

	while ((opt = getopt(argc, argv, "s:p:b:t:h")) != -1) {
		switch (opt) {
		case 's':
			if (!strcmp(optarg, "t") || !strcmp(optarg, "dvbt"))
				system = CXD2880_DVBT;
			else if (!strcmp(optarg, "t2") ||
				 !strcmp(optarg, "dvbt2"))
				system = CXD2880_DVBT2;
			else if (!strcmp(optarg, "auto"))
				system = CXD2880_AUTO;
			else {
				fprintf(stderr, "stream: bad system '%s'\n", optarg);
				return 2;
			}
			break;
		case 'p':
			plp = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 'b':
			if (parse_freq(optarg, &bw)) {
				fprintf(stderr, "stream: bad bandwidth '%s'\n", optarg);
				return 2;
			}
			break;
		case 't':
			seconds = strtol(optarg, NULL, 0);
			break;
		case 'h':
			usage(stdout);
			return 0;
		default:
			usage(stderr);
			return 2;
		}
	}

	if (argc - optind < 2) {
		usage(stderr);
		return 2;
	}
	bus = argv[optind];
	if (parse_freq(argv[optind + 1], &freq)) {
		fprintf(stderr, "stream: bad frequency '%s'\n", argv[optind + 1]);
		return 2;
	}
	if (argc - optind >= 3)
		out_path = argv[optind + 2];

	if (resolve_bus(bus, path, sizeof(path))) {
		fprintf(stderr, "stream: cannot resolve bus '%s'\n", bus);
		return 2;
	}

	if (out_path) {
		out = fopen(out_path, "wb");
		if (!out) {
			fprintf(stderr, "stream: %s: %s\n", out_path,
				strerror(errno));
			return 1;
		}
	}

	ret = cxd2880_open(&dev, path, 0);
	if (ret) {
		fprintf(stderr, "stream: open %s: %s\n", path,
			cxd2880_strerror(ret));
		ret = 1;
		goto out;
	}

	ret = cxd2880_tune(dev, freq, bw, system, (uint16_t)plp);
	if (ret) {
		fprintf(stderr, "stream: tune %.3f MHz: %s\n", freq / 1e6,
			cxd2880_strerror(ret));
		ret = 1;
		goto close_dev;
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, SIG_IGN);

	buf = malloc(188 * 1000);
	if (!buf) {
		fprintf(stderr, "stream: out of memory\n");
		ret = 1;
		goto close_dev;
	}

	{
		time_t deadline = seconds > 0 ? time(NULL) + seconds : 0;

		while (!stop_requested) {
			ssize_t n = cxd2880_read_ts(dev, buf, 188 * 1000, 1000);

			if (n < 0) {
				fprintf(stderr, "stream: read TS: %s\n",
					cxd2880_strerror((int)n));
				ret = 1;
				break;
			}
			if (n == 0)
				continue;
			if (write_all(out, buf, (size_t)n)) {
				fprintf(stderr, "stream: write: %s\n",
					strerror(errno));
				ret = 1;
				break;
			}
			if (deadline && time(NULL) >= deadline)
				break;
		}
	}

close_dev:
	cxd2880_close(dev);
out:
	free(buf);
	if (out != stdout) {
		if (fclose(out) != 0 && ret == 0) {
			fprintf(stderr, "stream: close output: %s\n",
				strerror(errno));
			ret = 1;
		}
	} else if (fflush(out) != 0 && ret == 0) {
		fprintf(stderr, "stream: flush stdout: %s\n", strerror(errno));
		ret = 1;
	}
	return ret;
}
