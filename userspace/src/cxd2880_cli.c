// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880 - tune a Sony CXD2880 tuner on a spidev bus and write MPEG-TS to
 * stdout.
 *
 *   cxd2880 --bus spi0 --freq 608M | ffmpeg -f mpegts -i pipe:0 ...
 */

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cxd2880.h"
#include "cli_parse.h"

#define DEFAULT_BW_HZ 8000000U
#define DEFAULT_SPEED_HZ 50000000U
#define DEFAULT_LOCK_TIMEOUT_MS 5000
#define STATUS_INTERVAL_MS 1000

static volatile sig_atomic_t stop_requested;

static void on_signal(int sig)
{
	(void)sig;
	stop_requested = 1;
}

static void usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 --freq 608M --bus spi0 [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, spi0.1 or /dev/spidev0.1 (default: scan)\n"
"  -c, --cs N             chip select on --bus (default: scan the bus)\n"
"  -f, --freq HZ          centre frequency, 608M/608MHz/608000000\n"
"  -w, --bw HZ            bandwidth, 8M by default\n"
"  -s, --system SYS       auto, t or t2 (default: auto)\n"
"  -p, --plp N            DVB-T2 data PLP id (default: 0)\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --lock-timeout MS  how long to wait for a lock (default: 5000)\n"
"      --pid N            pass only this PID (repeatable)\n"
"      --negative         drop the PIDs instead of passing them\n"
"  -t, --seconds N        stop after N seconds (default: until SIGINT)\n"
"  -n, --packets N        stop after N TS packets\n"
"      --stats            print status to stderr every second\n"
"      --check            tune and report, do not stream\n"
"      --scan             list the CXD2880 tuners on the SPI buses\n"
"      --probe            read the chip id and exit\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"The MPEG-TS stream is written to stdout; status messages go to stderr.\n");
}

static uint64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int resolve_bus(const char *bus, int cs, char *out, size_t outlen)
{
	char **found;
	unsigned int b, c;
	int n;

	if (!bus) {
		found = calloc(16, sizeof(*found));
		if (!found)
			return -ENOMEM;
		n = cxd2880_discover(NULL, found, 16);
		if (n <= 0) {
			free(found);
			return n < 0 ? n : -ENODEV;
		}
		snprintf(out, outlen, "%s", found[0]);
		fprintf(stderr, "cxd2880: using %s\n", out);
		for (int i = 0; i < n; i++)
			free(found[i]);
		free(found);
		return 0;
	}

	if (strchr(bus, '/')) {
		snprintf(out, outlen, "%s", bus);
		return 0;
	}

	if (cs >= 0 && sscanf(bus, "spi%u", &b) == 1) {
		snprintf(out, outlen, "/dev/spidev%u.%d", b, cs);
		return 0;
	}

	if (sscanf(bus, "spi%u.%u", &b, &c) == 2) {
		snprintf(out, outlen, "/dev/spidev%u.%u", b, c);
		return 0;
	}

	found = calloc(16, sizeof(*found));
	if (!found)
		return -ENOMEM;
	n = cxd2880_discover(bus, found, 16);
	if (n <= 0) {
		free(found);
		return n < 0 ? n : -ENODEV;
	}
	snprintf(out, outlen, "%s", found[0]);
	if (n > 1)
		fprintf(stderr, "cxd2880: %d tuners on %s, using %s\n", n, bus,
			out);
	for (int i = 0; i < n; i++)
		free(found[i]);
	free(found);
	return 0;
}

static const char *std_name(enum cxd2880_std std)
{
	switch (std) {
	case CXD2880_DVBT:
		return "DVB-T";
	case CXD2880_DVBT2:
		return "DVB-T2";
	default:
		return "auto";
	}
}

static void print_status(const struct cxd2880_status *st)
{
	if (st->snr_mdb >= 0)
		fprintf(stderr,
			"freq=%.3fMHz system=%s sync=%d lock=%d snr=%.1fdB\n",
			st->frequency_hz / 1e6, std_name(st->standard),
			st->sync, st->has_lock, st->snr_mdb / 1000.0);
	else
		fprintf(stderr,
			"freq=%.3fMHz system=%s sync=%d lock=%d snr=n/a\n",
			st->frequency_hz / 1e6, std_name(st->standard),
			st->sync, st->has_lock);
}

static int wait_for_lock(struct cxd2880_dev *dev, int timeout_ms,
			 struct cxd2880_status *st)
{
	uint64_t deadline = now_ms() + (uint64_t)timeout_ms;

	for (;;) {
		int ret = cxd2880_read_status(dev, st);

		if (ret)
			return ret;
		if (st->has_lock)
			return 1;
		if (now_ms() >= deadline)
			return 0;
		usleep(200000);
	}
}

static ssize_t write_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	size_t done = 0;

	while (done < len) {
		ssize_t n = write(fd, p + done, len - done);

		if (n < 0) {
			if (errno == EINTR) {
				if (stop_requested)
					break;
				continue;
			}
			return -errno;
		}
		done += (size_t)n;
	}

	return (ssize_t)done;
}

static int scan_tuners(const char *bus)
{
	char **paths = calloc(32, sizeof(*paths));
	int n, i;

	if (!paths)
		return -ENOMEM;

	n = cxd2880_discover(bus, paths, 32);
	if (n < 0) {
		fprintf(stderr, "cxd2880: scan failed: %s\n",
			cxd2880_strerror(n));
		free(paths);
		return 1;
	}

	for (i = 0; i < n; i++) {
		uint8_t id = 0;

		if (cxd2880_probe(paths[i], &id) == 0)
			printf("%s chip=0x%02x\n", paths[i], id);
		free(paths[i]);
	}
	free(paths);

	if (n == 0)
		fprintf(stderr, "cxd2880: no CXD2880 tuner found\n");
	return n > 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
	static const struct option options[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "freq", required_argument, NULL, 'f' },
		{ "bw", required_argument, NULL, 'w' },
		{ "system", required_argument, NULL, 's' },
		{ "plp", required_argument, NULL, 'p' },
		{ "speed", required_argument, NULL, 1 },
		{ "lock-timeout", required_argument, NULL, 2 },
		{ "pid", required_argument, NULL, 3 },
		{ "negative", no_argument, NULL, 4 },
		{ "seconds", required_argument, NULL, 't' },
		{ "packets", required_argument, NULL, 'n' },
		{ "stats", no_argument, NULL, 5 },
		{ "check", no_argument, NULL, 6 },
		{ "scan", no_argument, NULL, 7 },
		{ "probe", no_argument, NULL, 8 },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	char path[256];
	char *bus = NULL;
	int cs = -1;
	uint32_t freq = 0, bw = DEFAULT_BW_HZ, speed = DEFAULT_SPEED_HZ;
	enum cxd2880_std std = CXD2880_AUTO;
	unsigned int plp = 0;
	int lock_timeout = DEFAULT_LOCK_TIMEOUT_MS;
	long seconds = 0;
	long long packets = 0;
	int check = 0, scan = 0, probe = 0, stats = 0, quiet = 0;
	int negative = 0;
	uint16_t pids[16];
	size_t pid_count = 0;
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_status st;
	int opt, ret;

	while ((opt = getopt_long(argc, argv, "b:c:f:w:s:p:t:n:qh", options,
				  NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'f':
			if (cxd2880_parse_freq(optarg, &freq)) {
				fprintf(stderr, "cxd2880: bad frequency '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 'w':
			if (cxd2880_parse_bw(optarg, &bw)) {
				fprintf(stderr, "cxd2880: bad bandwidth '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 's':
			if (!strcmp(optarg, "t") || !strcmp(optarg, "dvbt"))
				std = CXD2880_DVBT;
			else if (!strcmp(optarg, "t2") ||
				 !strcmp(optarg, "dvbt2"))
				std = CXD2880_DVBT2;
			else if (!strcmp(optarg, "auto"))
				std = CXD2880_AUTO;
			else {
				fprintf(stderr, "cxd2880: bad system '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 'p':
			plp = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 't':
			seconds = strtol(optarg, NULL, 0);
			break;
		case 'n':
			packets = strtoll(optarg, NULL, 0);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			usage(stdout);
			return 0;
		case 1:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 2:
			lock_timeout = atoi(optarg);
			break;
		case 3:
			if (pid_count >= 16) {
				fprintf(stderr, "cxd2880: at most 16 PIDs\n");
				return 2;
			}
			pids[pid_count++] = (uint16_t)strtoul(optarg, NULL, 0);
			break;
		case 4:
			negative = 1;
			break;
		case 5:
			stats = 1;
			break;
		case 6:
			check = 1;
			break;
		case 7:
			scan = 1;
			break;
		case 8:
			probe = 1;
			break;
		default:
			usage(stderr);
			return 2;
		}
	}

	if (scan)
		return scan_tuners(bus);

	ret = resolve_bus(bus, cs, path, sizeof(path));
	if (ret) {
		fprintf(stderr, "cxd2880: no tuner on %s: %s\n",
			bus ? bus : "the SPI buses", cxd2880_strerror(ret));
		return 1;
	}

	if (probe) {
		uint8_t id = 0;

		ret = cxd2880_probe(path, &id);
		if (ret) {
			fprintf(stderr, "cxd2880: %s: %s\n", path,
				cxd2880_strerror(ret));
			return 1;
		}
		printf("%s chip=0x%02x\n", path, id);
		return 0;
	}

	if (freq == 0) {
		fprintf(stderr, "cxd2880: --freq is required\n");
		usage(stderr);
		return 2;
	}

	ret = cxd2880_open(&dev, path, speed);
	if (ret) {
		fprintf(stderr, "cxd2880: open %s: %s\n", path,
			cxd2880_strerror(ret));
		return 1;
	}

	if (!quiet)
		fprintf(stderr, "cxd2880: tuned bus %s\n", path);

	ret = cxd2880_tune(dev, freq, bw, std, (uint16_t)plp);
	if (ret) {
		fprintf(stderr, "cxd2880: tune: %s\n", cxd2880_strerror(ret));
		goto fail;
	}

	if (pid_count)
		ret = cxd2880_set_pid_filter(dev, pids, pid_count, negative);
	else
		ret = cxd2880_clear_pid_filter(dev);
	if (ret) {
		fprintf(stderr, "cxd2880: pid filter: %s\n",
			cxd2880_strerror(ret));
		goto fail;
	}

	ret = wait_for_lock(dev, lock_timeout, &st);
	if (ret < 0) {
		fprintf(stderr, "cxd2880: status: %s\n", cxd2880_strerror(ret));
		goto fail;
	}
	if (!quiet)
		print_status(&st);
	if (!ret) {
		fprintf(stderr, "cxd2880: no lock after %d ms\n", lock_timeout);
		if (check)
			goto fail;
	}

	if (check) {
		cxd2880_close(dev);
		return ret ? 0 : 1;
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, on_signal);

	{
		uint8_t *buf = malloc(188 * 1000);
		uint64_t deadline = 0, last_status = now_ms();
		long long total = 0;

		if (!buf) {
			ret = -ENOMEM;
			goto fail;
		}
		if (seconds > 0)
			deadline = now_ms() + (uint64_t)seconds * 1000;

		while (!stop_requested) {
			ssize_t n;
			ssize_t written;

			if (packets > 0 && total >= packets)
				break;
			if (deadline && now_ms() >= deadline)
				break;

			n = cxd2880_read_ts(dev, buf, 188 * 1000, 100);
			if (n < 0) {
				fprintf(stderr, "cxd2880: read TS: %s\n",
					cxd2880_strerror((int)n));
				ret = -1;
				break;
			}
			if (n == 0)
				continue;

			if (packets > 0 && total + n / 188 > packets)
				n = (ssize_t)((packets - total) * 188);

			written = write_all(STDOUT_FILENO, buf, (size_t)n);
			if (written < 0) {
				fprintf(stderr, "cxd2880: write: %s\n",
					cxd2880_strerror((int)written));
				ret = -1;
				break;
			}
			if (written < n)
				break;
			total += n / 188;

			if (stats && now_ms() - last_status >= STATUS_INTERVAL_MS) {
				last_status = now_ms();
				if (cxd2880_read_status(dev, &st) == 0) {
					if (st.snr_mdb >= 0)
						fprintf(stderr,
							"pkts=%lld lock=%d snr=%.1fdB\n",
							total, st.has_lock,
							st.snr_mdb / 1000.0);
					else
						fprintf(stderr,
							"pkts=%lld lock=%d snr=n/a\n",
							total, st.has_lock);
				}
			}
		}

		free(buf);
		if (!quiet && ret == 0)
			fprintf(stderr, "cxd2880: %lld packets, %s\n", total,
				stop_requested ? "stopped" : "done");
	}

	cxd2880_close(dev);
	return ret ? 1 : 0;

fail:
	cxd2880_close(dev);
	return 1;
}
