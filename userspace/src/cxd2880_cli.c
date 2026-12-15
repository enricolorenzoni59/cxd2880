// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880 - tune a Sony CXD2880 tuner on a spidev bus and write MPEG-TS to
 * stdout.
 *
 *   cxd2880 --bus spi0 --freq 608M | ffmpeg -f mpegts -i pipe:0 ...
 */

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cxd2880.h"
#ifdef CXD2880_HAVE_CH347
#include "cxd2880_ch347.h"
#endif
#include "cxd2880_checkpoint.h"
#include "cxd2880_diag.h"
#include "cxd2880_iqcap.h"
#include "cxd2880_rt.h"
#include "cxd2880_scanout.h"
#include "cxd2880_stats.h"
#include "cxd2880_tscfg.h"
#include "cli_parse.h"
#include "cli_runtime.h"

#define DEFAULT_BW_HZ 8000000U
#define DEFAULT_SPEED_HZ 50000000U
#define DEFAULT_LOCK_TIMEOUT_MS 5000
#define STATUS_INTERVAL_MS 1000

static volatile sig_atomic_t stop_requested;
static struct cxd2880_dev *scan_dev;
static struct cxd2880_dev *iqcap_dev;
static struct cxd2880_dev *active_dev;

static void on_signal(int sig)
{
	(void)sig;
	stop_requested = 1;
	if (scan_dev)
		cxd2880_scan_cancel(scan_dev);
	if (iqcap_dev)
		cxd2880_iqcap_cancel(iqcap_dev);
	if (active_dev)
		cxd2880_cancel(active_dev);
}

static void install_signals(void)
{
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, on_signal);
}

static void print_version(FILE *f)
{
	fprintf(f, "cxd2880 %s (API %d)\n", cxd2880_version(),
		CXD2880_API_VERSION);
}

static void usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 --freq 608M --bus spi0 [options]\n"
"       cxd2880 status --freq 608M [--system t2] [--json]\n"
"       cxd2880 scan [options]\n"
"       cxd2880 regs --target sys|dmd --bank N --addr N [--len N]\n"
"       cxd2880 cpucmd --cmd HEX [--json]\n"
"       cxd2880 lna [--off-on N --on-off N | --default]\n"
"       cxd2880 tsraw --freq HZ [--seconds N] [--out FILE]\n"
"       cxd2880 iqcap --freq HZ --samples N [--out FILE] [--json]\n"
"       cxd2880 tsconfig [--show] [--pid N ...] [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB). Default: scan\n"
"  -c, --cs N             chip select on --bus (default: scan the bus)\n"
"  -f, --freq HZ          centre frequency, 608M/608MHz/608000000\n"
"  -w, --bw HZ            bandwidth, 8M by default\n"
"  -s, --system SYS       auto, t or t2 (default: auto)\n"
"  -p, --plp N            DVB-T2 data PLP id (default: 0)\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --lock-timeout MS  how long to wait for a lock (default: 5000)\n"
"      --pid N            pass only this PID (repeatable; >16 uses the host)\n"
"      --negative         drop the PIDs instead of passing them\n"
"  -t, --seconds N        stop after N seconds (default: until SIGINT)\n"
"  -n, --packets N        stop after N TS packets\n"
"      --stats            print status to stderr every second\n"
"      --stats-json       emit live diagnostic JSON on stderr\n"
"      --no-rt            do not request real-time streaming priority\n"
"      --check            tune and report, do not stream\n"
"      --log-level L      library diagnostics: none|error|warn|info|debug\n"
"      --scan             list the CXD2880 tuners on the SPI buses\n"
"      --probe            read the chip id and exit\n"
"  -q, --quiet            no status output\n"
"  -V, --version          print the library version and exit\n"
"  -h, --help             this text\n"
"\n"
"The MPEG-TS stream is written to stdout; status messages go to stderr.\n"
"\n"
"Subcommands: scan, status, list, reset, regs, cpucmd, lna, tsconfig, tsraw, iqcap.\n");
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

#ifdef CXD2880_HAVE_CH347
	if (strcmp(bus, CXD2880_CH347_PATH) == 0) {
		if (cs > 0)
			return -EINVAL;
		snprintf(out, outlen, "%s", bus);
		return 0;
	}
#endif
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

static void print_ts_stats(struct cxd2880_dev *dev)
{
	struct cxd2880_ts_stats st;

	if (cxd2880_get_ts_stats(dev, &st))
		return;
	fprintf(stderr,
		"cxd2880: ts starts=%u pkts=%llu bytes=%llu overflow=%u "
		"underflow=%u info_err=%u read_err=%u max_backlog=%u\n",
		st.starts, (unsigned long long)st.packets,
		(unsigned long long)st.bytes, st.overflow, st.underflow,
		st.info_errors, st.read_errors, st.max_backlog);
}

static int format_live_json(struct cxd2880_dev *dev, uint64_t timestamp_ms,
			    char *line, size_t line_len)
{
	struct cxd2880_stats stats;
	struct cxd2880_ts_stats ts;
	char diagnostics[4096];
	int n;

	if (cxd2880_get_stats(dev, &stats) ||
	    cxd2880_stats_format_json(&stats, diagnostics, sizeof(diagnostics)) ||
	    cxd2880_get_ts_stats(dev, &ts))
		return -1;
	diagnostics[strcspn(diagnostics, "\n")] = 0;
	n = snprintf(line, line_len,
		"{\"event\":\"diagnostics\",\"time_ms\":%llu,"
		"\"rf\":%s,\"ts\":{\"packets\":%llu,\"bytes\":%llu,"
		"\"overflow\":%u,\"underflow\":%u,\"info_errors\":%u,"
		"\"read_errors\":%u,\"max_backlog\":%u}}\n",
		(unsigned long long)timestamp_ms, diagnostics,
		(unsigned long long)ts.packets, (unsigned long long)ts.bytes,
		ts.overflow, ts.underflow, ts.info_errors, ts.read_errors,
		ts.max_backlog);
	return n < 0 || (size_t)n >= line_len ? -1 : 0;
}

static void print_pid_stats(struct cxd2880_dev *dev)
{
	struct cxd2880_pid_stats st;
	size_t i;

	if (cxd2880_get_pid_stats(dev, &st) || !st.filter_active)
		return;
	fprintf(stderr,
		"cxd2880: pid filter %s%s pids=%zu pkts=%llu bytes=%llu dropped=%llu\n",
		st.negative ? "negative" : "positive",
		st.software ? " (software)" : "",
		st.count, (unsigned long long)st.total_packets,
		(unsigned long long)st.total_bytes,
		(unsigned long long)st.dropped_packets);
	for (i = 0; i < st.count && i < CXD2880_TS_PID_STATS_MAX; i++) {
		if (!st.pid[i].packets)
			continue;
		fprintf(stderr, "cxd2880: pid 0x%04x pkts=%llu bytes=%llu\n",
			st.pid[i].pid, (unsigned long long)st.pid[i].packets,
			(unsigned long long)st.pid[i].bytes);
	}
}

static int wait_for_lock(struct cxd2880_dev *dev, int timeout_ms,
			 struct cxd2880_status *st)
{
	uint64_t deadline = now_ms() + (uint64_t)timeout_ms;

	for (;;) {
		int ret;

		if (stop_requested)
			return -ECANCELED;
		ret = cxd2880_read_status(dev, st);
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

static void status_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 status [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"  -f, --freq HZ          centre frequency, 608M/608MHz/608000000\n"
"  -w, --bw HZ            bandwidth, 8M by default\n"
"  -s, --system t|t2      delivery system (default: auto)\n"
"  -p, --plp N            DVB-T2 data PLP id (default: 0)\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --lock-timeout MS  how long to wait for a lock (default: 5000)\n"
"      --json             print one JSON object\n"
"      --fast             read only the sync/lock state\n"
"      --lna-off-on N     LNA off-to-on threshold 0..255 (with --lna-on-off)\n"
"      --lna-on-off N     LNA on-to-off threshold 0..255\n"
"      --log-level L      library diagnostics: none|error|warn|info|debug\n"
"  -q, --quiet            no progress output\n"
"  -h, --help             this text\n"
"\n"
"Tunes, waits for a lock at most --lock-timeout, then prints one monitor\n"
"snapshot. The snapshot is printed even when no lock was reached.\n");
}

static int status_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_LOCK_TIMEOUT,
		OPT_JSON,
		OPT_FAST,
		OPT_LNA_OFF_ON,
		OPT_LNA_ON_OFF,
		OPT_LOG_LEVEL,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "freq", required_argument, NULL, 'f' },
		{ "bw", required_argument, NULL, 'w' },
		{ "system", required_argument, NULL, 's' },
		{ "plp", required_argument, NULL, 'p' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "lock-timeout", required_argument, NULL, OPT_LOCK_TIMEOUT },
		{ "json", no_argument, NULL, OPT_JSON },
		{ "fast", no_argument, NULL, OPT_FAST },
		{ "lna-off-on", required_argument, NULL, OPT_LNA_OFF_ON },
		{ "lna-on-off", required_argument, NULL, OPT_LNA_ON_OFF },
		{ "log-level", required_argument, NULL, OPT_LOG_LEVEL },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	const char *lna_off_on = NULL, *lna_on_off = NULL;
	int cs = -1;
	uint32_t freq = 0, bw = DEFAULT_BW_HZ, speed = DEFAULT_SPEED_HZ;
	enum cxd2880_std std = CXD2880_AUTO;
	unsigned int plp = 0;
	unsigned int lna_off = 0, lna_on = 0;
	int lock_timeout = DEFAULT_LOCK_TIMEOUT_MS;
	int json = 0, quiet = 0, fast = 0;
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_status st;
	struct cxd2880_stats stats;
	char path[256];
	char buf[4096];
	int opt, ret;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:f:w:s:p:qh", opts,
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
		case 'q':
			quiet = 1;
			break;
		case 'h':
			status_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_LOCK_TIMEOUT:
			lock_timeout = atoi(optarg);
			break;
		case OPT_JSON:
			json = 1;
			break;
		case OPT_FAST:
			fast = 1;
			break;
		case OPT_LNA_OFF_ON:
			lna_off_on = optarg;
			break;
		case OPT_LNA_ON_OFF:
			lna_on_off = optarg;
			break;
		case OPT_LOG_LEVEL: {
			enum cxd2880_log_level level;

			if (cxd2880_parse_log_level(optarg, &level)) {
				fprintf(stderr, "cxd2880: bad --log-level '%s'\n",
					optarg);
				return 2;
			}
			cxd2880_set_log_level(level);
			break;
		}
		default:
			status_usage(stderr);
			return 2;
		}
	}

	if (freq == 0) {
		fprintf(stderr, "cxd2880: --freq is required\n");
		status_usage(stderr);
		return 2;
	}

	ret = resolve_bus(bus, cs, path, sizeof(path));
	if (ret) {
		fprintf(stderr, "cxd2880: no tuner on %s: %s\n",
			bus ? bus : "the SPI buses", cxd2880_strerror(ret));
		return 1;
	}

	ret = cxd2880_open(&dev, path, speed);
	if (ret) {
		fprintf(stderr, "cxd2880: open %s: %s\n", path,
			cxd2880_strerror(ret));
		return 1;
	}

	if (!quiet)
		fprintf(stderr, "cxd2880: tuned bus %s\n", path);

	if (lna_off_on || lna_on_off) {
		if (cxd2880_parse_lna_pair(lna_off_on, lna_on_off,
					   &lna_off, &lna_on)) {
			fprintf(stderr,
				"cxd2880: --lna-off-on and --lna-on-off must both be 0..255\n");
			cxd2880_close(dev);
			return 2;
		}
		ret = cxd2880_set_lna_thresholds(dev, lna_off, lna_on);
		if (ret) {
			fprintf(stderr, "cxd2880: lna: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
	}

	ret = cxd2880_tune(dev, freq, bw, std, (uint16_t)plp);
	if (ret) {
		fprintf(stderr, "cxd2880: tune: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	ret = wait_for_lock(dev, lock_timeout, &st);
	if (ret < 0) {
		fprintf(stderr, "cxd2880: status: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}
	if (!ret && !quiet)
		fprintf(stderr, "cxd2880: no lock after %d ms\n", lock_timeout);

	if (fast) {
		ret = cxd2880_read_status_fast(dev, &st);
		if (ret) {
			fprintf(stderr, "cxd2880: status: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		if (json)
			ret = cxd2880_status_format_json(&st, buf, sizeof(buf));
		else
			ret = cxd2880_status_format_table(&st, buf, sizeof(buf));
	} else {
		ret = cxd2880_get_stats(dev, &stats);
		if (ret) {
			fprintf(stderr, "cxd2880: stats: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		if (json)
			ret = cxd2880_stats_format_json(&stats, buf, sizeof(buf));
		else
			ret = cxd2880_stats_format_table(&stats, buf, sizeof(buf));
	}
	if (ret) {
		fprintf(stderr, "cxd2880: format: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	fputs(buf, stdout);
	cxd2880_close(dev);
	return 0;
}


/* ------------------------------------------------------------------ */
/* Diagnostic commands                                                 */
/* ------------------------------------------------------------------ */

static int diag_open(const char *bus, int cs, uint32_t speed,
		     struct cxd2880_dev **dev, char *path, size_t pathlen)
{
	int ret;

	ret = resolve_bus(bus, cs, path, pathlen);
	if (ret) {
		fprintf(stderr, "cxd2880: no tuner on %s: %s\n",
			bus ? bus : "the SPI buses", cxd2880_strerror(ret));
		return ret;
	}

	ret = cxd2880_open(dev, path, speed);
	if (ret)
		fprintf(stderr, "cxd2880: open %s: %s\n", path,
			cxd2880_strerror(ret));
	return ret;
}

static int parse_u8(const char *text, unsigned int *out)
{
	char *end;
	unsigned long value;

	errno = 0;
	value = strtoul(text, &end, 0);
	if (errno || end == text || *end || value > 0xff)
		return -EINVAL;
	*out = (unsigned int)value;
	return 0;
}

static void regs_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 regs [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --target sys|dmd   register target (required)\n"
"      --bank N           register bank 0..255 (default: 0)\n"
"      --addr N           first register 0..255 (default: 0)\n"
"      --len N            bytes to read, 1..256 (default: 1)\n"
"      --write HEXBYTES   write up to 16 bytes instead of reading\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"A read prints a hex dump on stdout, sixteen bytes per line. A write prints\n"
"nothing on stdout. The request must stay inside one 256-byte bank.\n");
}

static int regs_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_TARGET,
		OPT_BANK,
		OPT_ADDR,
		OPT_LEN,
		OPT_WRITE,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "target", required_argument, NULL, OPT_TARGET },
		{ "bank", required_argument, NULL, OPT_BANK },
		{ "addr", required_argument, NULL, OPT_ADDR },
		{ "len", required_argument, NULL, OPT_LEN },
		{ "write", required_argument, NULL, OPT_WRITE },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	const char *target_name = NULL;
	int cs = -1;
	uint32_t speed = DEFAULT_SPEED_HZ;
	unsigned int bank = 0, addr = 0, len = 1;
	int len_set = 0, quiet = 0;
	uint8_t data[CXD2880_REG_BANK_SIZE];
	uint8_t write_data[CXD2880_REG_POKE_MAX];
	size_t write_len = 0, read_len;
	int have_write = 0;
	enum cxd2880_reg_target target;
	struct cxd2880_dev *dev = NULL;
	char path[256];
	char dump[CXD2880_REG_BANK_SIZE * 3 + 1];
	int opt, ret;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			regs_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_TARGET:
			target_name = optarg;
			break;
		case OPT_BANK:
			if (parse_u8(optarg, &bank)) {
				fprintf(stderr, "cxd2880: bad bank '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_ADDR:
			if (parse_u8(optarg, &addr)) {
				fprintf(stderr, "cxd2880: bad address '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_LEN:
			len = (unsigned int)strtoul(optarg, NULL, 0);
			if (len == 0 || len > CXD2880_REG_BANK_SIZE ||
			    len > CXD2880_REG_BANK_SIZE - addr) {
				fprintf(stderr, "cxd2880: bad length '%s'\n",
					optarg);
				return 2;
			}
			len_set = 1;
			break;
		case OPT_WRITE:
			have_write = 1;
			if (cxd2880_diag_parse_hex(optarg, write_data,
						   sizeof(write_data),
						   &write_len)) {
				fprintf(stderr, "cxd2880: bad --write '%s'\n",
					optarg);
				return 2;
			}
			break;
		default:
			regs_usage(stderr);
			return 2;
		}
	}

	if (!target_name ||
	    cxd2880_diag_parse_target(target_name, &target)) {
		fprintf(stderr, "cxd2880: --target sys|dmd is required\n");
		regs_usage(stderr);
		return 2;
	}
	if (have_write && len_set) {
		fprintf(stderr, "cxd2880: --len and --write are exclusive\n");
		return 2;
	}
	if (!have_write && len > CXD2880_REG_BANK_SIZE - addr) {
		fprintf(stderr, "cxd2880: read crosses the bank\n");
		return 2;
	}

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		return 1;

	if (have_write) {
		if (write_len > CXD2880_REG_BANK_SIZE - addr) {
			fprintf(stderr, "cxd2880: write crosses the bank\n");
			cxd2880_close(dev);
			return 2;
		}
		ret = cxd2880_reg_write(dev, target, (uint8_t)bank,
					(uint8_t)addr, write_data, write_len);
		if (ret) {
			fprintf(stderr, "cxd2880: register write: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		if (!quiet)
			fprintf(stderr, "cxd2880: wrote %zu byte(s) to %s bank %u addr 0x%02x\n",
				write_len,
				target == CXD2880_REG_SYS ? "sys" : "dmd",
				bank, addr);
		cxd2880_close(dev);
		return 0;
	}

	read_len = len;
	ret = cxd2880_reg_read(dev, target, (uint8_t)bank, (uint8_t)addr,
			       data, read_len);
	if (ret) {
		fprintf(stderr, "cxd2880: register read: %s\n",
			cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}
	ret = cxd2880_diag_reg_format(dump, sizeof(dump), data, read_len);
	if (ret) {
		fprintf(stderr, "cxd2880: format: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	fputs(dump, stdout);
	cxd2880_close(dev);
	return 0;
}

static void cpucmd_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 cpucmd [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --cmd HEX          command bytes, high byte first (required)\n"
"      --json             print one JSON object\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"Runs one internal-CPU mailbox command and prints the 32-byte result.\n");
}

static int cpucmd_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_CMD,
		OPT_JSON,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "cmd", required_argument, NULL, OPT_CMD },
		{ "json", no_argument, NULL, OPT_JSON },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL, *cmd_text = NULL;
	int cs = -1, quiet = 0, json = 0;
	uint32_t speed = DEFAULT_SPEED_HZ;
	uint8_t cmd[2];
	size_t cmd_len = 0;
	uint16_t command;
	uint8_t result[CXD2880_CPU_RESULT_SIZE];
	struct cxd2880_dev *dev = NULL;
	char path[256];
	char out[CXD2880_CPU_RESULT_SIZE * 3 + 64];
	int opt, ret;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			cpucmd_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_CMD:
			cmd_text = optarg;
			break;
		case OPT_JSON:
			json = 1;
			break;
		default:
			cpucmd_usage(stderr);
			return 2;
		}
	}

	if (!cmd_text ||
	    cxd2880_diag_parse_hex(cmd_text, cmd, sizeof(cmd), &cmd_len) ||
	    cmd_len == 0 || cmd_len > 2) {
		fprintf(stderr, "cxd2880: --cmd takes one or two bytes\n");
		cpucmd_usage(stderr);
		return 2;
	}
	command = cmd_len == 2 ? (uint16_t)((cmd[0] << 8) | cmd[1]) :
				 (uint16_t)(cmd[0] << 8);

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		return 1;

	if (!quiet)
		fprintf(stderr, "cxd2880: cpucmd 0x%04x on %s\n", command,
			path);

	ret = cxd2880_cpu_command(dev, command, result, sizeof(result));
	if (ret) {
		fprintf(stderr, "cxd2880: cpucmd: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	if (json)
		ret = cxd2880_diag_cpu_format_json(out, sizeof(out), command,
						   result, sizeof(result));
	else
		ret = cxd2880_diag_cpu_format(out, sizeof(out), result,
					      sizeof(result));
	if (ret) {
		fprintf(stderr, "cxd2880: format: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	fputs(out, stdout);
	cxd2880_close(dev);
	return 0;
}

static void lna_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 lna [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --off-on N         off-to-on threshold 0..255\n"
"      --on-off N         on-to-off threshold 0..255\n"
"      --default          restore the SDK thresholds\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"With no --off-on/--on-off pair and no --default, prints the thresholds the\n"
"tuner currently uses as \"OFF_ON ON_OFF\". Both thresholds are required to\n"
"set an override; it applies to every air-table entry and survives wake.\n");
}

static int lna_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_OFF_ON,
		OPT_ON_OFF,
		OPT_DEFAULT,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "off-on", required_argument, NULL, OPT_OFF_ON },
		{ "on-off", required_argument, NULL, OPT_ON_OFF },
		{ "default", no_argument, NULL, OPT_DEFAULT },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	int cs = -1, quiet = 0, is_default = 0;
	int have_off_on = 0, have_on_off = 0;
	unsigned int off_on = 0, on_off = 0;
	uint32_t speed = DEFAULT_SPEED_HZ;
	struct cxd2880_dev *dev = NULL;
	char path[256];
	int opt, ret;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			lna_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_OFF_ON:
			have_off_on = 1;
			if (parse_u8(optarg, &off_on)) {
				fprintf(stderr, "cxd2880: bad --off-on '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_ON_OFF:
			have_on_off = 1;
			if (parse_u8(optarg, &on_off)) {
				fprintf(stderr, "cxd2880: bad --on-off '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_DEFAULT:
			is_default = 1;
			break;
		default:
			lna_usage(stderr);
			return 2;
		}
	}

	if (is_default && (have_off_on || have_on_off)) {
		fprintf(stderr, "cxd2880: --default and thresholds are exclusive\n");
		return 2;
	}
	if (have_off_on != have_on_off) {
		fprintf(stderr, "cxd2880: set both --off-on and --on-off\n");
		return 2;
	}

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		return 1;

	if (have_off_on) {
		ret = cxd2880_set_lna_thresholds(dev, off_on, on_off);
		if (ret) {
			fprintf(stderr, "cxd2880: lna: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		if (!quiet)
			fprintf(stderr, "cxd2880: lna thresholds %u %u\n",
				off_on, on_off);
	} else if (is_default) {
		ret = cxd2880_reset_lna_thresholds(dev);
		if (ret) {
			fprintf(stderr, "cxd2880: lna: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		if (!quiet)
			fprintf(stderr, "cxd2880: lna thresholds default\n");
	} else {
		uint8_t data[2];

		ret = cxd2880_reg_read(dev, CXD2880_REG_SYS, 0x12, 0x10, data,
				       sizeof(data));
		if (ret) {
			fprintf(stderr, "cxd2880: lna read: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
		printf("%u %u\n", data[0], data[1]);
	}

	cxd2880_close(dev);
	return 0;
}

static void tsraw_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 tsraw [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"  -f, --freq HZ          centre frequency, 608M/608MHz/608000000\n"
"  -w, --bw HZ            bandwidth, 8M by default\n"
"  -s, --system SYS       auto, t or t2 (default: auto)\n"
"  -p, --plp N            DVB-T2 data PLP id (default: 0)\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --lock-timeout MS  how long to wait for a lock (default: 5000)\n"
"  -t, --seconds N        stop after N seconds (default: until SIGINT)\n"
"  -n, --packets N        stop after N TS packets\n"
"      --out FILE         write the capture to FILE (default: stdout)\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"Captures the transport stream straight from the demodulator, before any PID\n"
"filter. The stream is written to stdout unless --out is given; status\n"
"messages go to stderr.\n");
}

static int tsraw_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_LOCK_TIMEOUT,
		OPT_OUT,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "freq", required_argument, NULL, 'f' },
		{ "bw", required_argument, NULL, 'w' },
		{ "system", required_argument, NULL, 's' },
		{ "plp", required_argument, NULL, 'p' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "lock-timeout", required_argument, NULL, OPT_LOCK_TIMEOUT },
		{ "seconds", required_argument, NULL, 't' },
		{ "packets", required_argument, NULL, 'n' },
		{ "out", required_argument, NULL, OPT_OUT },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	const char *out_path = NULL;
	int cs = -1, quiet = 0;
	uint32_t freq = 0, bw = DEFAULT_BW_HZ, speed = DEFAULT_SPEED_HZ;
	enum cxd2880_std std = CXD2880_AUTO;
	unsigned int plp = 0;
	int lock_timeout = DEFAULT_LOCK_TIMEOUT_MS;
	long seconds = 0;
	long long packets = 0;
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_status st;
	char path[256];
	int out_fd = STDOUT_FILENO, close_out = 0;
	uint8_t *buf = NULL;
	int opt, ret;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:f:w:s:p:t:n:qh", opts,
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
			tsraw_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_LOCK_TIMEOUT:
			lock_timeout = atoi(optarg);
			break;
		case OPT_OUT:
			out_path = optarg;
			break;
		default:
			tsraw_usage(stderr);
			return 2;
		}
	}

	if (freq == 0) {
		fprintf(stderr, "cxd2880: --freq is required\n");
		tsraw_usage(stderr);
		return 2;
	}

	if (out_path) {
		out_fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out_fd < 0) {
			fprintf(stderr, "cxd2880: %s: %s\n", out_path,
				strerror(errno));
			return 1;
		}
		close_out = 1;
	}

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		goto fail;

	if (!quiet)
		fprintf(stderr, "cxd2880: tsraw on %s\n", path);

	install_signals();
	active_dev = dev;
	if (stop_requested) {
		active_dev = NULL;
		cxd2880_close(dev);
		return 0;
	}

	ret = cxd2880_tune(dev, freq, bw, std, (uint16_t)plp);
	if (ret) {
		if (ret == -ECANCELED && stop_requested) {
			active_dev = NULL;
			cxd2880_close(dev);
			return 0;
		}
		fprintf(stderr, "cxd2880: tune: %s\n", cxd2880_strerror(ret));
		goto fail;
	}

	ret = wait_for_lock(dev, lock_timeout, &st);
	if (ret < 0) {
		if (ret == -ECANCELED && stop_requested) {
			active_dev = NULL;
			cxd2880_close(dev);
			return 0;
		}
		fprintf(stderr, "cxd2880: status: %s\n", cxd2880_strerror(ret));
		goto fail;
	}
	if (!ret && !quiet)
		fprintf(stderr, "cxd2880: no lock after %d ms, capturing anyway\n",
			lock_timeout);

	buf = malloc(188 * 1000);
	if (!buf) {
		ret = -ENOMEM;
		goto fail;
	}

	{
		uint64_t deadline = 0;
		long long total = 0;

		if (seconds > 0)
			deadline = now_ms() + (uint64_t)seconds * 1000;

		ret = 0;
		while (!stop_requested) {
			ssize_t n, written;

			if (packets > 0 && total >= packets)
				break;
			if (deadline && now_ms() >= deadline)
				break;

			n = cxd2880_read_ts(dev, buf, 188 * 1000, 100);
			if (n < 0) {
				if (n == -ECANCELED && stop_requested)
					break;
				fprintf(stderr, "cxd2880: read TS: %s\n",
					cxd2880_strerror((int)n));
				ret = -1;
				break;
			}
			if (n == 0)
				continue;

			if (packets > 0 && total + n / 188 > packets)
				n = (ssize_t)((packets - total) * 188);

			written = write_all(out_fd, buf, (size_t)n);
			if (written < 0) {
				fprintf(stderr, "cxd2880: write: %s\n",
					cxd2880_strerror((int)written));
				ret = -1;
				break;
			}
			if (written < n)
				break;
			total += n / 188;
		}

		if (!quiet && ret == 0) {
			fprintf(stderr, "cxd2880: %lld packets, %s\n", total,
				stop_requested ? "stopped" : "done");
			print_ts_stats(dev);
		}
	}

	free(buf);
	active_dev = NULL;
	cxd2880_close(dev);
	if (close_out)
		close(out_fd);
	return ret ? 1 : 0;

fail:
	free(buf);
	active_dev = NULL;
	if (dev)
		cxd2880_close(dev);
	if (close_out)
		close(out_fd);
	return 1;
}

static void iqcap_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 iqcap [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"  -f, --freq HZ          centre frequency, 608M/608MHz/608000000\n"
"  -w, --bw HZ            bandwidth, 8M by default\n"
"  -s, --system SYS       auto, t or t2 (default: auto)\n"
"  -p, --plp N            DVB-T2 data PLP id (default: 0)\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --lock-timeout MS  how long to wait for a lock (default: 5000)\n"
"      --samples N        samples to capture, 1..262144 (required)\n"
"      --out FILE         write the capture to FILE (default: stdout)\n"
"      --json             print a JSON summary to stderr\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"Each record is 8 bytes, little-endian: a 32-bit timestamp in nanoseconds\n"
"since the first sample, then 16-bit I and Q samples (12-bit sign-extended).\n"
"The raw stream is written to stdout unless --out is given; diagnostics and\n"
"the --json summary go to stderr.\n");
}

static int iqcap_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_LOCK_TIMEOUT,
		OPT_SAMPLES,
		OPT_OUT,
		OPT_JSON,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "freq", required_argument, NULL, 'f' },
		{ "bw", required_argument, NULL, 'w' },
		{ "system", required_argument, NULL, 's' },
		{ "plp", required_argument, NULL, 'p' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "lock-timeout", required_argument, NULL, OPT_LOCK_TIMEOUT },
		{ "samples", required_argument, NULL, OPT_SAMPLES },
		{ "out", required_argument, NULL, OPT_OUT },
		{ "json", no_argument, NULL, OPT_JSON },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	const char *out_path = NULL;
	int cs = -1, quiet = 0, json = 0;
	uint32_t freq = 0, bw = DEFAULT_BW_HZ, speed = DEFAULT_SPEED_HZ;
	uint32_t samples = 0;
	enum cxd2880_std std = CXD2880_AUTO;
	unsigned int plp = 0;
	int lock_timeout = DEFAULT_LOCK_TIMEOUT_MS;
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_iqcap *cap = NULL;
	struct cxd2880_iqcap_summary summary;
	struct cxd2880_status st;
	char path[256];
	int out_fd = STDOUT_FILENO, close_out = 0;
	uint8_t *buf = NULL;
	int opt, ret, capture_err = 0;

	memset(&summary, 0, sizeof(summary));

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:f:w:s:p:qh", opts,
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
		case 'q':
			quiet = 1;
			break;
		case 'h':
			iqcap_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_LOCK_TIMEOUT:
			lock_timeout = atoi(optarg);
			break;
		case OPT_SAMPLES:
			if (cxd2880_iqcap_parse_samples(optarg, &samples)) {
				fprintf(stderr, "cxd2880: bad sample count '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_OUT:
			out_path = optarg;
			break;
		case OPT_JSON:
			json = 1;
			break;
		default:
			iqcap_usage(stderr);
			return 2;
		}
	}

	if (freq == 0) {
		fprintf(stderr, "cxd2880: --freq is required\n");
		iqcap_usage(stderr);
		return 2;
	}
	if (samples == 0) {
		fprintf(stderr, "cxd2880: --samples is required\n");
		iqcap_usage(stderr);
		return 2;
	}

	if (out_path) {
		out_fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out_fd < 0) {
			fprintf(stderr, "cxd2880: %s: %s\n", out_path,
				strerror(errno));
			return 1;
		}
		close_out = 1;
	}

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		goto fail;

	if (!quiet)
		fprintf(stderr, "cxd2880: iqcap on %s\n", path);

	ret = cxd2880_tune(dev, freq, bw, std, (uint16_t)plp);
	if (ret) {
		fprintf(stderr, "cxd2880: tune: %s\n", cxd2880_strerror(ret));
		goto fail;
	}

	ret = wait_for_lock(dev, lock_timeout, &st);
	if (ret < 0) {
		fprintf(stderr, "cxd2880: status: %s\n", cxd2880_strerror(ret));
		goto fail;
	}
	if (!ret && !quiet)
		fprintf(stderr, "cxd2880: no lock after %d ms, capturing anyway\n",
			lock_timeout);

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, on_signal);

	/*
	 * A signal that arrived before the capture started must not be lost:
	 * cxd2880_iqcap_start() clears the device cancel flag on entry.
	 */
	if (stop_requested) {
		summary.requested = samples;
		summary.cancelled = 1;
	} else {
		iqcap_dev = dev;
		capture_err = cxd2880_iqcap_start(dev, samples, &cap);
		if (!cap) {
			fprintf(stderr, "cxd2880: capture: %s\n",
				cxd2880_strerror(capture_err));
			iqcap_dev = NULL;
			goto fail;
		}
		iqcap_dev = NULL;

		buf = malloc(64 * 1024);
		if (!buf) {
			capture_err = -ENOMEM;
			goto capture_done;
		}

		for (;;) {
			ssize_t n = cxd2880_iqcap_read(cap, buf, 64 * 1024);
			ssize_t written;

			if (n < 0) {
				fprintf(stderr, "cxd2880: read capture: %s\n",
					cxd2880_strerror((int)n));
				capture_err = (int)n;
				break;
			}
			if (n == 0)
				break;

			written = write_all(out_fd, buf, (size_t)n);
			if (written < 0) {
				fprintf(stderr, "cxd2880: write: %s\n",
					cxd2880_strerror((int)written));
				capture_err = (int)written;
				break;
			}
			if (written < n)
				break;
		}

capture_done:
		free(buf);
		cxd2880_iqcap_stop(cap, &summary);
	}

	if (capture_err && capture_err != -ECANCELED)
		fprintf(stderr, "cxd2880: capture stopped: %s\n",
			cxd2880_strerror(capture_err));

	if (json) {
		char line[256];

		if (!cxd2880_iqcap_format_json(line, sizeof(line), &summary))
			fputs(line, stderr);
	} else if (!quiet && (!capture_err || capture_err == -ECANCELED)) {
		fprintf(stderr,
			"cxd2880: %u of %u samples, %llu bytes%s\n",
			summary.captured, summary.requested,
			(unsigned long long)summary.bytes,
			summary.cancelled ? ", cancelled" : "");
	}

	cxd2880_iqcap_free(cap);
	cxd2880_close(dev);
	if (close_out)
		close(out_fd);
	if (capture_err && capture_err != -ECANCELED)
		return 1;
	return summary.cancelled ? 130 : 0;

fail:
	cxd2880_iqcap_free(cap);
	if (dev)
		cxd2880_close(dev);
	if (close_out)
		close(out_fd);
	return 1;
}

static void tsconfig_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 tsconfig [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --show             print the current configuration (default)\n"
"      --pin-current N    TS pin current, 0..0x3f\n"
"      --pin-pullup N     TS pin pull-up, 0..0x3f\n"
"      --pin-pullup-manual / --no-pin-pullup-manual\n"
"      --pin-high / --pin-low\n"
"                         drive the parallel TS pin (not on SPI)\n"
"      --tsclock-hz HZ    full/half, 27000000 or 13500000\n"
"      --byte-clock N     manual byte clock, 0..0xff\n"
"      --packet-gap N     TS packet gap, 0..7\n"
"      --backwards / --no-backwards\n"
"      --pwm N            PWM value, 0..0x1000\n"
"      --interrupt MASK   interrupt mask, 0..0xffff\n"
"      --buf-almost-empty N   TS buffer threshold, 0..0x7ff\n"
"      --buf-almost-full N    TS buffer threshold, 0..0x7ff\n"
"      --buf-read-ready N     TS buffer threshold, 0..0x7ff\n"
"      --pid N            add a PID to the filter (repeatable, max 16)\n"
"      --negative         drop the listed PIDs instead of passing them\n"
"      --json             print one JSON object\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"Applies the requested knobs, then reads the chip back and prints the\n"
"resulting configuration. A PID list longer than 16 entries is an error, not\n"
"a silent truncation. The parallel TS pin level is not programmable over SPI.\n");
}

static int tsconfig_range(const char *name, const char *text, uint32_t min,
			  uint32_t max, uint32_t *out)
{
	int ret = cxd2880_tscfg_parse_u32(text, min, max, out);

	if (ret) {
		if (ret == -ERANGE)
			fprintf(stderr, "cxd2880: %s out of range: '%s'\n",
				name, text);
		else
			fprintf(stderr, "cxd2880: bad %s '%s'\n", name, text);
	}
	return ret;
}

static int tsconfig_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000,
		OPT_JSON,
		OPT_SHOW,
		OPT_PIN_CURRENT,
		OPT_PIN_PULLUP,
		OPT_PIN_PULLUP_MANUAL,
		OPT_NO_PIN_PULLUP_MANUAL,
		OPT_PIN_HIGH,
		OPT_PIN_LOW,
		OPT_TSCLOCK,
		OPT_BYTE_CLOCK,
		OPT_PACKET_GAP,
		OPT_BACKWARDS,
		OPT_NO_BACKWARDS,
		OPT_PWM,
		OPT_INTERRUPT,
		OPT_BUF_EMPTY,
		OPT_BUF_FULL,
		OPT_BUF_RRDY,
		OPT_PID,
		OPT_NEGATIVE,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "json", no_argument, NULL, OPT_JSON },
		{ "show", no_argument, NULL, OPT_SHOW },
		{ "pin-current", required_argument, NULL, OPT_PIN_CURRENT },
		{ "pin-pullup", required_argument, NULL, OPT_PIN_PULLUP },
		{ "pin-pullup-manual", no_argument, NULL, OPT_PIN_PULLUP_MANUAL },
		{ "no-pin-pullup-manual", no_argument, NULL,
		  OPT_NO_PIN_PULLUP_MANUAL },
		{ "pin-high", no_argument, NULL, OPT_PIN_HIGH },
		{ "pin-low", no_argument, NULL, OPT_PIN_LOW },
		{ "tsclock-hz", required_argument, NULL, OPT_TSCLOCK },
		{ "byte-clock", required_argument, NULL, OPT_BYTE_CLOCK },
		{ "packet-gap", required_argument, NULL, OPT_PACKET_GAP },
		{ "backwards", no_argument, NULL, OPT_BACKWARDS },
		{ "no-backwards", no_argument, NULL, OPT_NO_BACKWARDS },
		{ "pwm", required_argument, NULL, OPT_PWM },
		{ "interrupt", required_argument, NULL, OPT_INTERRUPT },
		{ "buf-almost-empty", required_argument, NULL, OPT_BUF_EMPTY },
		{ "buf-almost-full", required_argument, NULL, OPT_BUF_FULL },
		{ "buf-read-ready", required_argument, NULL, OPT_BUF_RRDY },
		{ "pid", required_argument, NULL, OPT_PID },
		{ "negative", no_argument, NULL, OPT_NEGATIVE },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	int cs = -1, quiet = 0, json = 0, show = 0, negative = 0;
	int have_negative = 0;
	uint32_t speed = DEFAULT_SPEED_HZ, value;
	uint16_t pids[CXD2880_TS_PID_SLOTS];
	size_t npids = 0;
	struct cxd2880_ts_config cfg;
	struct cxd2880_dev *dev = NULL;
	char path[256];
	char out[4096];
	int opt, ret;

	memset(&cfg, 0, sizeof(cfg));

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			tsconfig_usage(stdout);
			return 0;
		case OPT_SPEED:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_JSON:
			json = 1;
			break;
		case OPT_SHOW:
			show = 1;
			break;
		case OPT_PIN_CURRENT:
			if (tsconfig_range("--pin-current", optarg, 0, 0x3f,
					   &value))
				return 2;
			cfg.pin_current = value;
			cfg.fields |= CXD2880_TS_FIELD_PIN_CURRENT;
			break;
		case OPT_PIN_PULLUP:
			if (tsconfig_range("--pin-pullup", optarg, 0, 0x3f,
					   &value))
				return 2;
			cfg.pin_pullup = value;
			cfg.fields |= CXD2880_TS_FIELD_PIN_PULLUP;
			break;
		case OPT_PIN_PULLUP_MANUAL:
			cfg.pin_pullup_manual = 1;
			cfg.fields |= CXD2880_TS_FIELD_PIN_PULLUP_MANUAL;
			break;
		case OPT_NO_PIN_PULLUP_MANUAL:
			cfg.pin_pullup_manual = 0;
			cfg.fields |= CXD2880_TS_FIELD_PIN_PULLUP_MANUAL;
			break;
		case OPT_PIN_HIGH:
			cfg.pin_output_enable = 1;
			cfg.pin_high = 1;
			cfg.fields |= CXD2880_TS_FIELD_PIN_LEVEL;
			break;
		case OPT_PIN_LOW:
			cfg.pin_output_enable = 1;
			cfg.pin_high = 0;
			cfg.fields |= CXD2880_TS_FIELD_PIN_LEVEL;
			break;
		case OPT_TSCLOCK:
			ret = cxd2880_tscfg_parse_clock(optarg, &cfg.clock_mode);
			if (ret) {
				fprintf(stderr,
					"cxd2880: bad --tsclock-hz '%s' (use full, half, 27000000 or 13500000)\n",
					optarg);
				return 2;
			}
			cfg.fields |= CXD2880_TS_FIELD_CLOCK_MODE;
			break;
		case OPT_BYTE_CLOCK:
			if (tsconfig_range("--byte-clock", optarg, 0, 0xff,
					   &value))
				return 2;
			cfg.byte_clock_manual = value;
			cfg.fields |= CXD2880_TS_FIELD_BYTE_CLOCK;
			break;
		case OPT_PACKET_GAP:
			if (tsconfig_range("--packet-gap", optarg, 0, 7,
					   &value))
				return 2;
			cfg.packet_gap = value;
			cfg.fields |= CXD2880_TS_FIELD_PACKET_GAP;
			break;
		case OPT_BACKWARDS:
			cfg.backwards_compatible = 1;
			cfg.fields |= CXD2880_TS_FIELD_BACKWARDS_COMPATIBLE;
			break;
		case OPT_NO_BACKWARDS:
			cfg.backwards_compatible = 0;
			cfg.fields |= CXD2880_TS_FIELD_BACKWARDS_COMPATIBLE;
			break;
		case OPT_PWM:
			if (tsconfig_range("--pwm", optarg, 0, 0x1000, &value))
				return 2;
			cfg.pwm = value;
			cfg.fields |= CXD2880_TS_FIELD_PWM;
			break;
		case OPT_INTERRUPT:
			if (tsconfig_range("--interrupt", optarg, 0, 0xffff,
					   &value))
				return 2;
			cfg.interrupt = (uint16_t)value;
			cfg.fields |= CXD2880_TS_FIELD_INTERRUPT;
			break;
		case OPT_BUF_EMPTY:
			if (tsconfig_range("--buf-almost-empty", optarg, 0,
					   0x7ff, &value))
				return 2;
			cfg.buf_almost_empty = value;
			cfg.fields |= CXD2880_TS_FIELD_BUF_ALMOST_EMPTY;
			break;
		case OPT_BUF_FULL:
			if (tsconfig_range("--buf-almost-full", optarg, 0,
					   0x7ff, &value))
				return 2;
			cfg.buf_almost_full = value;
			cfg.fields |= CXD2880_TS_FIELD_BUF_ALMOST_FULL;
			break;
		case OPT_BUF_RRDY:
			if (tsconfig_range("--buf-read-ready", optarg, 0,
					   0x7ff, &value))
				return 2;
			cfg.buf_read_ready = value;
			cfg.fields |= CXD2880_TS_FIELD_BUF_READ_READY;
			break;
		case OPT_PID:
			if (npids >= CXD2880_TS_PID_SLOTS) {
				fprintf(stderr,
					"cxd2880: at most %d PIDs fit in the hardware filter\n",
					CXD2880_TS_PID_SLOTS);
				return 2;
			}
			if (cxd2880_tscfg_parse_pid(optarg, &pids[npids])) {
				fprintf(stderr, "cxd2880: bad --pid '%s'\n",
					optarg);
				return 2;
			}
			npids++;
			break;
		case OPT_NEGATIVE:
			negative = 1;
			have_negative = 1;
			break;
		default:
			tsconfig_usage(stderr);
			return 2;
		}
	}

	if (have_negative && npids == 0) {
		fprintf(stderr,
			"cxd2880: --negative needs at least one --pid\n");
		return 2;
	}

	if (npids) {
		size_t i;

		cfg.pid_filter.negative = negative;
		cfg.pid_filter.count = npids;
		for (i = 0; i < npids; i++) {
			cfg.pid_filter.pid[i].pid = pids[i];
			cfg.pid_filter.pid[i].enabled = 1;
		}
		cfg.fields |= CXD2880_TS_FIELD_PID_FILTER;
	}

	/* Nothing to change means show the current configuration. */
	if (!cfg.fields)
		show = 1;

	ret = diag_open(bus, cs, speed, &dev, path, sizeof(path));
	if (ret)
		return 1;

	if (!quiet)
		fprintf(stderr, "cxd2880: tsconfig on %s%s\n", path,
			show ? " (show)" : "");

	if (cfg.fields) {
		ret = cxd2880_ts_config_set(dev, &cfg);
		if (ret) {
			fprintf(stderr, "cxd2880: tsconfig: %s\n",
				cxd2880_strerror(ret));
			cxd2880_close(dev);
			return 1;
		}
	}

	ret = cxd2880_ts_config_get(dev, &cfg);
	if (ret) {
		fprintf(stderr, "cxd2880: tsconfig read: %s\n",
			cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	if (json)
		ret = cxd2880_tscfg_format_json(&cfg, out, sizeof(out));
	else
		ret = cxd2880_tscfg_format_table(&cfg, out, sizeof(out));
	if (ret) {
		fprintf(stderr, "cxd2880: format: %s\n", cxd2880_strerror(ret));
		cxd2880_close(dev);
		return 1;
	}

	fputs(out, stdout);
	cxd2880_close(dev);
	return 0;
}

struct scan_opts {
	const char *bus;
	int cs;
	uint32_t speed;
	const char *band;
	uint32_t start_hz, end_hz, step_hz;
	uint32_t channels[128];
	size_t nchannels;
	uint32_t bws[8];
	size_t nbw;
	enum cxd2880_std system;
	int t2_first;
	enum cxd2880_scan_profile profile;
	enum cxd2880_scan_plp_mode plp_mode;
	uint16_t plps[256];
	size_t nplps;
	unsigned int dwell_ms;
	unsigned int retries;
	int32_t offsets[8];
	size_t noffsets;
	int min_snr_mdb;
	int min_signal_pct;
	int require_ts_lock;
	int report_rf;
	int min_rf_mdbm;
	int identify;
	unsigned int identify_ms;
	unsigned int max_seconds;
	int json;
	int csv;
	const char *out;
	const char *resume;
	const char *checkpoint;
	int dry_run;
	int quiet;
	int verbose;
};

struct scan_out {
	FILE *fp;
	struct cxd2880_dev *dev;	/* for the latest service list */
	int json;
	int csv;
	int header;
	unsigned long count;
	const char *checkpoint;
	int checkpoint_error;
};

static const char *profile_name(enum cxd2880_scan_profile p)
{
	switch (p) {
	case CXD2880_SCAN_PROFILE_ANY:
		return "any";
	case CXD2880_SCAN_PROFILE_LITE:
		return "lite";
	default:
		return "base";
	}
}

static int parse_list_hz(const char *text, uint32_t *out, size_t max,
			 size_t *count)
{
	char *copy, *tok, *save = NULL;
	size_t n = 0;

	copy = strdup(text);
	if (!copy)
		return -ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		if (n >= max) {
			free(copy);
			return -E2BIG;
		}
		if (cxd2880_parse_freq(tok, &out[n])) {
			free(copy);
			return -EINVAL;
		}
		n++;
	}
	free(copy);
	*count = n;
	return n ? 0 : -EINVAL;
}

static int parse_offset_hz(const char *text, int32_t *out, size_t max,
			   size_t *count)
{
	char *copy, *tok, *save = NULL;
	size_t n = 0;

	copy = strdup(text);
	if (!copy)
		return -ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		char *end;
		double v;
		double scale = 1.0;

		if (n >= max) {
			free(copy);
			return -E2BIG;
		}
		errno = 0;
		v = strtod(tok, &end);
		if (errno || end == tok) {
			free(copy);
			return -EINVAL;
		}
		if (*end == 'k' || *end == 'K') {
			scale = 1e3;
			end++;
		} else if (*end == 'm' || *end == 'M') {
			scale = 1e6;
			end++;
		}
		if (*end)
			goto bad;
		out[n++] = (int32_t)(v * scale + (v < 0 ? -0.5 : 0.5));
	}
	free(copy);
	*count = n;
	return n ? 0 : -EINVAL;
bad:
	free(copy);
	return -EINVAL;
}

static int parse_plps(const char *text, struct scan_opts *o)
{
	char *copy, *tok, *save = NULL;
	size_t n = 0;

	if (!strcmp(text, "auto")) {
		o->plp_mode = CXD2880_SCAN_PLP_AUTO;
		return 0;
	}
	if (!strcmp(text, "all")) {
		o->plp_mode = CXD2880_SCAN_PLP_ALL;
		return 0;
	}
	copy = strdup(text);
	if (!copy)
		return -ENOMEM;
	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		char *end;
		unsigned long v;

		if (n >= 256) {
			free(copy);
			return -E2BIG;
		}
		errno = 0;
		v = strtoul(tok, &end, 0);
		if (errno || *end || v > 0xffff) {
			free(copy);
			return -EINVAL;
		}
		o->plps[n++] = (uint16_t)v;
	}
	free(copy);
	if (!n)
		return -EINVAL;
	o->plp_mode = CXD2880_SCAN_PLP_LIST;
	o->nplps = n;
	return 0;
}

static void scan_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 scan [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB) (default: first)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --band uhf|vhf3    band preset (default: uhf)\n"
"      --start HZ         first centre frequency\n"
"      --end HZ           last centre frequency\n"
"      --step HZ          raster (default: 8M UHF, 7M VHF III)\n"
"      --channels LIST    channel list, e.g. 21-24,30,36-38\n"
"      --bw LIST          bandwidth list, e.g. 8M or 8M,7M,6M\n"
"      --system auto|t|t2 delivery system (default: auto)\n"
"      --t2-first         try DVB-T2 before DVB-T in auto\n"
"      --t-first          try DVB-T before DVB-T2 in auto\n"
"      --profile any|base|lite  DVB-T2 profile (default: any)\n"
"      --plp auto|all|LIST      DVB-T2 PLP selection (default: auto)\n"
"      --dwell MS         lock wait per candidate (default: 2500)\n"
"      --retries N        attempts per candidate (default: 1)\n"
"      --offset LIST      fine offsets, e.g. 0,250k,-250k\n"
"      --min-snr DB       minimum SNR to report (default: 0)\n"
"      --min-signal PCT   minimum signal to report (default: 0)\n"
"      --require-ts-lock  keep only candidates with a TS lock\n"
"      --rf-level         report RF level for every candidate\n"
"      --min-rf DBM       skip dwell below this RF level\n"
"      --identify         read PSI/EIT for ONID/TSID/services\n"
"      --identify-ms MS   PSI/EIT read budget (default: 3000)\n"
"      --max-seconds N    stop after N seconds\n"
"      --json             one JSON object per line\n"
"      --csv              CSV with a header\n"
"      --out FILE         write results to FILE\n"
"      --resume FILE      skip frequencies already recorded in FILE\n"
"      --checkpoint FILE  append each result to FILE atomically\n"
"      --dry-run          print the candidate grid only\n"
"      --log-level L      library diagnostics: none|error|warn|info|debug\n"
"  -q, --quiet            no progress output\n"
"  -h, --help             this text\n");
}

static int scan_print(void *opaque, const struct cxd2880_scan_result *r)
{
	struct scan_out *o = opaque;
	const char *prof = r->system == CXD2880_DVBT ? "-" :
			   profile_name(r->profile);
	struct cxd2880_scan_service services[CXD2880_SCAN_MAX_SERVICES];
	size_t nservices = 0;
	char line[CXD2880_SCANOUT_LINE_SIZE];

	if (o->dev) {
		nservices = cxd2880_scan_get_services(o->dev, services,
						      CXD2880_SCAN_MAX_SERVICES);
		if (nservices > CXD2880_SCAN_MAX_SERVICES)
			nservices = CXD2880_SCAN_MAX_SERVICES;
	}

	if (o->json || o->checkpoint)
		cxd2880_scanout_json(line, sizeof(line), r, services, nservices);

	if (o->json) {
		fprintf(o->fp, "%s\n", line);
	} else if (o->csv) {
		if (!o->header) {
			cxd2880_scanout_csv_header(o->fp);
			o->header = 1;
		}
		cxd2880_scanout_csv_row(o->fp, r, services, nservices);
	} else {
		char plp[16], snr[16], cell[16], onid[16], tsid[16], off[24], rf[24];
		char summary[1024];

		if (!o->header) {
			fprintf(o->fp, "%-12s %-6s %-7s %-5s %-4s %-4s "
				"%-5s %-8s %-6s %-9s %-10s %-6s %-6s %-6s %-10s %s\n",
				"frequency", "bw", "system", "prof", "plp",
				"sync", "lock", "snr", "signal", "rf", "offset",
				"cell", "onid", "tsid", "provider", "services");
			o->header = 1;
		}
		if (r->plp < 0)
			snprintf(plp, sizeof(plp), "-");
		else
			snprintf(plp, sizeof(plp), "%d", r->plp);
		if (r->snr_mdb < 0)
			snprintf(snr, sizeof(snr), "n/a");
		else
			snprintf(snr, sizeof(snr), "%.1fdB",
				 r->snr_mdb / 1000.0);
		if (r->cell_id < 0)
			snprintf(cell, sizeof(cell), "-");
		else
			snprintf(cell, sizeof(cell), "%d", r->cell_id);
		if (r->onid < 0)
			snprintf(onid, sizeof(onid), "-");
		else
			snprintf(onid, sizeof(onid), "%d", r->onid);
		if (r->tsid < 0)
			snprintf(tsid, sizeof(tsid), "-");
		else
			snprintf(tsid, sizeof(tsid), "%d", r->tsid);
		snprintf(off, sizeof(off), "%+ld Hz",
			 (long)r->carrier_offset_hz);
		if (r->rf_valid)
			snprintf(rf, sizeof(rf), "%.1fdBm",
				 r->rf_level_mdbm / 1000.0);
		else
			snprintf(rf, sizeof(rf), "-");
		cxd2880_scanout_service_summary(summary, sizeof(summary),
						services, nservices);
		fprintf(o->fp, "%9.3fMHz %-6.1f %-7s %-5s %-4s %-4d %-5d "
			"%-8s %-6d %-9s %-10s %-6s %-6s %-6s %-10s %s\n",
			r->frequency_hz / 1e6, r->bandwidth_hz / 1e6,
			std_name(r->system), prof, plp, r->sync,
			r->ts_lock, snr, r->signal_pct, rf, off,
			cell, onid, tsid,
			r->provider[0] ? r->provider : "-", summary);
	}
	if (o->checkpoint) {
		int ret = cxd2880_checkpoint_append(o->checkpoint, line);

		if (ret && !o->checkpoint_error) {
			fprintf(stderr, "cxd2880: checkpoint %s: %s\n",
				o->checkpoint, cxd2880_strerror(ret));
			o->checkpoint_error = 1;
		}
	}
	o->count++;
	fflush(o->fp);
	return 0;
}

static int scan_main(int argc, char **argv)
{
	enum {
		OPT_SPEED = 1000, OPT_BAND, OPT_START, OPT_END, OPT_STEP,
		OPT_CHANNELS, OPT_BW, OPT_T2_FIRST, OPT_T_FIRST, OPT_PROFILE,
		OPT_PLP, OPT_DWELL, OPT_RETRIES, OPT_OFFSET, OPT_MIN_SNR,
		OPT_MIN_SIGNAL, OPT_REQUIRE_TS, OPT_RF_LEVEL, OPT_MIN_RF,
		OPT_IDENTIFY, OPT_IDENTIFY_MS, OPT_MAX_SECONDS, OPT_JSON,
		OPT_CSV, OPT_OUT, OPT_DRY_RUN, OPT_VERBOSE, OPT_RESUME,
		OPT_CHECKPOINT, OPT_LOG_LEVEL,
	};
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, OPT_SPEED },
		{ "band", required_argument, NULL, OPT_BAND },
		{ "start", required_argument, NULL, OPT_START },
		{ "end", required_argument, NULL, OPT_END },
		{ "step", required_argument, NULL, OPT_STEP },
		{ "channels", required_argument, NULL, OPT_CHANNELS },
		{ "bw", required_argument, NULL, OPT_BW },
		{ "system", required_argument, NULL, 's' },
		{ "t2-first", no_argument, NULL, OPT_T2_FIRST },
		{ "t-first", no_argument, NULL, OPT_T_FIRST },
		{ "profile", required_argument, NULL, OPT_PROFILE },
		{ "plp", required_argument, NULL, OPT_PLP },
		{ "dwell", required_argument, NULL, OPT_DWELL },
		{ "retries", required_argument, NULL, OPT_RETRIES },
		{ "offset", required_argument, NULL, OPT_OFFSET },
		{ "min-snr", required_argument, NULL, OPT_MIN_SNR },
		{ "min-signal", required_argument, NULL, OPT_MIN_SIGNAL },
		{ "require-ts-lock", no_argument, NULL, OPT_REQUIRE_TS },
		{ "rf-level", no_argument, NULL, OPT_RF_LEVEL },
		{ "min-rf", required_argument, NULL, OPT_MIN_RF },
		{ "identify", no_argument, NULL, OPT_IDENTIFY },
		{ "identify-ms", required_argument, NULL, OPT_IDENTIFY_MS },
		{ "max-seconds", required_argument, NULL, OPT_MAX_SECONDS },
		{ "json", no_argument, NULL, OPT_JSON },
		{ "csv", no_argument, NULL, OPT_CSV },
		{ "out", required_argument, NULL, OPT_OUT },
		{ "resume", required_argument, NULL, OPT_RESUME },
		{ "checkpoint", required_argument, NULL, OPT_CHECKPOINT },
		{ "dry-run", no_argument, NULL, OPT_DRY_RUN },
		{ "verbose", no_argument, NULL, OPT_VERBOSE },
		{ "log-level", required_argument, NULL, OPT_LOG_LEVEL },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	struct scan_opts o;
	struct cxd2880_scan_params p;
	struct scan_out out = { 0 };
	struct cxd2880_dev *dev = NULL;
	char path[256];
	char *channels = NULL;
	uint32_t tmp_bw[8];
	uint32_t resume_hz[512];
	size_t resume_count = 0;
	size_t tmp_n = 0;
	int opt, ret;

	memset(&o, 0, sizeof(o));
	o.speed = DEFAULT_SPEED_HZ;
	o.band = "uhf";
	o.system = CXD2880_AUTO;
	o.t2_first = 1;
	o.profile = CXD2880_SCAN_PROFILE_ANY;
	o.plp_mode = CXD2880_SCAN_PLP_AUTO;
	o.dwell_ms = 2500;
	o.retries = 1;
	o.offsets[0] = 0;
	o.noffsets = 1;
	o.identify_ms = 3000;
	o.max_seconds = 0;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:s:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			o.bus = optarg;
			break;
		case 'c':
			o.cs = atoi(optarg);
			break;
		case 's':
			if (!strcmp(optarg, "t") || !strcmp(optarg, "dvbt"))
				o.system = CXD2880_DVBT;
			else if (!strcmp(optarg, "t2") ||
				 !strcmp(optarg, "dvbt2"))
				o.system = CXD2880_DVBT2;
			else if (!strcmp(optarg, "auto"))
				o.system = CXD2880_AUTO;
			else {
				fprintf(stderr, "cxd2880: bad system '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 'q':
			o.quiet = 1;
			break;
		case 'h':
			scan_usage(stdout);
			return 0;
		case OPT_SPEED:
			o.speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case OPT_BAND:
			if (strcmp(optarg, "uhf") && strcmp(optarg, "vhf3")) {
				fprintf(stderr, "cxd2880: bad band '%s'\n", optarg);
				return 2;
			}
			o.band = optarg;
			break;
		case OPT_START:
			if (cxd2880_parse_freq(optarg, &o.start_hz)) {
				fprintf(stderr, "cxd2880: bad start '%s'\n", optarg);
				return 2;
			}
			break;
		case OPT_END:
			if (cxd2880_parse_freq(optarg, &o.end_hz)) {
				fprintf(stderr, "cxd2880: bad end '%s'\n", optarg);
				return 2;
			}
			break;
		case OPT_STEP:
			if (cxd2880_parse_freq(optarg, &o.step_hz)) {
				fprintf(stderr, "cxd2880: bad step '%s'\n", optarg);
				return 2;
			}
			break;
		case OPT_CHANNELS:
			channels = optarg;
			break;
		case OPT_BW:
			if (parse_list_hz(optarg, tmp_bw, 8, &tmp_n)) {
				fprintf(stderr, "cxd2880: bad bandwidth list\n");
				return 2;
			}
			memcpy(o.bws, tmp_bw, tmp_n * sizeof(tmp_bw[0]));
			o.nbw = tmp_n;
			break;
		case OPT_T2_FIRST:
			o.t2_first = 1;
			break;
		case OPT_T_FIRST:
			o.t2_first = 0;
			break;
		case OPT_PROFILE:
			if (!strcmp(optarg, "any"))
				o.profile = CXD2880_SCAN_PROFILE_ANY;
			else if (!strcmp(optarg, "base"))
				o.profile = CXD2880_SCAN_PROFILE_BASE;
			else if (!strcmp(optarg, "lite"))
				o.profile = CXD2880_SCAN_PROFILE_LITE;
			else {
				fprintf(stderr, "cxd2880: bad profile '%s'\n",
					optarg);
				return 2;
			}
			break;
		case OPT_PLP:
			if (parse_plps(optarg, &o)) {
				fprintf(stderr, "cxd2880: bad PLP list\n");
				return 2;
			}
			break;
		case OPT_DWELL:
			o.dwell_ms = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case OPT_RETRIES:
			o.retries = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case OPT_OFFSET:
			if (parse_offset_hz(optarg, o.offsets, 8,
					    &o.noffsets)) {
				fprintf(stderr, "cxd2880: bad offset list\n");
				return 2;
			}
			break;
		case OPT_MIN_SNR:
			o.min_snr_mdb = (int)(atof(optarg) * 1000.0);
			break;
		case OPT_MIN_SIGNAL:
			o.min_signal_pct = atoi(optarg);
			break;
		case OPT_REQUIRE_TS:
			o.require_ts_lock = 1;
			break;
		case OPT_RF_LEVEL:
			o.report_rf = 1;
			break;
		case OPT_MIN_RF:
			o.min_rf_mdbm = (int)(atof(optarg) * 1000.0);
			break;
		case OPT_IDENTIFY:
			o.identify = 1;
			break;
		case OPT_IDENTIFY_MS:
			o.identify_ms = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case OPT_MAX_SECONDS:
			o.max_seconds = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case OPT_JSON:
			o.json = 1;
			break;
		case OPT_CSV:
			o.csv = 1;
			break;
		case OPT_OUT:
			o.out = optarg;
			break;
		case OPT_RESUME:
			o.resume = optarg;
			break;
		case OPT_CHECKPOINT:
			o.checkpoint = optarg;
			break;
		case OPT_DRY_RUN:
			o.dry_run = 1;
			break;
		case OPT_VERBOSE:
			o.verbose = 1;
			break;
		case OPT_LOG_LEVEL: {
			enum cxd2880_log_level level;

			if (cxd2880_parse_log_level(optarg, &level)) {
				fprintf(stderr, "cxd2880: bad --log-level '%s'\n",
					optarg);
				return 2;
			}
			cxd2880_set_log_level(level);
			break;
		}
		default:
			scan_usage(stderr);
			return 2;
		}
	}

	if (o.json && o.csv) {
		fprintf(stderr, "cxd2880: --json and --csv are exclusive\n");
		return 2;
	}

	if (channels) {
		ret = cxd2880_parse_channels(channels, o.band, o.channels,
					    sizeof(o.channels) / sizeof(o.channels[0]),
					    &o.nchannels);
		if (ret) {
			fprintf(stderr, "cxd2880: bad --channels\n");
			return 2;
		}
	}
	if (!o.nchannels && (!o.start_hz || !o.end_hz)) {
		if (!strcmp(o.band, "vhf3")) {
			if (!o.start_hz)
				o.start_hz = 177500000U;
			if (!o.end_hz)
				o.end_hz = 226500000U;
			if (!o.step_hz)
				o.step_hz = 7000000U;
		} else {
			if (!o.start_hz)
				o.start_hz = 474000000U;
			if (!o.end_hz)
				o.end_hz = 858000000U;
			if (!o.step_hz)
				o.step_hz = 8000000U;
		}
	}
	if (!o.step_hz)
		o.step_hz = !strcmp(o.band, "vhf3") ? 7000000U : 8000000U;
	if (!o.nbw)
		o.bws[o.nbw++] = !strcmp(o.band, "vhf3") ? 7000000U : 8000000U;

	if (o.resume) {
		ret = cxd2880_checkpoint_load(o.resume, resume_hz,
					      sizeof(resume_hz) / sizeof(resume_hz[0]),
					      &resume_count);
		if (ret) {
			fprintf(stderr, "cxd2880: resume %s: %s\n", o.resume,
				cxd2880_strerror(ret));
			return 2;
		}
	}

	if (!o.nchannels && o.start_hz > o.end_hz) {
		fprintf(stderr, "cxd2880: start is after end\n");
		return 2;
	}

	if (o.dry_run) {
		if (o.nchannels) {
			size_t i;

			for (i = 0; i < o.nchannels; i++)
				printf("%.3f MHz\n", o.channels[i] / 1e6);
		} else {
			uint32_t f;
			for (f = o.start_hz; f <= o.end_hz; f += o.step_hz) {
				printf("%.3f MHz\n", f / 1e6);
				if (o.end_hz - f < o.step_hz)
					break;
			}
		}
		return 0;
	}

	if (o.out) {
		out.fp = fopen(o.out, "w");
		if (!out.fp) {
			fprintf(stderr, "cxd2880: %s: %s\n", o.out,
				strerror(errno));
			return 1;
		}
	} else {
		out.fp = stdout;
	}
	out.json = o.json;
	out.csv = o.csv;
	out.checkpoint = o.checkpoint;
	out.dev = NULL;

	ret = resolve_bus(o.bus, o.cs, path, sizeof(path));
	if (ret) {
		fprintf(stderr, "cxd2880: no tuner: %s\n", cxd2880_strerror(ret));
		if (o.out)
			fclose(out.fp);
		return 1;
	}

	ret = cxd2880_open(&dev, path, o.speed);
	if (ret) {
		fprintf(stderr, "cxd2880: open %s: %s\n", path,
			cxd2880_strerror(ret));
		if (o.out)
			fclose(out.fp);
		return 1;
	}

	memset(&p, 0, sizeof(p));
	p.start_hz = o.start_hz;
	p.end_hz = o.end_hz;
	p.step_hz = o.step_hz;
	if (o.nchannels) {
		p.channels_hz = o.channels;
		p.n_channels = o.nchannels;
	}
	if (resume_count) {
		p.skip_hz = resume_hz;
		p.n_skip_hz = resume_count;
	}
	p.bandwidths_hz = o.bws;
	p.n_bandwidths = o.nbw;
	p.system = o.system;
	p.t2_first = o.t2_first;
	p.profile = o.profile;
	p.plp_mode = o.plp_mode;
	p.plps = o.plps;
	p.n_plps = o.nplps;
	p.dwell_ms = o.dwell_ms;
	p.retries = o.retries;
	p.offsets_hz = o.offsets;
	p.n_offsets = o.noffsets;
	p.min_snr_mdb = o.min_snr_mdb;
	p.min_signal_pct = o.min_signal_pct;
	p.require_ts_lock = o.require_ts_lock;
	p.report_rf = o.report_rf;
	p.min_rf_mdbm = o.min_rf_mdbm;
	p.identify = o.identify;
	p.identify_ms = o.identify_ms;
	p.max_seconds = o.max_seconds;

	out.dev = dev;
	scan_dev = dev;
	stop_requested = 0;
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	if (!o.quiet) {
		if (o.nchannels)
			fprintf(stderr, "cxd2880: scanning %zu channel(s), %zu skipped\n",
				o.nchannels, resume_count);
		else
			fprintf(stderr, "cxd2880: scanning %.3f-%.3f MHz, step %.3f MHz\n",
				o.start_hz / 1e6, o.end_hz / 1e6,
				o.step_hz / 1e6);
	}

	ret = cxd2880_scan(dev, &p, scan_print, &out);
	if (ret && ret != -ECANCELED)
		fprintf(stderr, "cxd2880: scan: %s\n", cxd2880_strerror(ret));
	if (!o.quiet)
		fprintf(stderr, "cxd2880: %lu result(s)%s\n", out.count,
			ret == -ECANCELED ? " (cancelled)" : "");

	scan_dev = NULL;
	cxd2880_close(dev);
	if (o.out)
		fclose(out.fp);
	return ret ? 1 : 0;
}


static void reset_usage(FILE *f)
{
	fprintf(f,
"usage: cxd2880 reset [options]\n"
"\n"
"  -b, --bus TOKEN        spi0, /dev/spidev0.1 or ch347 (USB)\n"
"  -c, --cs N             chip select on --bus\n"
"      --speed HZ         SPI clock, 50M by default\n"
"      --variant auto|6a|62  silicon variant to try (default: auto)\n"
"      --attempts N       attempts per variant (default: 3)\n"
"      --json             print a JSON result\n"
"  -q, --quiet            no status output\n"
"  -h, --help             this text\n"
"\n"
"Replays the SYS init sequence without trusting the chip ID. Run it with the\n"
"SPI device bound to spidev, then rebind the kernel driver if needed.\n");
}

static int reset_main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "bus", required_argument, NULL, 'b' },
		{ "cs", required_argument, NULL, 'c' },
		{ "speed", required_argument, NULL, 1 },
		{ "variant", required_argument, NULL, 2 },
		{ "attempts", required_argument, NULL, 3 },
		{ "json", no_argument, NULL, 4 },
		{ "quiet", no_argument, NULL, 'q' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	const char *bus = NULL;
	int cs = -1;
	uint32_t speed = DEFAULT_SPEED_HZ;
	enum cxd2880_recover_variant variant = CXD2880_RECOVER_AUTO;
	unsigned int attempts = 3;
	int json = 0, quiet = 0, opt, ret;
	char path[256];
	uint8_t id = 0;

	optind = 1;
	while ((opt = getopt_long(argc, argv, "b:c:qh", opts, NULL)) != -1) {
		switch (opt) {
		case 'b':
			bus = optarg;
			break;
		case 'c':
			cs = atoi(optarg);
			break;
		case 'q':
			quiet = 1;
			break;
		case 'h':
			reset_usage(stdout);
			return 0;
		case 1:
			speed = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 2:
			if (!strcmp(optarg, "auto"))
				variant = CXD2880_RECOVER_AUTO;
			else if (!strcmp(optarg, "6a"))
				variant = CXD2880_RECOVER_ES1_11;
			else if (!strcmp(optarg, "62"))
				variant = CXD2880_RECOVER_ES1_0X;
			else {
				fprintf(stderr, "cxd2880: bad variant '%s'\n",
					optarg);
				return 2;
			}
			break;
		case 3:
			attempts = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 4:
			json = 1;
			break;
		default:
			reset_usage(stderr);
			return 2;
		}
	}

	ret = resolve_bus(bus, cs, path, sizeof(path));
	if (ret) {
		fprintf(stderr, "cxd2880: no SPI transport: %s\n",
			cxd2880_strerror(ret));
		return 1;
	}

	ret = cxd2880_recover(path, speed, variant, attempts, &id);
	if (ret) {
		fprintf(stderr, "cxd2880: recover %s: %s\n", path,
			cxd2880_strerror(ret));
		return 1;
	}
	if (json)
		printf("{\"path\":\"%s\",\"chip_id\":%u}\n", path, id);
	else if (!quiet)
		printf("recovered %s chip=0x%02x\n", path, id);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "scan"))
		return scan_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "reset"))
		return reset_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "list"))
		return scan_tuners(argc > 2 ? argv[2] : NULL);
	if (argc > 1 && !strcmp(argv[1], "status"))
		return status_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "regs"))
		return regs_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "cpucmd"))
		return cpucmd_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "lna"))
		return lna_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "tsraw"))
		return tsraw_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "iqcap"))
		return iqcap_main(argc - 1, argv + 1);
	if (argc > 1 && !strcmp(argv[1], "tsconfig"))
		return tsconfig_main(argc - 1, argv + 1);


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
		{ "stats-json", no_argument, NULL, 10 },
		{ "no-rt", no_argument, NULL, 11 },
		{ "check", no_argument, NULL, 6 },
		{ "scan", no_argument, NULL, 7 },
		{ "probe", no_argument, NULL, 8 },
		{ "log-level", required_argument, NULL, 9 },
		{ "quiet", no_argument, NULL, 'q' },
		{ "version", no_argument, NULL, 'V' },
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
	int negative = 0, stats_json = 0, no_rt = 0;
	uint16_t pids[CXD2880_TS_SW_PIDS_MAX];
	size_t pid_count = 0;
	struct cxd2880_dev *dev = NULL;
	struct cxd2880_status st;
	int opt, ret;

	while ((opt = getopt_long(argc, argv, "b:c:f:w:s:p:t:n:qVh", options,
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
		case 'V':
			print_version(stdout);
			return 0;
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
			if (pid_count >= CXD2880_TS_SW_PIDS_MAX) {
				fprintf(stderr, "cxd2880: at most %d PIDs\n",
					CXD2880_TS_SW_PIDS_MAX);
				return 2;
			}
			{
				char *end;
				unsigned long pid;

				errno = 0;
				pid = strtoul(optarg, &end, 0);
				if (errno || end == optarg || *end ||
				    pid > 0x1fff) {
					fprintf(stderr,
						"cxd2880: bad PID '%s'\n",
						optarg);
					return 2;
				}
				pids[pid_count++] = (uint16_t)pid;
			}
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
		case 10:
			stats_json = 1;
			break;
		case 11:
			no_rt = 1;
			break;
		case 9: {
			enum cxd2880_log_level level;

			if (cxd2880_parse_log_level(optarg, &level)) {
				fprintf(stderr, "cxd2880: bad --log-level '%s'\n",
					optarg);
				return 2;
			}
			cxd2880_set_log_level(level);
			break;
		}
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

	install_signals();
	active_dev = dev;
	if (stop_requested) {
		active_dev = NULL;
		cxd2880_close(dev);
		return 0;
	}

	ret = cxd2880_tune(dev, freq, bw, std, (uint16_t)plp);
	if (ret) {
		if (ret == -ECANCELED && stop_requested) {
			active_dev = NULL;
			cxd2880_close(dev);
			return 0;
		}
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
		if (ret == -ECANCELED && stop_requested) {
			active_dev = NULL;
			cxd2880_close(dev);
			return 0;
		}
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
		active_dev = NULL;
		cxd2880_close(dev);
		return ret ? 0 : 1;
	}

	/* wait_for_lock() returns 1 on success; from here ret is the stream error. */
	ret = 0;

	/*
	 * The tuner buffer holds only ~1100 packets (~68 ms at 24.7 Mbit/s).
	 * A normal-priority reader loses TS on any longer system stall, so
	 * ask for SCHED_FIFO; without the privilege keep going and say why.
	 */
	if (!no_rt) {
		int rt = cxd2880_rt_self(10);

		if (rt && rt != -ENOTSUP && !quiet)
			fprintf(stderr,
				"cxd2880: real-time scheduling unavailable (%s); a stall over 60 ms can drop TS, use chrt -f 10 or run as root\n",
				cxd2880_strerror(rt));
	}
	/* Absorb a pause in the consumer before the read loop blocks on it. */
	cxd2880_cli_enlarge_pipe(STDOUT_FILENO, 1 << 20);

	{
		uint8_t *buf = malloc(188 * 1000);
		uint64_t deadline = 0, last_status = now_ms(), last_json = 0;
		long long total = 0;
		struct cxd2880_cli_stats_writer writer;
		int writer_on = 0;
		char line[CXD2880_CLI_STATS_LINE];

		if (!buf) {
			ret = -ENOMEM;
			goto fail;
		}
		if ((stats || stats_json) &&
		    cxd2880_cli_stats_writer_init(&writer, STDERR_FILENO) == 0)
			writer_on = 1;
		if (seconds > 0)
			deadline = now_ms() + (uint64_t)seconds * 1000;

		while (!stop_requested) {
			ssize_t n;
			ssize_t written;

			if (packets > 0 && total >= packets)
				break;
			if (deadline && now_ms() >= deadline)
				break;

			if (stats_json && now_ms() - last_json >= STATUS_INTERVAL_MS) {
				last_json = now_ms();
				if (format_live_json(dev, last_json, line,
						     sizeof(line)) == 0) {
					if (writer_on)
						cxd2880_cli_stats_writer_post(
							&writer, line);
					else
						fputs(line, stderr);
				}
			}

			n = cxd2880_read_ts(dev, buf, 188 * 1000, 100);
			if (n < 0) {
				if (n == -ECANCELED && stop_requested)
					break;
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
						snprintf(line, sizeof(line),
							 "pkts=%lld lock=%d snr=%.1fdB\n",
							 total, st.has_lock,
							 st.snr_mdb / 1000.0);
					else
						snprintf(line, sizeof(line),
							 "pkts=%lld lock=%d snr=n/a\n",
							 total, st.has_lock);
					if (writer_on)
						cxd2880_cli_stats_writer_post(
							&writer, line);
					else
						fputs(line, stderr);
				}
			}
		}

		if (writer_on)
			cxd2880_cli_stats_writer_stop(&writer);
		free(buf);
		if (!quiet && ret == 0) {
			fprintf(stderr, "cxd2880: %lld packets, %s\n", total,
				stop_requested ? "stopped" : "done");
			print_ts_stats(dev);
			print_pid_stats(dev);
		}
	}

	active_dev = NULL;
	cxd2880_close(dev);
	return ret ? 1 : 0;

fail:
	active_dev = NULL;
	cxd2880_close(dev);
	return 1;
}
