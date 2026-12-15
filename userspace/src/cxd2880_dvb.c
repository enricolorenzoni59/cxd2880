// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_dvb.c - DVB frontend/demux/dvr surface for libcxd2880.
 *
 * Tvheadend's LinuxDVB input already knows how to drive a userspace tuner:
 * it loads a library, enumerates logical /dev/dvb/adapterN nodes, and sends
 * the normal DVB ioctls to it (the same interface libmcsimple gives it for
 * Sundtek). This file implements that interface on top of the SPI driver.
 *
 * The exported symbols keep libmcsimple's names so the same Tvheadend code
 * can use either backend:
 *
 *   net_open, net_ioctl, net_close, net_dup, __net_read,
 *   net_connect, net_device_enum, media_build_version
 *
 * plus cxd2880_dvb_monitor(), the kernel fork's debugfs status for one
 * adapter, which libmcsimple does not have: a caller finds it with dlsym().
 *
 * Adapters are virtual: /dev/dvb/adapter8+ is backed by /dev/spidevB.C, or by
 * a CH347 USB-SPI bridge when the library has CH347 support, not by a node in
 * the filesystem. Tvheadend's dispatch sends every access to
 * those paths here.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/dvb/dmx.h>
#include <linux/dvb/frontend.h>

#include "cxd2880.h"
#include "cxd2880_dvb_loss.h"
#include "cxd2880_dvb_pids.h"
#include "cxd2880_dvb_speed.h"
#include "cxd2880_rt.h"
#ifdef CXD2880_HAVE_CH347
#include "cxd2880_ch347.h"
#endif

#define CXD_DVB_MAX_ADAPTERS	8
#define CXD_DVB_BASE_ADAPTER	8
#define CXD_DVB_MAX_FDS		4096
#define CXD_DVB_NODE_LEN	50
#define CXD_DVB_MAX_PIDS	64
#define CXD_DVB_TS_PKT		188
#define CXD_DVB_BUF		(188 * 1000)
#define CXD_DVB_SCAN_MS		30000
#define CXD_DVB_RT_ENV		"CXD2880_DVB_RT_PRIO"
#define CXD_DVB_RT_PRIO_DEFAULT	10

#ifndef DTV_DVBT2_PLP_ID
#define DTV_DVBT2_PLP_ID DTV_DVBT2_PLP_ID_LEGACY
#endif

enum cxd_dvb_fd_type {
	CXD_FD_NONE,
	CXD_FD_FE,
	CXD_FD_DMX,
	CXD_FD_DVR,
};

struct cxd_dvb_fd {
	enum cxd_dvb_fd_type type;
	int adapter;
	int pid;
	int active;
	int nonblock;
};

struct cxd_dvb_adapter {
	int index;			/* /dev/dvb/adapter<index> */
	char spi_path[128];
	struct cxd2880_dev *dev;
	pthread_mutex_t io_lock;	/* serialises every SPI call */
	pthread_mutex_t lock;		/* tune request and filter state */
	/*
	 * Serialises the tunes: a tune lets go of io_lock while the AGC
	 * settles, and a second tune must not start in that window.
	 */
	pthread_mutex_t tune_lock;

	/* Last tune request from FE_SET_PROPERTY */
	uint32_t freq_hz;
	uint32_t bw_hz;
	uint16_t plp_id;
	int delsys;
	int have_freq;

	/* Demux filter union, recomputed from the open dmx fds */
	uint16_t pids[CXD_DVB_MAX_PIDS];
	int npids;
	int all_pids;
	struct cxd_dvb_hw_pids hw_pids;	/* chip filter, under io_lock */

	/* DVR pipe and the thread that fills it */
	int dvr_rd;
	int dvr_wr;
	int dvr_refs;
	pthread_t ts_tid;
	int ts_run;
	int ts_started;

	/* TS loss accounting, see cxd2880_dvb_loss.h */
	struct cxd_dvb_loss loss;
};

/* Must match Tvheadend's lmcs_enum_t (media_device_enum up to frontend_node). */
struct cxd_dvb_enum {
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
	uint8_t  analog_node[CXD_DVB_NODE_LEN];
	uint8_t  radio_node[CXD_DVB_NODE_LEN];
	uint8_t  dsp_node[CXD_DVB_NODE_LEN];
	uint8_t  vbi_node[CXD_DVB_NODE_LEN];
	uint8_t  demux_node[CXD_DVB_NODE_LEN];
	uint8_t  dvr_node[CXD_DVB_NODE_LEN];
	uint8_t  ngdvr_node[CXD_DVB_NODE_LEN];
	uint8_t  frontend_node[CXD_DVB_NODE_LEN];
} __attribute__((packed));

static struct cxd_dvb_adapter cxd_adapters[CXD_DVB_MAX_ADAPTERS];
static int cxd_nadapters;
static pthread_mutex_t cxd_scan_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t cxd_last_scan_ms;

static struct cxd_dvb_fd cxd_fds[CXD_DVB_MAX_FDS];
static pthread_mutex_t cxd_fds_lock = PTHREAD_MUTEX_INITIALIZER;

static int64_t
cxd_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct cxd_dvb_adapter *
cxd_adapter_by_index(int index)
{
	int i;

	for (i = 0; i < cxd_nadapters; i++)
		if (cxd_adapters[i].index == index)
			return &cxd_adapters[i];
	return NULL;
}

static int
cxd_adapter_index(const char *path)
{
	int a;

	if (sscanf(path, "/dev/dvb/adapter%d", &a) != 1)
		return -1;
	return a;
}

/*
 * Probe the spidev nodes that are not in use, then the CH347 USB-SPI bridge.
 * A node bound to the kernel cxd2880 driver has no /dev/spidev entry, so it
 * is invisible here by design. Never probe while one of our tuners is streaming: the probe sends
 * register traffic over the same bus.
 */
static int
cxd_scan_adapters(int force)
{
	char **paths = NULL;
	int npaths = 0, i, j, busy = 0;
	int64_t now = cxd_now_ms();
	glob_t g;
	int ret = 0;

	pthread_mutex_lock(&cxd_scan_lock);
	if (!force && now - cxd_last_scan_ms < CXD_DVB_SCAN_MS) {
		ret = cxd_nadapters;
		goto out;
	}

	for (i = 0; i < cxd_nadapters; i++) {
		pthread_mutex_lock(&cxd_adapters[i].lock);
		if (cxd_adapters[i].dev)
			busy = 1;
		pthread_mutex_unlock(&cxd_adapters[i].lock);
	}
	if (busy) {
		ret = cxd_nadapters;
		goto out;
	}

	memset(&g, 0, sizeof(g));
	glob("/dev/spidev*", 0, NULL, &g);
	/* One spare slot for the CH347 USB-SPI bridge, probed after spidev. */
	paths = calloc(g.gl_pathc + 1, sizeof(*paths));
	if (paths) {
		for (i = 0; i < (int)g.gl_pathc; i++)
			paths[npaths++] = g.gl_pathv[i];
#ifdef CXD2880_HAVE_CH347
		paths[npaths++] = CXD2880_CH347_PATH;
#endif
	}

	for (i = 0; paths && i < npaths; i++) {
		uint8_t id = 0;
		int known = 0;

		for (j = 0; j < cxd_nadapters; j++)
			if (!strcmp(cxd_adapters[j].spi_path, paths[i]))
				known = 1;
		if (known)
			continue;
		if (cxd2880_probe(paths[i], &id))
			continue;
		if (cxd_nadapters >= CXD_DVB_MAX_ADAPTERS)
			break;

		struct cxd_dvb_adapter *a = &cxd_adapters[cxd_nadapters++];

		memset(a, 0, sizeof(*a));
		a->index = CXD_DVB_BASE_ADAPTER + cxd_nadapters - 1;
		snprintf(a->spi_path, sizeof(a->spi_path), "%s", paths[i]);
		a->dvr_rd = -1;
		a->dvr_wr = -1;
		a->all_pids = 1;
		a->plp_id = 0;
		a->bw_hz = 8000000;
		pthread_mutex_init(&a->io_lock, NULL);
		pthread_mutex_init(&a->lock, NULL);
		pthread_mutex_init(&a->tune_lock, NULL);
	}

	if (paths)
		free(paths);
	if (g.gl_pathv)
		globfree(&g);
	cxd_last_scan_ms = now;
	ret = cxd_nadapters;
out:
	pthread_mutex_unlock(&cxd_scan_lock);
	return ret;
}

static struct cxd_dvb_fd *
cxd_fd_lookup_locked(int fd)
{
	if (fd < 0 || fd >= CXD_DVB_MAX_FDS)
		return NULL;
	if (cxd_fds[fd].type == CXD_FD_NONE)
		return NULL;
	return &cxd_fds[fd];
}

static void
cxd_fd_register(int fd, enum cxd_dvb_fd_type type, int adapter, int nonblock)
{
	if (fd < 0 || fd >= CXD_DVB_MAX_FDS)
		return;
	pthread_mutex_lock(&cxd_fds_lock);
	memset(&cxd_fds[fd], 0, sizeof(cxd_fds[fd]));
	cxd_fds[fd].type = type;
	cxd_fds[fd].adapter = adapter;
	cxd_fds[fd].nonblock = nonblock;
	pthread_mutex_unlock(&cxd_fds_lock);
}

static int
cxd_fd_owned(int fd)
{
	int owned;

	pthread_mutex_lock(&cxd_fds_lock);
	owned = cxd_fd_lookup_locked(fd) != NULL;
	pthread_mutex_unlock(&cxd_fds_lock);
	return owned;
}

/* Rebuild the PID union from the active dmx descriptors of one adapter. */
static void
cxd_adapter_update_filters(struct cxd_dvb_adapter *a)
{
	uint16_t pids[CXD_DVB_MAX_PIDS];
	int npids = 0, all = 0, fd;

	pthread_mutex_lock(&cxd_fds_lock);
	for (fd = 0; fd < CXD_DVB_MAX_FDS; fd++) {
		struct cxd_dvb_fd *f = &cxd_fds[fd];

		if (f->type != CXD_FD_DMX || f->adapter != a->index)
			continue;
		if (!f->active)
			continue;
		if (f->pid == 0x2000) {
			all = 1;
			break;
		}
		if (npids < CXD_DVB_MAX_PIDS)
			pids[npids++] = (uint16_t)f->pid;
	}
	pthread_mutex_unlock(&cxd_fds_lock);

	pthread_mutex_lock(&a->lock);
	if (all) {
		a->all_pids = 1;
		a->npids = 0;
	} else if (npids == 0) {
		a->all_pids = 1;	/* not subscribed yet: do not stall */
		a->npids = 0;
	} else {
		a->all_pids = 0;
		memcpy(a->pids, pids, npids * sizeof(pids[0]));
		a->npids = npids;
	}
	pthread_mutex_unlock(&a->lock);
}

static void *
cxd_ts_thread(void *arg)
{
	struct cxd_dvb_adapter *a = arg;
	sigset_t sigpipe;
	uint8_t *in, *out;
	int run;

	/* A dvr reader that closes first must give EPIPE, not SIGPIPE. */
	sigemptyset(&sigpipe);
	sigaddset(&sigpipe, SIGPIPE);
	pthread_sigmask(SIG_BLOCK, &sigpipe, NULL);

	/*
	 * The tuner buffer is ~1100 packets (~68 ms at 24.7 Mbit/s): a
	 * normal-priority reader loses TS on a longer system stall. Ask for
	 * SCHED_FIFO, best effort; the container needs SYS_NICE/rtprio for it
	 * to take effect. CXD2880_DVB_RT_PRIO=0/off disables the request.
	 */
	{
		int prio = cxd2880_rt_priority_parse(getenv(CXD_DVB_RT_ENV));

		if (prio < 0)
			prio = CXD_DVB_RT_PRIO_DEFAULT;
		if (prio > 0)
			cxd2880_rt_self(prio);
	}

	in = malloc(CXD_DVB_BUF);
	out = malloc(CXD_DVB_BUF);
	if (!in || !out)
		goto out;

	for (;;) {
		int all, npids, i;
		uint16_t pids[CXD_DVB_MAX_PIDS];
		ssize_t len;
		size_t outlen = 0;
		uint64_t t0;

		pthread_mutex_lock(&a->lock);
		run = a->ts_run;
		all = a->all_pids;
		npids = a->npids;
		memcpy(pids, a->pids, npids * sizeof(pids[0]));
		pthread_mutex_unlock(&a->lock);
		if (!run)
			break;

		t0 = cxd_dvb_now_us();
		pthread_mutex_lock(&a->io_lock);
		cxd_dvb_loss_max(&a->loss.ts_lock_wait_max_us,
				 cxd_dvb_now_us() - t0);
		if (!a->dev) {
			int ret = cxd_dvb_open(&a->dev, a->spi_path,
					       getenv(CXD2880_DVB_SPEED_ENV));
			if (ret)
				a->dev = NULL;
			cxd_dvb_hw_pids_invalidate(&a->hw_pids);
		}
		if (a->dev) {
			/* On failure the chip keeps its last filter and the
			 * host filter below still applies; retried next read. */
			cxd_dvb_hw_pids_apply(a->dev, &a->hw_pids, all, pids,
					      (size_t)npids);
			len = cxd2880_read_ts(a->dev, in, CXD_DVB_BUF, 100);
		} else {
			len = -1;
		}
		pthread_mutex_unlock(&a->io_lock);

		if (len <= 0) {
			if (len < 0)
				usleep(10000);
			continue;
		}

		if (all) {
			if (cxd_dvb_pipe_write(a->dvr_wr, in, (size_t)len,
					       &a->loss) < 0)
				break;
			continue;
		}

		for (i = 0; i + CXD_DVB_TS_PKT <= len; i += CXD_DVB_TS_PKT) {
			uint16_t pid = (uint16_t)(((in[i + 1] & 0x1f) << 8) |
						  in[i + 2]);
			int k, keep = 0;

			for (k = 0; k < npids; k++)
				if (pids[k] == pid) {
					keep = 1;
					break;
				}
			if (!keep)
				continue;
			memcpy(out + outlen, in + i, CXD_DVB_TS_PKT);
			outlen += CXD_DVB_TS_PKT;
		}
		if (outlen && cxd_dvb_pipe_write(a->dvr_wr, out, outlen,
						     &a->loss) < 0)
			break;
	}

out:
	free(in);
	free(out);
	return NULL;
}

static int
cxd_dvr_start(struct cxd_dvb_adapter *a, int flags)
{
	int p[2];

	if (a->dvr_rd >= 0)
		return -EBUSY;
	if (pipe2(p, O_CLOEXEC | O_NONBLOCK) < 0)
		return -errno;

	fcntl(p[0], F_SETPIPE_SZ, 1 << 20);	/* best effort */

	pthread_mutex_lock(&a->lock);
	a->dvr_rd = p[0];
	a->dvr_wr = p[1];
	a->dvr_refs = 1;
	a->ts_run = 1;
	a->ts_started = 1;
	pthread_mutex_unlock(&a->lock);

	if (pthread_create(&a->ts_tid, NULL, cxd_ts_thread, a)) {
		pthread_mutex_lock(&a->lock);
		a->ts_run = 0;
		a->ts_started = 0;
		a->dvr_rd = -1;
		a->dvr_wr = -1;
		a->dvr_refs = 0;
		pthread_mutex_unlock(&a->lock);
		close(p[0]);
		close(p[1]);
		return -EAGAIN;
	}

	return p[0];
}

static void
cxd_dvr_stop(struct cxd_dvb_adapter *a)
{
	int wr;

	pthread_mutex_lock(&a->lock);
	if (!a->ts_started) {
		pthread_mutex_unlock(&a->lock);
		return;
	}
	a->ts_run = 0;
	wr = a->dvr_wr;
	a->ts_started = 0;
	pthread_mutex_unlock(&a->lock);

	pthread_join(a->ts_tid, NULL);

	pthread_mutex_lock(&a->lock);
	a->dvr_rd = -1;
	a->dvr_wr = -1;
	a->dvr_refs = 0;
	pthread_mutex_unlock(&a->lock);
	/* The descriptor itself is closed by the matching net_close(). */
	if (wr >= 0)
		close(wr);
}

/* Called with a->io_lock held. */
static int
cxd_adapter_ensure_open(struct cxd_dvb_adapter *a)
{
	if (a->dev)
		return 0;
	return cxd_dvb_open(&a->dev, a->spi_path,
			    getenv(CXD2880_DVB_SPEED_ENV));
}

/*
 * The settle waits of a tune, called by the library with io_lock held.
 * The TS thread and the monitors get the bus meanwhile: the handle reports
 * the tune in progress without touching the chip until phase two.
 */
static void
cxd_adapter_tune_wait(void *arg, unsigned int ms)
{
	struct cxd_dvb_adapter *a = arg;

	pthread_mutex_unlock(&a->io_lock);
	usleep(ms * 1000);
	pthread_mutex_lock(&a->io_lock);
}

static int
cxd_adapter_tune(struct cxd_dvb_adapter *a, uint32_t freq_hz, uint32_t bw_hz,
		 int delsys, uint16_t plp_id)
{
	enum cxd2880_std std;
	int ret;

	if (!freq_hz)
		return 0;
	if (delsys == SYS_DVBT)
		std = CXD2880_DVBT;
	else if (delsys == SYS_DVBT2)
		std = CXD2880_DVBT2;
	else
		std = CXD2880_AUTO;
	if (!bw_hz)
		bw_hz = 8000000;

	pthread_mutex_lock(&a->tune_lock);
	pthread_mutex_lock(&a->io_lock);
	ret = cxd_adapter_ensure_open(a);
	if (!ret) {
		cxd2880_set_wait_hook(a->dev, cxd_adapter_tune_wait, a);
		ret = cxd2880_tune(a->dev, freq_hz, bw_hz, std, plp_id);
		if (!ret && !cxd2880_clear_pid_filter(a->dev))
			cxd_dvb_hw_pids_set_pass_all(&a->hw_pids);
		else
			cxd_dvb_hw_pids_invalidate(&a->hw_pids);
	}
	pthread_mutex_unlock(&a->io_lock);
	pthread_mutex_unlock(&a->tune_lock);

	if (!ret) {
		pthread_mutex_lock(&a->lock);
		a->freq_hz = freq_hz;
		a->bw_hz = bw_hz;
		a->plp_id = plp_id;
		a->delsys = delsys;
		a->have_freq = 1;
		pthread_mutex_unlock(&a->lock);
	}
	return ret;
}

static int
cxd_adapter_status(struct cxd_dvb_adapter *a, struct cxd2880_status *st)
{
	int ret;

	memset(st, 0, sizeof(*st));
	st->snr_mdb = -1;
	pthread_mutex_lock(&a->io_lock);
	if (!a->dev) {
		pthread_mutex_unlock(&a->io_lock);
		return 0;
	}
	ret = cxd2880_read_status(a->dev, st);
	pthread_mutex_unlock(&a->io_lock);
	return ret;
}

static int
cxd_adapter_signal(struct cxd_dvb_adapter *a, int *percent)
{
	int ret;

	*percent = 0;
	pthread_mutex_lock(&a->io_lock);
	if (!a->dev) {
		pthread_mutex_unlock(&a->io_lock);
		return 0;
	}
	ret = cxd2880_read_signal(a->dev, percent);
	pthread_mutex_unlock(&a->io_lock);
	return ret;
}

static int
cxd_fe_get_info(struct dvb_frontend_info *info)
{
	memset(info, 0, sizeof(*info));
	snprintf(info->name, sizeof(info->name), "CXD2880 userspace");
	info->type = FE_OFDM;
	info->frequency_min = 47000000;
	info->frequency_max = 862000000;
	info->frequency_stepsize = 166667;
	info->caps = FE_CAN_INVERSION_AUTO |
		     FE_CAN_FEC_1_2 | FE_CAN_FEC_2_3 | FE_CAN_FEC_3_4 |
		     FE_CAN_FEC_5_6 | FE_CAN_FEC_7_8 | FE_CAN_FEC_AUTO |
		     FE_CAN_QPSK | FE_CAN_QAM_16 | FE_CAN_QAM_64 |
		     FE_CAN_QAM_AUTO |
		     FE_CAN_TRANSMISSION_MODE_AUTO |
		     FE_CAN_GUARD_INTERVAL_AUTO |
		     FE_CAN_HIERARCHY_AUTO |
		     FE_CAN_2G_MODULATION |
		     FE_CAN_MUTE_TS | FE_CAN_RECOVER;
	return 0;
}

static void
cxd_fe_status(const struct cxd2880_status *st, fe_status_t *status)
{
	*status = 0;
	if (st->sync == 6)
		*status |= FE_HAS_SIGNAL | FE_HAS_CARRIER;
	if (st->has_lock)
		*status |= FE_HAS_VITERBI | FE_HAS_SYNC | FE_HAS_LOCK;
}

static int
cxd_fe_set_property(struct cxd_dvb_adapter *a, struct dtv_properties *props)
{
	uint32_t i;
	int ret = 0;

	if (!props || !props->props || props->num > DTV_IOCTL_MAX_MSGS)
		return -EINVAL;

	for (i = 0; i < props->num; i++) {
		struct dtv_property *p = &props->props[i];
		uint32_t cmd = p->cmd;

		p->result = 0;
		switch (cmd) {
		case DTV_CLEAR:
			pthread_mutex_lock(&a->lock);
			a->freq_hz = 0;
			a->bw_hz = 8000000;
			a->plp_id = 0;
			a->have_freq = 0;
			a->delsys = SYS_UNDEFINED;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_DELIVERY_SYSTEM:
			if (p->u.data != SYS_DVBT && p->u.data != SYS_DVBT2) {
				p->result = -1;
				return -EINVAL;
			}
			pthread_mutex_lock(&a->lock);
			a->delsys = (int)p->u.data;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_FREQUENCY:
			pthread_mutex_lock(&a->lock);
			a->freq_hz = p->u.data;
			a->have_freq = 1;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_BANDWIDTH_HZ:
			pthread_mutex_lock(&a->lock);
			a->bw_hz = p->u.data;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_STREAM_ID:
		case DTV_DVBT2_PLP_ID:
			pthread_mutex_lock(&a->lock);
			a->plp_id = (uint16_t)p->u.data;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_TUNE: {
			uint32_t f, bw;
			uint16_t plp;
			int delsys, have;

			pthread_mutex_lock(&a->lock);
			f = a->freq_hz;
			bw = a->bw_hz;
			plp = a->plp_id;
			delsys = a->delsys;
			have = a->have_freq;
			pthread_mutex_unlock(&a->lock);
			if (!have || !f)
				break;
			ret = cxd_adapter_tune(a, f, bw, delsys, plp);
			if (ret) {
				p->result = -1;
				errno = EIO;
				return -1;
			}
			break;
		}
		default:
			/* Inversion, FEC, modulation, LNA, ...: the hardware
			 * finds them itself. */
			break;
		}
	}
	return ret;
}

static int
cxd_fe_get_property(struct cxd_dvb_adapter *a, struct dtv_properties *props)
{
	struct cxd2880_status st;
	int have_status = 0;
	uint32_t i;

	if (!props || !props->props || props->num > DTV_IOCTL_MAX_MSGS)
		return -EINVAL;

	for (i = 0; i < props->num; i++) {
		struct dtv_property *p = &props->props[i];

		switch (p->cmd) {
		case DTV_ENUM_DELSYS:
			p->u.buffer.data[0] = SYS_DVBT;
			p->u.buffer.data[1] = SYS_DVBT2;
			p->u.buffer.len = 2;
			break;
		case DTV_DELIVERY_SYSTEM:
			pthread_mutex_lock(&a->lock);
			p->u.data = a->delsys ? (uint32_t)a->delsys : SYS_DVBT;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_FREQUENCY:
			pthread_mutex_lock(&a->lock);
			p->u.data = a->freq_hz;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_BANDWIDTH_HZ:
			pthread_mutex_lock(&a->lock);
			p->u.data = a->bw_hz;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_STREAM_ID:
		case DTV_DVBT2_PLP_ID:
			pthread_mutex_lock(&a->lock);
			p->u.data = a->plp_id;
			pthread_mutex_unlock(&a->lock);
			break;
		case DTV_STAT_SIGNAL_STRENGTH: {
			int pct = 0;

			cxd_adapter_signal(a, &pct);
			p->u.st.len = 1;
			p->u.st.stat[0].scale = FE_SCALE_RELATIVE;
			p->u.st.stat[0].uvalue =
				(uint64_t)pct * 0xffff / 100;
			break;
		}
		case DTV_STAT_CNR:
			if (!have_status) {
				cxd_adapter_status(a, &st);
				have_status = 1;
			}
			p->u.st.len = 1;
			if (st.snr_mdb >= 0) {
				p->u.st.stat[0].scale = FE_SCALE_DECIBEL;
				p->u.st.stat[0].svalue = st.snr_mdb;
			} else {
				p->u.st.stat[0].scale =
					FE_SCALE_NOT_AVAILABLE;
				p->u.st.stat[0].svalue = 0;
			}
			break;
		default:
			p->u.st.len = 0;
			break;
		}
	}
	return 0;
}

static int
cxd_fe_set_frontend(struct cxd_dvb_adapter *a,
		    struct dvb_frontend_parameters *p)
{
	uint32_t bw;
	int delsys;

	if (!p || !p->frequency)
		return -EINVAL;
	switch (p->u.ofdm.bandwidth) {
	case BANDWIDTH_8_MHZ:
		bw = 8000000;
		break;
	case BANDWIDTH_7_MHZ:
		bw = 7000000;
		break;
	case BANDWIDTH_6_MHZ:
		bw = 6000000;
		break;
	case BANDWIDTH_5_MHZ:
		bw = 5000000;
		break;
#if defined(BANDWIDTH_1_712_MHZ)
	case BANDWIDTH_1_712_MHZ:
		bw = 1712000;
		break;
#endif
	default:
		bw = 8000000;
		break;
	}
	pthread_mutex_lock(&a->lock);
	delsys = a->delsys;
	pthread_mutex_unlock(&a->lock);
	return cxd_adapter_tune(a, p->frequency, bw, delsys, 0);
}

static int
cxd_fe_read_status(struct cxd_dvb_adapter *a, fe_status_t *status)
{
	struct cxd2880_status st;
	int ret;

	ret = cxd_adapter_status(a, &st);
	if (ret)
		return ret;
	cxd_fe_status(&st, status);
	return 0;
}

static int
cxd_fe_ioctl(struct cxd_dvb_adapter *a, unsigned long request, void *arg)
{
	struct cxd2880_status st;
	fe_status_t status;
	int pct;
	int ret;

	switch (request) {
	case FE_GET_INFO:
		if (!arg)
			return -EINVAL;
		return cxd_fe_get_info(arg);
	case FE_SET_PROPERTY:
		return cxd_fe_set_property(a, arg);
	case FE_GET_PROPERTY:
		return cxd_fe_get_property(a, arg);
	case FE_SET_FRONTEND:
		return cxd_fe_set_frontend(a, arg);
	case FE_READ_STATUS:
		if (!arg)
			return -EINVAL;
		ret = cxd_fe_read_status(a, &status);
		if (!ret)
			*(fe_status_t *)arg = status;
		return ret;
	case FE_GET_EVENT:
		errno = EWOULDBLOCK;
		return -1;
	case FE_READ_BER:
		if (!arg)
			return -EINVAL;
		*(uint32_t *)arg = 0;
		return 0;
	case FE_READ_SIGNAL_STRENGTH:
		if (!arg)
			return -EINVAL;
		cxd_adapter_signal(a, &pct);
		*(uint16_t *)arg = (uint16_t)((pct * 0xffff) / 100);
		return 0;
	case FE_READ_SNR:
		if (!arg)
			return -EINVAL;
		if (cxd_adapter_status(a, &st))
			return -EIO;
		*(uint16_t *)arg = (uint16_t)(st.snr_mdb < 0 ? 0 :
					      st.snr_mdb);
		return 0;
	case FE_READ_UNCORRECTED_BLOCKS:
		if (!arg)
			return -EINVAL;
		*(uint32_t *)arg = 0;
		return 0;
	case FE_SET_TONE:
	case FE_SET_VOLTAGE:
	case FE_DISEQC_RESET_OVERLOAD:
	case FE_DISEQC_SEND_MASTER_CMD:
	case FE_DISEQC_SEND_BURST:
		return 0;
	default:
		return -ENOTTY;
	}
}

static int
cxd_dmx_ioctl(int fd, struct cxd_dvb_adapter *a, unsigned long request,
	      void *arg)
{
	struct dmx_pes_filter_params *p;
	int active;

	switch (request) {
	case DMX_SET_PES_FILTER:
		if (!arg)
			return -EINVAL;
		p = arg;
		pthread_mutex_lock(&cxd_fds_lock);
		if (cxd_fd_lookup_locked(fd)) {
			cxd_fds[fd].pid = p->pid;
			cxd_fds[fd].active =
				!!(p->flags & DMX_IMMEDIATE_START);
			active = cxd_fds[fd].active;
		} else {
			active = 0;
		}
		pthread_mutex_unlock(&cxd_fds_lock);
		if (active)
			cxd_adapter_update_filters(a);
		return 0;
	case DMX_SET_FILTER:
		/* TVheadend asks for the full TS with a PES filter. */
		return -EINVAL;
	case DMX_SET_BUFFER_SIZE:
	case DMX_START:
		pthread_mutex_lock(&cxd_fds_lock);
		if (cxd_fd_lookup_locked(fd))
			cxd_fds[fd].active = 1;
		pthread_mutex_unlock(&cxd_fds_lock);
		cxd_adapter_update_filters(a);
		return 0;
	case DMX_STOP:
		pthread_mutex_lock(&cxd_fds_lock);
		if (cxd_fd_lookup_locked(fd))
			cxd_fds[fd].active = 0;
		pthread_mutex_unlock(&cxd_fds_lock);
		cxd_adapter_update_filters(a);
		return 0;
	default:
		return -ENOTTY;
	}
}

static int
cxd_fd_open(const char *path, int flags)
{
	int index = cxd_adapter_index(path);
	struct cxd_dvb_adapter *a;
	int fd;

	if (index < 0)
		return -EINVAL;
	if (cxd_scan_adapters(0) <= 0)
		return -ENODEV;
	a = cxd_adapter_by_index(index);
	if (!a)
		return -ENODEV;

	if (strstr(path, "/frontend")) {
		fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		if (fd < 0)
			return -errno;
		cxd_fd_register(fd, CXD_FD_FE, index, 1);
		return fd;
	}
	if (strstr(path, "/demux")) {
		fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		if (fd < 0)
			return -errno;
		cxd_fd_register(fd, CXD_FD_DMX, index, 1);
		return fd;
	}
	if (strstr(path, "/dvr")) {
		fd = cxd_dvr_start(a, flags);
		if (fd < 0) {
			errno = -fd;
			return -1;
		}
		cxd_fd_register(fd, CXD_FD_DVR, index,
				!!(flags & O_NONBLOCK));
		return fd;
	}
	return -EINVAL;
}

/* ------------------------------------------------------------------ */
/* libmcsimple-compatible entry points                                */
/* ------------------------------------------------------------------ */

int
net_open(char *node, int flags)
{
	int fd;

	if (!node)
		return -1;
	fd = cxd_fd_open(node, flags);
	if (fd < 0) {
		if (fd != -1)
			errno = -fd;
		return -1;
	}
	return fd;
}

int
net_close(int fd)
{
	struct cxd_dvb_fd copy;
	struct cxd_dvb_adapter *a = NULL;
	int owned = 0;

	pthread_mutex_lock(&cxd_fds_lock);
	if (fd >= 0 && fd < CXD_DVB_MAX_FDS &&
	    cxd_fds[fd].type != CXD_FD_NONE) {
		copy = cxd_fds[fd];
		memset(&cxd_fds[fd], 0, sizeof(cxd_fds[fd]));
		owned = 1;
	}
	pthread_mutex_unlock(&cxd_fds_lock);

	if (!owned)
		return close(fd);

	a = cxd_adapter_by_index(copy.adapter);
	if (copy.type == CXD_FD_DVR && a) {
		/* Only the last descriptor stops the stream. */
		int last;

		pthread_mutex_lock(&a->lock);
		if (a->dvr_refs > 0)
			a->dvr_refs--;
		last = a->dvr_refs == 0;
		pthread_mutex_unlock(&a->lock);
		if (last)
			cxd_dvr_stop(a);
	}
	if (copy.type == CXD_FD_DMX && a)
		cxd_adapter_update_filters(a);

	return close(fd);
}

int
net_dup(int fd)
{
	struct cxd_dvb_fd copy;
	int nfd, owned = 0;

	pthread_mutex_lock(&cxd_fds_lock);
	if (cxd_fd_lookup_locked(fd)) {
		copy = cxd_fds[fd];
		owned = 1;
	}
	pthread_mutex_unlock(&cxd_fds_lock);

	nfd = dup(fd);
	if (nfd < 0)
		return -1;
	if (owned) {
		cxd_fd_register(nfd, copy.type, copy.adapter, copy.nonblock);
		if (copy.type == CXD_FD_DVR) {
			struct cxd_dvb_adapter *a =
				cxd_adapter_by_index(copy.adapter);

			if (a) {
				pthread_mutex_lock(&a->lock);
				a->dvr_refs++;
				pthread_mutex_unlock(&a->lock);
			}
		}
	}
	return nfd;
}

ssize_t
__net_read(int fd, void *buf, size_t len)
{
	if (!cxd_fd_owned(fd)) {
		errno = EBADF;
		return -1;
	}
	return read(fd, buf, len);
}

int
net_ioctl(int fd, unsigned int request, void *arg)
{
	struct cxd_dvb_fd copy;
	struct cxd_dvb_adapter *a;
	int owned = 0;

	pthread_mutex_lock(&cxd_fds_lock);
	if (cxd_fd_lookup_locked(fd)) {
		copy = cxd_fds[fd];
		owned = 1;
	}
	pthread_mutex_unlock(&cxd_fds_lock);

	if (!owned) {
		errno = EBADF;
		return -1;
	}

	a = cxd_adapter_by_index(copy.adapter);
	if (!a) {
		errno = ENODEV;
		return -1;
	}

	if (copy.type == CXD_FD_FE)
		return cxd_fe_ioctl(a, request, arg);
	if (copy.type == CXD_FD_DMX)
		return cxd_dmx_ioctl(fd, a, request, arg);
	if (copy.type == CXD_FD_DVR) {
		/* The only ioctl DVR handles are none in practice. */
		return 0;
	}

	errno = ENOTTY;
	return -1;
}

int
net_connect(int flags)
{
	int fd;

	(void)flags;
	cxd_scan_adapters(0);
	fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (fd < 0)
		return -1;
	return fd;
}

void *
net_device_enum(int fd, int *id, int subid)
{
	struct cxd_dvb_enum *e;
	struct cxd_dvb_adapter *a;

	(void)fd;
	if (!id || subid != 0)
		return NULL;
	cxd_scan_adapters(0);
	if (*id < 0 || *id >= cxd_nadapters)
		return NULL;
	a = &cxd_adapters[*id];

	e = calloc(1, sizeof(*e));
	if (!e)
		return NULL;
	e->devicename[0] = 'C';
	snprintf((char *)e->devicename, sizeof(e->devicename),
		 "CXD2880 userspace");
	snprintf((char *)e->serial, sizeof(e->serial), "%s", a->spi_path);
	e->delivery_system = SYS_DVBT;
	snprintf((char *)e->frontend_node, CXD_DVB_NODE_LEN,
		 "/dev/dvb/adapter%d/frontend0", a->index);
	snprintf((char *)e->demux_node, CXD_DVB_NODE_LEN,
		 "/dev/dvb/adapter%d/demux0", a->index);
	snprintf((char *)e->dvr_node, CXD_DVB_NODE_LEN,
		 "/dev/dvb/adapter%d/dvr0", a->index);
	return e;
}

char *
media_build_version(void)
{
	return (char *)"libcxd2880-dvb 0.1";
}

/*
 * cxd2880_dvb_monitor - the debugfs-style monitor text of /dev/dvb/adapter<index>.
 *
 * @name gets the bus the adapter is on ("spidev0.0", or the CH347 path),
 * for the caller's labels; @buf the cxd2880_read_monitor_text() output, with
 * @full adding the channel and echo monitors. The read takes the adapter's
 * SPI lock like a status ioctl and never opens or wakes the tuner: an
 * adapter that is not open returns the header with state 0.
 *
 * Returns the text length, -ENODEV for an unknown adapter, or a negative
 * error from the read.
 */
int
cxd2880_dvb_monitor(int index, int full, char *name, size_t namelen,
		    char *buf, size_t len)
{
	struct cxd_dvb_adapter *a;
	const char *base;
	uint64_t t0;
	int ret;

	if (!buf || len == 0)
		return -EINVAL;
	a = cxd_adapter_by_index(index);
	if (!a)
		return -ENODEV;
	if (name && namelen) {
		base = strrchr(a->spi_path, '/');
		snprintf(name, namelen, "%s", base ? base + 1 : a->spi_path);
	}
	pthread_mutex_lock(&a->io_lock);
	if (!a->dev) {
		pthread_mutex_unlock(&a->io_lock);
		ret = snprintf(buf, len, "status_version=1\nstate=0\nsys=0\n"
			       "freq_khz=0\nbw_mhz=0\n");
		return ret < 0 || (size_t)ret >= len ? -ENOSPC : ret;
	}
	t0 = cxd_dvb_now_us();
	ret = cxd2880_read_monitor_text(a->dev, full, buf, len);
	cxd_dvb_loss_max(&a->loss.mon_hold_max_us, cxd_dvb_now_us() - t0);
	pthread_mutex_unlock(&a->io_lock);
	return ret;
}

/*
 * cxd2880_dvb_ts_monitor - TS loss counters of /dev/dvb/adapter<index>.
 *
 * "key=value" lines: the tuner's TS buffer counters (overflow, max_backlog,
 * SPI read errors; only while the adapter is open), the dvr pipe size and
 * the blocks dropped because the pipe was full, and the maxima since the
 * previous call (see cxd2880_dvb_loss.h). Like cxd2880_dvb_monitor() it
 * never opens or wakes the tuner. Optional: a caller finds it with dlsym().
 *
 * Returns the text length, -ENODEV for an unknown adapter, -EINVAL or
 * -ENOSPC.
 */
int
cxd2880_dvb_ts_monitor(int index, char *buf, size_t len)
{
	struct cxd2880_ts_stats ts;
	struct cxd_dvb_adapter *a;
	uint32_t overflow_events = 0;
	int have_ts = 0, pipe_size = -1;

	if (!buf || len == 0)
		return -EINVAL;
	a = cxd_adapter_by_index(index);
	if (!a)
		return -ENODEV;
	pthread_mutex_lock(&a->io_lock);
	if (a->dev && cxd2880_get_ts_stats(a->dev, &ts) == 0 &&
	    cxd2880_get_ts_overflow_events(a->dev, &overflow_events) == 0)
		have_ts = 1;
	pthread_mutex_unlock(&a->io_lock);
	pthread_mutex_lock(&a->lock);
	if (a->dvr_wr >= 0)
		pipe_size = fcntl(a->dvr_wr, F_GETPIPE_SZ);
	pthread_mutex_unlock(&a->lock);
	return cxd_dvb_loss_text(&a->loss, have_ts ? &ts : NULL,
				 overflow_events, pipe_size, buf, len);
}
