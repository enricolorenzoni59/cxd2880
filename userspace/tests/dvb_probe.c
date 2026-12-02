// SPDX-License-Identifier: GPL-2.0
/*
 * dvb_probe - drive libcxd2880-dvb exactly like Tvheadend does.
 *
 * It loads the backend with dlopen(), enumerates the logical adapters, opens
 * frontend/demux/dvr through net_open(), sends the DVB ioctls through
 * net_ioctl() and reads the TS with __net_read(). No kernel cxd2880 driver
 * and no Tvheadend are needed.
 */

#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <linux/dvb/dmx.h>
#include <linux/dvb/frontend.h>

#define NODE_LEN 50

struct media_device_enum {
	uint8_t  cmd;
	uint8_t  id;
	uint8_t  subid;
	uint32_t retval;
	uint32_t capabilities;
	uint32_t current_mode;
	uint8_t  device_status;
	uint8_t  fe_status;
	uint8_t  lnb_status;
	uint32_t delivery_system;
	uint8_t  serial[100];
	uint8_t  devicename[100];
	uint8_t  analog_node[NODE_LEN];
	uint8_t  radio_node[NODE_LEN];
	uint8_t  dsp_node[NODE_LEN];
	uint8_t  vbi_node[NODE_LEN];
	uint8_t  demux_node[NODE_LEN];
	uint8_t  dvr_node[NODE_LEN];
	uint8_t  ngdvr_node[NODE_LEN];
	uint8_t  frontend_node[NODE_LEN];
} __attribute__((packed));

static struct {
	void *h;
	int (*open)(char *node, int flags);
	int (*ioctl)(int fd, unsigned int cmd, void *data);
	int (*close)(int fd);
	ssize_t (*read)(int fd, void *buf, size_t n);
	int (*connect)(int flags);
	void *(*device_enum)(int fd, int *id, int subid);
} lib;

static int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint32_t parse_hz(const char *s, uint32_t def)
{
	char *e;
	double v;

	if (!s)
		return def;
	v = strtod(s, &e);
	if (e == s)
		return def;
	if (*e == 'M' || *e == 'm')
		v *= 1e6;
	else if (*e == 'K' || *e == 'k')
		v *= 1e3;
	else if (*e == 'G' || *e == 'g')
		v *= 1e9;
	return (uint32_t)(v + 0.5);
}

static void usage(const char *p)
{
	fprintf(stderr,
		"usage: %s [--lib FILE] [--bus spi1.0] [--freq 602M]\n"
		"          [--system t|t2] [--plp N] [--seconds N]\n", p);
}

static int bus_matches(const char *serial, const char *bus)
{
	unsigned int b, c;
	char want[64];

	if (!bus || !*bus)
		return 1;
	if (strchr(bus, '/'))
		return strcmp(serial, bus) == 0;
	if (sscanf(bus, "spi%u.%u", &b, &c) == 2) {
		snprintf(want, sizeof(want), "/dev/spidev%u.%u", b, c);
		return strcmp(serial, want) == 0;
	}
	if (sscanf(bus, "spi%u", &b) == 1) {
		snprintf(want, sizeof(want), "/dev/spidev%u.", b);
		return strncmp(serial, want, strlen(want)) == 0;
	}
	return 0;
}

static int load_lib(const char *path)
{
	lib.h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!lib.h) {
		fprintf(stderr, "dlopen %s: %s\n", path, dlerror());
		return -1;
	}
	lib.open = dlsym(lib.h, "net_open");
	lib.ioctl = dlsym(lib.h, "net_ioctl");
	lib.close = dlsym(lib.h, "net_close");
	lib.read = dlsym(lib.h, "__net_read");
	lib.connect = dlsym(lib.h, "net_connect");
	lib.device_enum = dlsym(lib.h, "net_device_enum");
	if (!lib.open || !lib.ioctl || !lib.close || !lib.read ||
	    !lib.connect || !lib.device_enum) {
		fprintf(stderr, "%s lacks the net_* interface\n", path);
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *libpath = "./libcxd2880-dvb.so";
	const char *bus = NULL;
	const char *sysname = "t";
	uint32_t freq = 602000000, bw = 8000000;
	unsigned int plp = 0;
	int seconds = 5;
	struct media_device_enum *e = NULL;
	char *fe = NULL, *dmx = NULL, *dvr = NULL;
	int fd, id, sub, i;
	int fefd = -1, dmxfd = -1, dvrfd = -1;
	int ret = 1;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--lib") && i + 1 < argc)
			libpath = argv[++i];
		else if (!strcmp(argv[i], "--bus") && i + 1 < argc)
			bus = argv[++i];
		else if (!strcmp(argv[i], "--freq") && i + 1 < argc)
			freq = parse_hz(argv[++i], freq);
		else if (!strcmp(argv[i], "--system") && i + 1 < argc)
			sysname = argv[++i];
		else if (!strcmp(argv[i], "--plp") && i + 1 < argc)
			plp = (unsigned int)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
			seconds = atoi(argv[++i]);
		else {
			usage(argv[0]);
			return 2;
		}
	}

	if (load_lib(libpath))
		return 1;

	fd = lib.connect(0);
	if (fd < 0) {
		fprintf(stderr, "net_connect: %s\n", strerror(errno));
		return 1;
	}

	for (id = 0; id < 16; id++) {
		struct media_device_enum *cur;

		sub = 0;
		cur = lib.device_enum(fd, &id, sub);
		if (!cur)
			break;
		printf("adapter %d: %s (%s) fe=%s dmx=%s dvr=%s\n",
		       id, cur->devicename, cur->serial, cur->frontend_node,
		       cur->demux_node, cur->dvr_node);
		if (!e && bus_matches((char *)cur->serial, bus))
			e = cur;
		else
			free(cur);
	}
	lib.close(fd);

	if (!e) {
		fprintf(stderr, "no CXD2880 adapter%s%s\n",
			bus ? " on " : "", bus ? bus : "");
		return 1;
	}

	fe = strdup((char *)e->frontend_node);
	dmx = strdup((char *)e->demux_node);
	dvr = strdup((char *)e->dvr_node);
	free(e);

	fefd = lib.open(fe, O_RDWR | O_NONBLOCK);
	if (fefd < 0) {
		fprintf(stderr, "open %s: %s\n", fe, strerror(errno));
		goto out;
	}

	{
		struct dvb_frontend_info info;
		struct dtv_property p = { .cmd = DTV_ENUM_DELSYS };
		struct dtv_properties ps = { .num = 1, .props = &p };

		if (lib.ioctl(fefd, FE_GET_INFO, &info) < 0) {
			fprintf(stderr, "FE_GET_INFO: %s\n", strerror(errno));
			goto out;
		}
		printf("frontend: %s type=%d caps=0x%08x\n",
		       info.name, info.type, info.caps);
		if (lib.ioctl(fefd, FE_GET_PROPERTY, &ps) == 0)
			printf("delsys: %u %u (len %u)\n",
			       p.u.buffer.data[0], p.u.buffer.data[1],
			       p.u.buffer.len);
	}

	{
		struct dtv_property props[6];
		struct dtv_properties seq = { .num = 6, .props = props };
		int delsys = !strcmp(sysname, "t2") ? SYS_DVBT2 : SYS_DVBT;

		memset(props, 0, sizeof(props));
		props[0].cmd = DTV_CLEAR;
		props[1].cmd = DTV_DELIVERY_SYSTEM;
		props[1].u.data = delsys;
		props[2].cmd = DTV_FREQUENCY;
		props[2].u.data = freq;
		props[3].cmd = DTV_BANDWIDTH_HZ;
		props[3].u.data = bw;
		props[4].cmd = DTV_STREAM_ID;
		props[4].u.data = plp;
		props[5].cmd = DTV_TUNE;

		if (lib.ioctl(fefd, FE_SET_PROPERTY, &seq) < 0) {
			fprintf(stderr, "FE_SET_PROPERTY: %s\n",
				strerror(errno));
			goto out;
		}
	}

	{
		fe_status_t st = 0;
		int64_t deadline = now_ms() + 8000;

		while (now_ms() < deadline) {
			if (lib.ioctl(fefd, FE_READ_STATUS, &st) == 0 &&
			    (st & FE_HAS_LOCK))
				break;
			usleep(200000);
		}
		printf("status: 0x%02x lock=%d\n", st,
		       !!(st & FE_HAS_LOCK));
		if (!(st & FE_HAS_LOCK))
			goto out;
	}

	dmxfd = lib.open(dmx, O_RDWR);
	if (dmxfd < 0) {
		fprintf(stderr, "open %s: %s\n", dmx, strerror(errno));
		goto out;
	}
	{
		struct dmx_pes_filter_params p;

		memset(&p, 0, sizeof(p));
		p.pid = 0x2000;
		p.input = DMX_IN_FRONTEND;
		p.output = DMX_OUT_TS_TAP;
		p.pes_type = DMX_PES_OTHER;
		p.flags = DMX_IMMEDIATE_START;
		if (lib.ioctl(dmxfd, DMX_SET_PES_FILTER, &p) < 0) {
			fprintf(stderr, "DMX_SET_PES_FILTER: %s\n",
				strerror(errno));
			goto out;
		}
	}

	dvrfd = lib.open(dvr, O_RDONLY | O_NONBLOCK);
	if (dvrfd < 0) {
		fprintf(stderr, "open %s: %s\n", dvr, strerror(errno));
		goto out;
	}

	{
		uint8_t *buf = malloc(188 * 1000);
		int64_t deadline = now_ms() + (int64_t)seconds * 1000;
		uint64_t total = 0, pkts = 0, badsync = 0, cc_error = 0;
		uint64_t last_cc[8192];
		int have_cc[8192];

		if (!buf)
			goto out;
		memset(last_cc, 0, sizeof(last_cc));
		memset(have_cc, 0, sizeof(have_cc));

		while (now_ms() < deadline) {
			struct pollfd pfd = { .fd = dvrfd, .events = POLLIN };
			ssize_t n;

			if (poll(&pfd, 1, 200) <= 0)
				continue;
			n = lib.read(dvrfd, buf, 188 * 1000);
			if (n < 0) {
				if (errno == EAGAIN)
					continue;
				fprintf(stderr, "__net_read: %s\n",
					strerror(errno));
				break;
			}
			total += (uint64_t)n;
			for (ssize_t off = 0; off + 188 <= n; off += 188) {
				uint16_t pid;
				uint8_t cc;

				if (buf[off] != 0x47) {
					badsync++;
					continue;
				}
				pid = (uint16_t)(((buf[off + 1] & 0x1f) << 8) |
						 buf[off + 2]);
				cc = buf[off + 3] & 0x0f;
				if (pid < 8192 && have_cc[pid] &&
				    cc != (uint8_t)((last_cc[pid] + 1) & 0x0f) &&
				    cc != last_cc[pid])
					cc_error++;
				if (pid < 8192) {
					last_cc[pid] = cc;
					have_cc[pid] = 1;
				}
				pkts++;
			}
		}
		printf("ts: %llu bytes, %llu packets, %llu bad sync, "
		       "%llu CC errors (%.2f Mbit/s)\n",
		       (unsigned long long)total, (unsigned long long)pkts,
		       (unsigned long long)badsync,
		       (unsigned long long)cc_error,
		       total * 8.0 / (seconds * 1e6));
		free(buf);
	}
	ret = 0;

out:
	if (dvrfd >= 0)
		lib.close(dvrfd);
	if (dmxfd >= 0)
		lib.close(dmxfd);
	if (fefd >= 0)
		lib.close(fefd);
	free(fe);
	free(dmx);
	free(dvr);
	return ret;
}
