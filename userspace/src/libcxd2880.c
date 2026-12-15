// SPDX-License-Identifier: GPL-2.0
/*
 * libcxd2880.c - userspace frontend for the Sony CXD2880.
 *
 * The register-level tuner is the kernel driver's portable core, compiled
 * unchanged against userspace shims. This file owns the device lifecycle,
 * the tune sequence and the SPI TS buffer protocol that used to live in
 * spi/cxd2880-spi.c.
 */

#include <errno.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cxd2880.h"
#include "cxd2880_checkpoint.h"
#include "cxd2880_err.h"
#include "cxd2880_priv.h"
#include "cxd2880_psi.h"
#include "cxd2880_fe_status.h"
#include "cxd2880_integ.h"
#include "cxd2880_io.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_log.h"
#include "cxd2880_plp.h"
#include "cxd2880_tnrdmd.h"
#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_tnrdmd_dvbt2.h"
#include "cxd2880_tnrdmd_mon.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"
#include "cxd2880_spidev.h"
#ifdef CXD2880_HAVE_CH347
#include "cxd2880_ch347.h"
#endif

#define CXD2880_HW_PID_SLOTS 16
#define CXD2880_MAX_TS_PKT 1000
#define CXD2880_AGC_SETTLE_MS 1000
#define CXD2880_AUTO_LOCK_MS 3000
#define CXD2880_TYPE_MASK 0x1fu
/* Post-SDT grace periods for the optional NIT and EIT tables. */
#define CXD2880_IDENTIFY_NIT_GRACE_MS 500
#define CXD2880_IDENTIFY_EIT_GRACE_MS 1000

static int cxd2880_cancel_requested(const struct cxd2880_dev *dev);
static void cxd2880_cancel_clear(struct cxd2880_dev *dev);

struct cxd2880_probe_ctx {
	struct cxd2880_spidev sp;
	struct cxd2880_io io;
};

const char *cxd2880_version(void)
{
	return CXD2880_VERSION_STRING;
}

const char *cxd2880_strerror(int err)
{
	if (err >= 0)
		return "success";
	return strerror(-err);
}

static int cxd2880_bw_map(uint32_t bw_hz, enum cxd2880_dtv_bandwidth *bw)
{
	switch (bw_hz) {
	case 1712000:
		*bw = CXD2880_DTV_BW_1_7_MHZ;
		return 0;
	case 5000000:
		*bw = CXD2880_DTV_BW_5_MHZ;
		return 0;
	case 6000000:
		*bw = CXD2880_DTV_BW_6_MHZ;
		return 0;
	case 7000000:
		*bw = CXD2880_DTV_BW_7_MHZ;
		return 0;
	case 8000000:
		*bw = CXD2880_DTV_BW_8_MHZ;
		return 0;
	default:
		return -EINVAL;
	}
}

static int cxd2880_probe_open(struct cxd2880_probe_ctx *ctx, const char *path)
{
	struct cxd2880_spi *spi;
	u8 id = 0;
	int ret;

	memset(ctx, 0, sizeof(*ctx));
	ret = cxd2880_spidev_open(&ctx->sp, path, 1000000);
	if (ret)
		return ret;

	spi = &ctx->sp.spi;
	ret = cxd2880_io_spi_create(&ctx->io, spi, 0);
	if (ret)
		goto out;

	ret = ctx->io.write_reg(&ctx->io, CXD2880_IO_TGT_SYS, 0x00, 0x00);
	if (ret)
		goto out;

	ret = ctx->io.read_regs(&ctx->io, CXD2880_IO_TGT_SYS, 0xfd, &id, 1);
	if (ret)
		goto out;

	if (id != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X &&
	    id != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11) {
		ret = -ENODEV;
		goto out;
	}

	ret = (int)id;
out:
	cxd2880_spidev_close(&ctx->sp);
	return ret;
}

int cxd2880_probe(const char *spi_path, uint8_t *chip_id)
{
	struct cxd2880_probe_ctx ctx;
	int ret;

	if (!spi_path || !chip_id)
		return -EINVAL;

	ret = cxd2880_probe_open(&ctx, spi_path);
	if (ret < 0)
		return ret;

	*chip_id = (uint8_t)ret;
	return 0;
}

static int cxd2880_bus_match(const char *path, const char *bus)
{
	unsigned int b, c;
	char want[64];

	if (!bus || !*bus)
		return 1;

	if (strchr(bus, '/'))
		return strcmp(path, bus) == 0;

	if (sscanf(bus, "spi%u.%u", &b, &c) == 2) {
		snprintf(want, sizeof(want), "/dev/spidev%u.%u", b, c);
		return strcmp(path, want) == 0;
	}

	if (sscanf(bus, "spi%u", &b) == 1) {
		snprintf(want, sizeof(want), "/dev/spidev%u.", b);
		return strncmp(path, want, strlen(want)) == 0;
	}

	return 0;
}

int cxd2880_discover(const char *bus, char **paths, size_t max)
{
	glob_t globbuf;
	size_t i;
	int found = 0;
	int ret;

	if (!paths || max == 0)
		return -EINVAL;

#ifdef CXD2880_HAVE_CH347
	if (!bus || !*bus || strcmp(bus, CXD2880_CH347_PATH) == 0) {
		uint8_t id;

		ret = cxd2880_probe(CXD2880_CH347_PATH, &id);
		if (ret == 0) {
			if ((size_t)found < max) {
				paths[found] = strdup(CXD2880_CH347_PATH);
				if (!paths[found])
					return -ENOMEM;
				found++;
			}
			if (bus && *bus)
				return found;
		} else if (ret != -ENODEV || (bus && *bus)) {
			return ret == -ENODEV ? 0 : ret;
		}
	}
#endif
	memset(&globbuf, 0, sizeof(globbuf));
	ret = glob("/dev/spidev*", 0, NULL, &globbuf);
	if (ret == GLOB_NOMATCH)
		return found;
	if (ret)
		return found > 0 ? found : -ENOENT;

	for (i = 0; i < globbuf.gl_pathc && (size_t)found < max; i++) {
		uint8_t id;
		char *copy;

		if (!cxd2880_bus_match(globbuf.gl_pathv[i], bus))
			continue;
		if (cxd2880_probe(globbuf.gl_pathv[i], &id))
			continue;
		copy = strdup(globbuf.gl_pathv[i]);
		if (!copy)
			break;
		paths[found++] = copy;
	}

	globfree(&globbuf);
	return found;
}

static int cxd2880_init_tuner(struct cxd2880_dev *dev)
{
	struct cxd2880_tnrdmd_create_param create;
	int ret;

	memset(&create, 0, sizeof(create));
	create.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	create.xtal_share_type = CXD2880_TNRDMD_XTAL_SHARE_NONE;
	create.en_internal_ldo = 1;
	create.xosc_cap = 18;
	create.xosc_i = 8;
	create.stationary_use = 1;

	ret = cxd2880_tnrdmd_create(&dev->tnr, &dev->io, &create);
	if (ret)
		return ret;

	/* create() zeroes the tuner, so re-install a diagnostic LNA override. */
	if (dev->lna_override)
		dev->tnr.lna_thrs_tbl_air = &dev->lna_air;

	ret = cxd2880_integ_init(&dev->tnr);
	if (ret)
		return ret;

	return cxd2880_tnrdmd_set_cfg(&dev->tnr,
				      CXD2880_TNRDMD_CFG_TSPIN_CURRENT, 0x00);
}

int cxd2880_open(struct cxd2880_dev **devp, const char *spi_path,
		 uint32_t speed_hz)
{
	struct cxd2880_dev *dev;
	u8 id = 0;
	int ret;
	u8 bank_zero = 0;

	if (!devp || !spi_path)
		return -EINVAL;
	*devp = NULL;
	if (strlen(spi_path) >= CXD2880_SPI_PATH_MAX)
		return -ENAMETOOLONG;

	dev = calloc(1, sizeof(*dev));
	if (!dev)
		return -ENOMEM;

	dev->sp.fd = -1;
	snprintf(dev->spi_path, sizeof(dev->spi_path), "%s", spi_path);
	dev->speed_hz = speed_hz;
	ret = cxd2880_spidev_open(&dev->sp, spi_path, speed_hz);
	if (ret)
		goto err_free;

	ret = cxd2880_io_spi_create(&dev->io, &dev->sp.spi, 0);
	if (ret)
		goto err_close;

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_SYS, 0x00, bank_zero);
	if (ret)
		goto err_close;
	ret = dev->io.read_regs(&dev->io, CXD2880_IO_TGT_SYS, 0xfd, &id, 1);
	if (ret)
		goto err_close;
	if (id != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X &&
	    id != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11) {
		ret = -ENODEV;
		goto err_close;
	}

	ret = cxd2880_init_tuner(dev);
	if (ret)
		goto err_close;

	*devp = dev;
	return 0;

err_close:
	cxd2880_spidev_close(&dev->sp);
err_free:
	free(dev);
	return ret;
}

int cxd2880_sleep(struct cxd2880_dev *dev)
{
	int ret;

	if (!dev)
		return -EINVAL;

	ret = cxd2880_tnrdmd_sleep(&dev->tnr);
	if (ret)
		return ret;

	dev->freq_hz = 0;
	dev->bw_hz = 0;
	dev->std = CXD2880_AUTO;
	dev->ts_started = 0;
	return 0;
}

int cxd2880_wake(struct cxd2880_dev *dev)
{
	int ret;

	if (!dev)
		return -EINVAL;

	ret = cxd2880_init_tuner(dev);
	if (ret)
		return ret;

	dev->freq_hz = 0;
	dev->bw_hz = 0;
	dev->std = CXD2880_AUTO;
	dev->ts_started = 0;
	return 0;
}

int cxd2880_recover_bus(struct cxd2880_dev *dev)
{
	int ret;

	if (!dev || !dev->spi_path[0])
		return -EINVAL;

	/* Drop whatever is left of the old transport before reopening it. */
	cxd2880_spidev_close(&dev->sp);
	memset(&dev->sp, 0, sizeof(dev->sp));
	dev->sp.fd = -1;

	if (dev->bus_reopen) {
		ret = dev->bus_reopen(dev);
	} else {
		ret = cxd2880_spidev_open(&dev->sp, dev->spi_path,
					  dev->speed_hz);
		if (!ret)
			ret = cxd2880_io_spi_create(&dev->io, &dev->sp.spi, 0);
	}
	if (ret)
		goto err;

	ret = cxd2880_init_tuner(dev);
	if (ret)
		goto err;

	/* A recovered bus starts a fresh operation, not a cancelled one. */
	cxd2880_cancel_clear(dev);
	dev->bus_error = 0;
	dev->freq_hz = 0;
	dev->bw_hz = 0;
	dev->std = CXD2880_AUTO;
	dev->ts_started = 0;
	return 0;

err:
	/*
	 * The transport is gone, so there is nothing left to power down. Mark
	 * the tuner as sleeping before the callbacks are cleared: close() must
	 * skip the active-tuner shutdown rather than follow dev->io into the
	 * now-NULL SPI transport.
	 */
	dev->tnr.state = CXD2880_TNRDMD_STATE_SLEEP;
	cxd2880_spidev_close(&dev->sp);
	memset(&dev->sp, 0, sizeof(dev->sp));
	dev->sp.fd = -1;
	return ret;
}

void cxd2880_close(struct cxd2880_dev *dev)
{
	if (!dev)
		return;
	/* Power the tuner down, but never keep the handle open for it. */
	(void)cxd2880_sleep(dev);
	cxd2880_spidev_close(&dev->sp);
	free(dev);
}

int cxd2880_chip_id(struct cxd2880_dev *dev, uint8_t *chip_id)
{
	enum cxd2880_tnrdmd_chip_id id;
	int ret;

	if (!dev || !chip_id)
		return -EINVAL;

	ret = cxd2880_tnrdmd_chip_id(&dev->tnr, &id);
	if (ret)
		return ret;
	*chip_id = (uint8_t)id;
	return 0;
}

/*
 * Reset the PID counters from the current filter metadata. The caller either
 * has just installed a filter or has just started a new stream.
 */
static void cxd2880_pid_stats_reset(struct cxd2880_dev *dev)
{
	size_t i;

	memset(&dev->pid_stats, 0, sizeof(dev->pid_stats));
	dev->pid_stats.filter_active = dev->pid_filter_active;
	dev->pid_stats.negative = dev->pid_filter_negative;
	dev->pid_stats.software = dev->pid_filter_software;
	dev->pid_stats.count = dev->pid_filter_count;
	for (i = 0; i < dev->pid_filter_count; i++)
		dev->pid_stats.pid[i].pid = dev->pid_filter_pids[i];
}

static void cxd2880_pid_filter_store(struct cxd2880_dev *dev,
				     const uint16_t *pids, size_t count,
				     int negative, int software)
{
	dev->pid_filter_active = count > 0;
	dev->pid_filter_negative = negative ? 1 : 0;
	dev->pid_filter_software = software;
	dev->pid_filter_count = count;
	if (count)
		memcpy(dev->pid_filter_pids, pids, count * sizeof(pids[0]));
	cxd2880_pid_stats_reset(dev);
}

static int cxd2880_pid_index(const struct cxd2880_dev *dev, uint16_t pid)
{
	size_t i;

	for (i = 0; i < dev->pid_filter_count; i++) {
		if (dev->pid_filter_pids[i] == pid)
			return (int)i;
	}
	return -1;
}

/*
 * Apply the effective filter to a block of TS packets and update the
 * accounting. Hardware filters need no compaction: the chip already dropped
 * the unwanted packets, so only the counters are refreshed. A host-side
 * filter compacts the kept packets towards the start of @buf.
 *
 * Return: number of packets left in @buf.
 */
static size_t cxd2880_filter_ts_block(struct cxd2880_dev *dev, u8 *buf,
				      size_t pkts)
{
	size_t i, kept = 0;

	if (!dev->pid_filter_active)
		return pkts;

	for (i = 0; i < pkts; i++) {
		u8 *pkt = buf + i * 188;
		uint16_t pid = (uint16_t)(((uint16_t)(pkt[1] & 0x1f) << 8) |
					  pkt[2]);
		int idx = cxd2880_pid_index(dev, pid);
		int keep = 1;

		if (dev->pid_filter_software) {
			int match = idx >= 0;

			keep = dev->pid_filter_negative ? !match : match;
		}

		if (idx >= 0) {
			dev->pid_stats.pid[idx].packets++;
			dev->pid_stats.pid[idx].bytes += 188;
		}

		if (keep) {
			if (kept != i)
				memmove(buf + kept * 188, pkt, 188);
			kept++;
		} else {
			dev->pid_stats.dropped_packets++;
			dev->pid_stats.dropped_bytes += 188;
		}
	}

	dev->pid_stats.total_packets += kept;
	dev->pid_stats.total_bytes += (uint64_t)kept * 188;
	return kept;
}

/*
 * A removal or transport fault invalidates the handle for streaming. Mark it
 * so the caller can reopen the same bus with cxd2880_recover_bus(); the hot
 * read path never reopens the device itself.
 */
static void cxd2880_note_ts_error(struct cxd2880_dev *dev, int err)
{
	switch (err) {
	case -ENODEV:
	case -EPIPE:
	case -EIO:
		dev->bus_error = err;
		break;
	default:
		break;
	}
}

static int cxd2880_clear_ts_buffer(struct cxd2880_dev *dev)
{
	u8 cmd = 0x03;
	int ret;

	ret = dev->sp.spi.write(&dev->sp.spi, &cmd, 1);
	if (ret) {
		cxd2880_note_ts_error(dev, ret);
		return ret;
	}
	dev->ts_started = 1;
	dev->ts_packets = 0;
	dev->ts_bytes = 0;
	dev->ts_info_errors = 0;
	dev->ts_read_errors = 0;
	dev->ts_overflow = 0;
	dev->ts_overflow_events = 0;
	dev->ts_overflow_on = 0;
	dev->ts_underflow = 0;
	dev->ts_max_backlog = 0;
	dev->ts_starts++;
	cxd2880_pid_stats_reset(dev);
	return 0;
}

static enum cxd2880_dvbt2_profile
cxd2880_map_profile(enum cxd2880_scan_profile profile)
{
	switch (profile) {
	case CXD2880_SCAN_PROFILE_ANY:
		return CXD2880_DVBT2_PROFILE_ANY;
	case CXD2880_SCAN_PROFILE_LITE:
		return CXD2880_DVBT2_PROFILE_LITE;
	default:
		return CXD2880_DVBT2_PROFILE_BASE;
	}
}

/*
 * Recover a failed tuner power-on.
 *
 * A power-on attempt can stop after setting SYS 0x2b (power requested) but
 * before writing SYS 0x2a (power control), typically after the power-good
 * status bit in SYS bank 0x0a stayed low. The DVB-T set_freq path trusts
 * 0x2b and skips its own power-on sequence, so the tuner stays off and never
 * locks. The hardware does start when 0x2a is written directly, so force the
 * pair of registers before a DVB-T tune.
 */
int cxd2880_fix_tuner_power(struct cxd2880_dev *dev)
{
	u8 power = 0;
	u8 on = 0x00;
	u8 requested = 0;
	int ret;

	if (!dev)
		return -EINVAL;

	ret = cxd2880_reg_read(dev, CXD2880_REG_SYS, 0x00, 0x2a, &power, 1);
	if (ret)
		return ret;
	ret = cxd2880_reg_read(dev, CXD2880_REG_SYS, 0x00, 0x2b,
			       &requested, 1);
	if (ret)
		return ret;

	/*
	 * 0x2a=0x03 with 0x2b=0x00 is a legitimate powered-off state left by
	 * t_power_x(off); let the core run its normal power-on sequence.
	 * Only the failed transition (power requested but still off) needs
	 * the forced write.
	 */
	if (requested != 0x01 || power == 0x00)
		return 0;

	requested = 0x01;
	ret = cxd2880_reg_write(dev, CXD2880_REG_SYS, 0x00, 0x2b,
				 &requested, 1);
	if (ret)
		return ret;
	ret = cxd2880_reg_write(dev, CXD2880_REG_SYS, 0x00, 0x2a, &on, 1);
	if (ret)
		return ret;
	msleep(5);
	cxd2880_log_debug("tuner power stuck off (0x2a=0x%02x), forced on",
			  power);
	return 0;
}

static void cxd2880_tune_wait(struct cxd2880_dev *dev, unsigned int ms)
{
	if (dev->wait_hook)
		dev->wait_hook(dev->wait_hook_arg, ms);
	else
		msleep(ms);
}

void cxd2880_set_wait_hook(struct cxd2880_dev *dev,
			   void (*hook)(void *arg, unsigned int ms), void *arg)
{
	if (!dev)
		return;
	dev->wait_hook = hook;
	dev->wait_hook_arg = hook ? arg : NULL;
}

static int cxd2880_tune_one(struct cxd2880_dev *dev, enum cxd2880_std std,
			    uint16_t plp_id, enum cxd2880_scan_profile profile)
{
	enum cxd2880_dtv_bandwidth bw;
	int ret;

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;

	if (std == CXD2880_DVBT) {
		ret = cxd2880_fix_tuner_power(dev);
		if (ret)
			return ret;
	}

	ret = cxd2880_bw_map(dev->bw_hz, &bw);
	if (ret)
		return ret;

	cxd2880_log_debug("tune: %.3f MHz %s plp %u", dev->freq_hz / 1e6,
			  std == CXD2880_DVBT2 ? "DVB-T2" : "DVB-T", plp_id);

	if (std == CXD2880_DVBT2) {
		dev->dvbt2.center_freq_khz = dev->freq_hz / 1000;
		dev->dvbt2.bandwidth = bw;
		dev->dvbt2.data_plp_id = plp_id;
		dev->dvbt2.profile = cxd2880_map_profile(profile);
		dev->dvbt2.tune_info = CXD2880_TNRDMD_DVBT2_TUNE_INFO_OK;
		ret = cxd2880_tnrdmd_dvbt2_tune1(&dev->tnr, &dev->dvbt2);
	} else {
		dev->dvbt.center_freq_khz = dev->freq_hz / 1000;
		dev->dvbt.bandwidth = bw;
		dev->dvbt.profile = CXD2880_DVBT_PROFILE_HP;
		ret = cxd2880_tnrdmd_dvbt_tune1(&dev->tnr, &dev->dvbt);
	}
	if (ret)
		return ret;

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;

	/* The demodulator needs a second of AGC settling before phase two. */
	dev->settling = 1;
	cxd2880_tune_wait(dev, CXD2880_AGC_SETTLE_MS);
	dev->settling = 0;

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;

	if (std == CXD2880_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_tune2(&dev->tnr, &dev->dvbt2);
	else
		ret = cxd2880_tnrdmd_dvbt_tune2(&dev->tnr, &dev->dvbt);
	if (ret)
		return ret;

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;

	/* Pick the measurement periods the kernel would use for BER/PER. */
	(void)cxd2880_err_setup(dev);

	dev->std = std;
	dev->ts_started = 0;
	return 0;
}

static int cxd2880_tune_internal(struct cxd2880_dev *dev, uint32_t frequency_hz,
				 uint32_t bandwidth_hz, enum cxd2880_std standard,
				 uint16_t plp_id,
				 enum cxd2880_scan_profile profile)
{
	int ret;
	int waited;

	if (!dev || frequency_hz == 0)
		return -EINVAL;
	if (standard != CXD2880_AUTO && standard != CXD2880_DVBT &&
	    standard != CXD2880_DVBT2)
		return -EINVAL;

	/* The waiting tune owns the handle until its phase two. */
	if (dev->settling)
		return -EBUSY;

	/* A new tune starts with a clean cancellation flag. */
	cxd2880_cancel_clear(dev);

	dev->freq_hz = frequency_hz;
	dev->bw_hz = bandwidth_hz;

	if (standard != CXD2880_AUTO)
		return cxd2880_tune_one(dev, standard, plp_id, profile);

	ret = cxd2880_tune_one(dev, CXD2880_DVBT2, plp_id, profile);
	if (ret)
		return ret;

	/* Give DVB-T2 a fair shot before falling back to DVB-T. */
	for (waited = 0; waited < CXD2880_AUTO_LOCK_MS; waited += 200) {
		struct cxd2880_status st;

		cxd2880_tune_wait(dev, 200);
		if (cxd2880_cancel_requested(dev))
			return -ECANCELED;
		if (cxd2880_read_status(dev, &st) == 0 && st.has_lock)
			return 0;
	}

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;
	cxd2880_log_debug("auto: no DVB-T2 lock, falling back to DVB-T");
	return cxd2880_tune_one(dev, CXD2880_DVBT, 0, profile);
}

int cxd2880_tune(struct cxd2880_dev *dev, uint32_t frequency_hz,
		 uint32_t bandwidth_hz, enum cxd2880_std standard,
		 uint16_t plp_id)
{
	return cxd2880_tune_internal(dev, frequency_hz, bandwidth_hz, standard,
				     plp_id, CXD2880_SCAN_PROFILE_BASE);
}

int cxd2880_tune_profile(struct cxd2880_dev *dev, uint32_t frequency_hz,
			 uint32_t bandwidth_hz, enum cxd2880_std standard,
			 uint16_t plp_id, enum cxd2880_scan_profile profile)
{
	if (profile != CXD2880_SCAN_PROFILE_ANY &&
	    profile != CXD2880_SCAN_PROFILE_BASE &&
	    profile != CXD2880_SCAN_PROFILE_LITE)
		return -EINVAL;
	return cxd2880_tune_internal(dev, frequency_hz, bandwidth_hz, standard,
				     plp_id, profile);
}

int cxd2880_read_status(struct cxd2880_dev *dev, struct cxd2880_status *status)
{	u8 sync = 0, lock = 0, unlock = 0;
	int ret;
	int snr = 0;

	if (!dev || !status)
		return -EINVAL;

	memset(status, 0, sizeof(*status));
	status->frequency_hz = dev->freq_hz;
	status->bandwidth_hz = dev->bw_hz;
	status->standard = dev->std;
	status->snr_mdb = -1;

	/* Between the tune phases there is nothing to read yet. */
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE || dev->settling) {
		status->sync = -1;
		return 0;
	}

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(&dev->tnr, &sync,
							&lock, &unlock);
	else if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(&dev->tnr, &sync,
							 &lock, &unlock);
	else
		return -EINVAL;

	if (ret == -EAGAIN) {
		status->sync = 7;
		return 0;
	}
	if (ret)
		return ret;

	status->sync = sync;
	status->ts_lock = lock;
	status->has_signal = sync == CXD2880_FE_SYNC_ACQUIRED;
	status->has_carrier = status->has_signal;
	status->has_lock = lock ? 1 : 0;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		if (cxd2880_tnrdmd_dvbt_mon_snr(&dev->tnr, &snr) == 0)
			status->snr_mdb = snr;
	} else {
		if (cxd2880_tnrdmd_dvbt2_mon_snr(&dev->tnr, &snr) == 0)
			status->snr_mdb = snr;
	}

	return 0;
}

int cxd2880_read_status_fast(struct cxd2880_dev *dev,
			     struct cxd2880_status *status)
{
	u8 sync = 0, lock = 0, unlock = 0;
	int ret;

	if (!dev || !status)
		return -EINVAL;

	memset(status, 0, sizeof(*status));
	status->frequency_hz = dev->freq_hz;
	status->bandwidth_hz = dev->bw_hz;
	status->standard = dev->std;
	status->snr_mdb = -1;

	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE) {
		status->sync = -1;
		return 0;
	}

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(&dev->tnr, &sync,
							&lock, &unlock);
	else if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(&dev->tnr, &sync,
							 &lock, &unlock);
	else
		return -EINVAL;

	if (ret == -EAGAIN) {
		status->sync = 7;
		return 0;
	}
	if (ret)
		return ret;

	status->sync = sync;
	status->ts_lock = lock;
	status->has_signal = sync == CXD2880_FE_SYNC_ACQUIRED;
	status->has_carrier = status->has_signal;
	status->has_lock = lock ? 1 : 0;

	return 0;
}

int cxd2880_read_signal(struct cxd2880_dev *dev, int *strength_percent)
{
	u8 ssi = 0;
	int ret;

	if (!dev || !strength_percent)
		return -EINVAL;

	*strength_percent = 0;
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE || dev->settling)
		return 0;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_ssi(&dev->tnr, &ssi);
	else if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_mon_ssi(&dev->tnr, &ssi);
	else
		return -EINVAL;

	/* No lock yet: report no signal instead of failing the ioctl. */
	if (ret == -EAGAIN || ret == -EINVAL)
		return 0;
	if (ret)
		return ret;

	*strength_percent = ssi;
	return 0;
}


static int64_t cxd2880_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int cxd2880_read_carrier_offset(struct cxd2880_dev *dev, int32_t *offset_hz)
{
	int offset = 0;
	int ret;

	if (!dev || !offset_hz)
		return -EINVAL;

	*offset_hz = 0;
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_carrier_offset(&dev->tnr, &offset);
	else if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_mon_carrier_offset(&dev->tnr, &offset);
	else
		return -EINVAL;

	/* Not acquired yet: the caller sees zero rather than an error. */
	if (ret == -EAGAIN || ret == -EINVAL)
		return 0;
	if (ret)
		return ret;

	*offset_hz = offset;
	return 0;
}

int cxd2880_read_rf_level(struct cxd2880_dev *dev, int *rf_level_mdbm)
{
	int level = 0;
	int ret;

	if (!dev || !rf_level_mdbm)
		return -EINVAL;
	*rf_level_mdbm = 0;
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EAGAIN;

	ret = cxd2880_tnrdmd_mon_rf_lvl(&dev->tnr, &level);
	if (ret)
		return ret;
	*rf_level_mdbm = level;
	return 0;
}

static int cxd2880_cancel_requested(const struct cxd2880_dev *dev)
{
	return __atomic_load_n(&dev->cancel, __ATOMIC_SEQ_CST);
}

static void cxd2880_cancel_clear(struct cxd2880_dev *dev)
{
	__atomic_store_n(&dev->cancel, 0, __ATOMIC_SEQ_CST);
}

static int cxd2880_scan_wait(struct cxd2880_dev *dev, unsigned int dwell_ms,
			     struct cxd2880_status *st, int *synced)
{
	int64_t deadline = cxd2880_now_ms() + dwell_ms;

	*synced = 0;
	for (;;) {
		if (cxd2880_cancel_requested(dev))
			return -ECANCELED;
		if (cxd2880_read_status(dev, st) == 0) {
			if (st->sync == CXD2880_FE_SYNC_ACQUIRED)
				*synced = 1;
			if (st->has_lock)
				return 1;
		}
		if (cxd2880_now_ms() >= deadline)
			return 0;
		msleep(100);
	}
}


static void cxd2880_scan_cell_id(struct cxd2880_dev *dev,
				 struct cxd2880_scan_result *r)
{
	r->cell_id = -1;
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return;
	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		struct cxd2880_dvbt_tpsinfo tps;
		int i;

		for (i = 0; i < 3; i++) {
			if (cxd2880_tnrdmd_dvbt_mon_tps_info(&dev->tnr, &tps) == 0 &&
			    tps.cell_id_ok) {
				r->cell_id = tps.cell_id;
				break;
			}
			msleep(100);
		}
	} else if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2) {
		struct cxd2880_dvbt2_l1pre l1;

		if (cxd2880_tnrdmd_dvbt2_mon_l1_pre(&dev->tnr, &l1) == 0 &&
		    l1.cell_id != 0xffff)
			r->cell_id = l1.cell_id;
	}
}

void cxd2880_scan_identify(struct cxd2880_dev *dev,
			   struct cxd2880_scan_result *r,
			   unsigned int identify_ms)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result res;
	uint8_t *buf;
	int64_t deadline;
	int64_t sdt_seen;
	size_t i;
	uint16_t pids[4] = { 0x0000, 0x0010, 0x0011, 0x0012 };

	r->onid = -1;
	r->tsid = -1;
	r->provider[0] = '\0';
	r->network[0] = '\0';
	dev->scan_service_count = 0;
	if (!r->ts_lock || identify_ms == 0)
		return;
	if (cxd2880_set_pid_filter(dev, pids, 4, 0))
		return;

	cxd2880_psi_init(&psi);
	buf = malloc(188 * 100);
	if (!buf) {
		cxd2880_clear_pid_filter(dev);
		return;
	}
	deadline = cxd2880_now_ms() + identify_ms;
	sdt_seen = 0;
	while (cxd2880_now_ms() < deadline) {
		int64_t now;
		ssize_t n;

		/*
		 * PAT and SDT are what the identifiers need. The NIT and the
		 * EIT present/following table are optional, so give each a
		 * bounded grace period after the SDT instead of waiting for
		 * the 3 s budget on a mux that never sends one.
		 */
		if (psi.have_pat && psi.have_sdt) {
			now = cxd2880_now_ms();
			if (!sdt_seen)
				sdt_seen = now;
			/*
			 * A single EIT section only covers one service: keep
			 * reading until every identified service has been
			 * heard from, or the grace period expires.
			 */
			if ((cxd2880_psi_eit_complete(&psi) ||
			     now - sdt_seen >= CXD2880_IDENTIFY_EIT_GRACE_MS) &&
			    (psi.have_nit ||
			     now - sdt_seen >= CXD2880_IDENTIFY_NIT_GRACE_MS))
				break;
		}
		n = cxd2880_read_ts(dev, buf, 188 * 100, 100);
		if (n <= 0)
			continue;
		cxd2880_psi_feed_ts(&psi, buf, (size_t)n);
		if (psi.nit_pid != pids[1]) {
			pids[1] = (uint16_t)psi.nit_pid;
			cxd2880_set_pid_filter(dev, pids, 4, 0);
		}
	}
	free(buf);
	cxd2880_clear_pid_filter(dev);

	cxd2880_psi_get(&psi, &res);
	if (res.have_sdt) {
		r->onid = res.onid;
		r->tsid = res.tsid;
		snprintf(r->provider, sizeof(r->provider), "%s", res.provider);
	} else if (res.have_pat) {
		r->tsid = res.tsid;
	}
	if (res.have_nit)
		snprintf(r->network, sizeof(r->network), "%s", res.network);
	for (i = 0; i < res.n_services && i < CXD2880_SCAN_MAX_SERVICES; i++) {
		const struct cxd2880_psi_service *src = &res.services[i];
		struct cxd2880_scan_service *dst = &dev->scan_services[i];

		dst->service_id = src->service_id;
		dst->service_type = src->service_type;
		memcpy(dst->name, src->name, sizeof(dst->name));
		memcpy(dst->provider, src->provider, sizeof(dst->provider));
		dst->has_event = src->has_event;
		memcpy(dst->event_name, src->event_name,
		       sizeof(dst->event_name));
		memcpy(dst->event_text, src->event_text,
		       sizeof(dst->event_text));
	}
	dev->scan_service_count =
		res.n_services < CXD2880_SCAN_MAX_SERVICES ?
		res.n_services : CXD2880_SCAN_MAX_SERVICES;
}

size_t cxd2880_scan_service_count(const struct cxd2880_dev *dev)
{
	return dev ? dev->scan_service_count : 0;
}

size_t cxd2880_scan_get_services(const struct cxd2880_dev *dev,
				 struct cxd2880_scan_service *services,
				 size_t max)
{
	size_t n;

	if (!dev)
		return 0;
	n = dev->scan_service_count;
	if (!services || max == 0)
		return n;
	if (n > max)
		n = max;
	memcpy(services, dev->scan_services, n * sizeof(services[0]));
	return dev->scan_service_count;
}

static int cxd2880_scan_emit(struct cxd2880_dev *dev,
			     const struct cxd2880_scan_params *params,
			     cxd2880_scan_cb cb, void *opaque,
			     uint32_t freq_hz, uint32_t bw_hz,
			     enum cxd2880_std std,
			     enum cxd2880_scan_profile profile, int plp,
			     const struct cxd2880_status *st, int *stop)
{
	struct cxd2880_scan_result r;
	int signal_pct = 0;
	int rf_level = 0;
	int rf_valid;
	int32_t offset = 0;

	rf_valid = cxd2880_read_rf_level(dev, &rf_level) == 0;
	if (!params->report_rf) {
		if (params->require_ts_lock && !st->has_lock)
			return 0;
		if (!st->has_lock && st->sync != CXD2880_FE_SYNC_ACQUIRED)
			return 0;
		if (params->min_snr_mdb > 0 && st->snr_mdb >= 0 &&
		    st->snr_mdb < params->min_snr_mdb)
			return 0;
		if (params->min_rf_mdbm && rf_valid &&
		    rf_level < params->min_rf_mdbm)
			return 0;
	}

	cxd2880_read_signal(dev, &signal_pct);
	if (!params->report_rf && params->min_signal_pct > 0 &&
	    signal_pct < params->min_signal_pct)
		return 0;
	cxd2880_read_carrier_offset(dev, &offset);

	memset(&r, 0, sizeof(r));
	r.cell_id = -1;
	r.onid = -1;
	r.tsid = -1;
	r.frequency_hz = freq_hz;
	r.bandwidth_hz = bw_hz;
	r.system = std;
	r.profile = profile;
	r.plp = plp;
	r.sync = st->sync;
	r.ts_lock = st->has_lock;
	r.snr_mdb = st->snr_mdb;
	r.signal_pct = signal_pct;
	r.rf_valid = rf_valid;
	r.rf_level_mdbm = rf_level;
	r.carrier_offset_hz = offset;
	/* Do not report a previous candidate's services with this result. */
	dev->scan_service_count = 0;
	if (st->has_lock || st->sync == CXD2880_FE_SYNC_ACQUIRED) {
		if (params->identify)
			cxd2880_scan_identify(dev, &r, params->identify_ms);
		cxd2880_scan_cell_id(dev, &r);
	}

	if (cb && cb(opaque, &r))
		*stop = 1;
	return 1;
}

static int cxd2880_scan_plps(struct cxd2880_dev *dev, unsigned int dwell_ms,
			     uint16_t *plps, size_t max, size_t *count)
{
	u8 ids[256];
	u8 n = 0;
	size_t i;
	int64_t deadline = cxd2880_now_ms() + dwell_ms;
	int ret;

	*count = 0;
	for (;;) {
		if (cxd2880_cancel_requested(dev))
			return -ECANCELED;
		ret = cxd2880_tnrdmd_dvbt2_mon_data_plps(&dev->tnr, ids, &n);
		if (ret == 0) {
			if (n > max)
				n = (u8)max;
			for (i = 0; i < n; i++)
				plps[i] = ids[i];
			*count = n;
			return 0;
		}
		if (ret != -EAGAIN)
			return ret;
		if (cxd2880_now_ms() >= deadline)
			return -EAGAIN;
		msleep(100);
	}
}

struct cxd2880_scan_plp_ctx {
	struct cxd2880_dev *dev;
	const struct cxd2880_scan_params *params;
	cxd2880_scan_cb cb;
	void *opaque;
	uint32_t freq_hz;
	uint32_t bw_hz;
	enum cxd2880_std std;
	struct cxd2880_status st;
	int emitted;
	int stop;
};

static int cxd2880_scan_plp_probe(void *opaque, uint16_t plp, int *ts_lock)
{
	struct cxd2880_scan_plp_ctx *ctx = opaque;
	int synced = 0;
	int ret;

	ret = cxd2880_tune_profile(ctx->dev, ctx->freq_hz, ctx->bw_hz,
				   ctx->std, plp, ctx->params->profile);
	if (ret)
		return ret;
	ret = cxd2880_scan_wait(ctx->dev, ctx->params->dwell_ms,
				&ctx->st, &synced);
	if (ret < 0)
		return ret;
	*ts_lock = ctx->st.has_lock;
	return 0;
}

static int cxd2880_scan_plp_report(void *opaque, uint16_t plp, int ts_lock)
{
	struct cxd2880_scan_plp_ctx *ctx = opaque;

	(void)ts_lock;
	if (cxd2880_scan_emit(ctx->dev, ctx->params, ctx->cb, ctx->opaque,
			      ctx->freq_hz, ctx->bw_hz, ctx->std,
			      ctx->params->profile, plp, &ctx->st, &ctx->stop))
		ctx->emitted = 1;
	return ctx->stop;
}

/*
 * Retune and validate every data PLP. All of them are reported, not just the
 * first one that locks; report_rf and the signal/SNR gates still decide what
 * reaches the callback.
 */
static int cxd2880_scan_walk_plps(struct cxd2880_dev *dev,
				  const struct cxd2880_scan_params *params,
				  cxd2880_scan_cb cb, void *opaque,
				  uint32_t freq_hz, uint32_t bw_hz,
				  enum cxd2880_std std,
				  const uint16_t *plps, size_t nplps,
				  int *emitted, int *stop)
{
	struct cxd2880_scan_plp_ctx ctx;
	struct cxd2880_plp_ops ops = {
		.probe = cxd2880_scan_plp_probe,
		.report = cxd2880_scan_plp_report,
	};
	int skip_unlocked;
	int ret;

	memset(&ctx, 0, sizeof(ctx));
	ctx.dev = dev;
	ctx.params = params;
	ctx.cb = cb;
	ctx.opaque = opaque;
	ctx.freq_hz = freq_hz;
	ctx.bw_hz = bw_hz;
	ctx.std = std;

	skip_unlocked = params->require_ts_lock && !params->report_rf;
	ret = cxd2880_plp_walk(plps, nplps, &ops, &ctx, skip_unlocked, NULL);
	*emitted = ctx.emitted;
	*stop = ctx.stop;
	return ret;
}

int cxd2880_scan(struct cxd2880_dev *dev,
		 const struct cxd2880_scan_params *params,
		 cxd2880_scan_cb cb, void *opaque)
{
	enum cxd2880_std systems[2];
	size_t nsystems = 0, bw_i, off_i, fi;
	size_t nfreqs;
	uint32_t freq;
	int use_channels;
	int64_t deadline = 0;
	int sys_i;
	int stop = 0;

	if (!dev || !params || !params->bandwidths_hz ||
	    params->n_bandwidths == 0)
		return -EINVAL;
	use_channels = params->channels_hz != NULL;
	if (use_channels) {
		if (params->n_channels == 0)
			return -EINVAL;
		nfreqs = params->n_channels;
	} else {
		uint32_t f;

		if (params->step_hz == 0 ||
		    params->start_hz > params->end_hz)
			return -EINVAL;
		nfreqs = 0;
		for (f = params->start_hz;;) {
			nfreqs++;
			if (f >= params->end_hz ||
			    params->end_hz - f < params->step_hz)
				break;
			f += params->step_hz;
		}
	}
	if (params->system == CXD2880_AUTO) {
		if (params->t2_first) {
			systems[nsystems++] = CXD2880_DVBT2;
			systems[nsystems++] = CXD2880_DVBT;
		} else {
			systems[nsystems++] = CXD2880_DVBT;
			systems[nsystems++] = CXD2880_DVBT2;
		}
	} else if (params->system == CXD2880_DVBT2 ||
		   params->system == CXD2880_DVBT) {
		systems[nsystems++] = params->system;
	} else {
		return -EINVAL;
	}
	if (params->plp_mode == CXD2880_SCAN_PLP_LIST &&
	    (!params->plps || params->n_plps == 0))
		return -EINVAL;

	cxd2880_cancel_clear(dev);
	if (params->max_seconds)
		deadline = cxd2880_now_ms() +
			   (int64_t)params->max_seconds * 1000;

	for (fi = 0; fi < nfreqs; fi++) {
		int emitted = 0;

		freq = use_channels ? params->channels_hz[fi] :
			params->start_hz + (uint32_t)fi * params->step_hz;
		if (cxd2880_cancel_requested(dev))
			return -ECANCELED;
		if (deadline && cxd2880_now_ms() >= deadline)
			return 0;
		if (cxd2880_checkpoint_contains(params->skip_hz,
						params->n_skip_hz, freq))
			continue;

		for (sys_i = 0; sys_i < (int)nsystems && !emitted; sys_i++) {
			enum cxd2880_std sys = systems[sys_i];

			for (bw_i = 0; bw_i < params->n_bandwidths && !emitted;
			     bw_i++) {
				for (off_i = 0;
				     off_i < (params->n_offsets ? params->n_offsets : 1) && !emitted;
				     off_i++) {
					int32_t off = params->n_offsets ?
						params->offsets_hz[off_i] : 0;
					uint32_t try_hz = freq + off;
					unsigned int try_i;

					for (try_i = 0;
					     try_i < (params->retries ? params->retries : 1) && !emitted;
					     try_i++) {
						struct cxd2880_status st;
						int synced = 0;
						int ret;

						ret = cxd2880_tune_profile(dev, try_hz,
							params->bandwidths_hz[bw_i],
							sys,
							sys == CXD2880_DVBT2 ?
								(params->plp_mode == CXD2880_SCAN_PLP_AUTO ? 0xffff :
								 (params->plp_mode == CXD2880_SCAN_PLP_LIST ? params->plps[0] : 0xffff)) : 0,
							params->profile);
						if (ret == -ECANCELED)
							return ret;
						if (ret)
							continue;
						if (params->min_rf_mdbm) {
							int rf = 0;

							if (cxd2880_read_rf_level(dev, &rf) == 0 &&
							    rf < params->min_rf_mdbm) {
								if (params->report_rf) {
									memset(&st, 0, sizeof(st));
									st.sync = -1;
									cxd2880_scan_emit(dev, params, cb, opaque,
											  try_hz,
											  params->bandwidths_hz[bw_i],
											  sys, params->profile, -1,
											  &st, &stop);
									if (stop)
										return 0;
								}
								emitted = 1;
								continue;
							}
						}
						ret = cxd2880_scan_wait(dev, params->dwell_ms,
									&st, &synced);
						if (ret < 0)
							return ret;

						if (sys == CXD2880_DVBT2 &&
						    params->plp_mode == CXD2880_SCAN_PLP_ALL) {
							uint16_t plps[256];
							size_t nplps = 0;

							if (!synced && !st.has_lock)
								continue;
							ret = cxd2880_scan_plps(dev, params->dwell_ms,
										plps, 256, &nplps);
							if (ret == -ECANCELED)
								return ret;
							if (ret)
								continue;
							ret = cxd2880_scan_walk_plps(dev, params, cb, opaque,
										    try_hz,
										    params->bandwidths_hz[bw_i],
										    sys, plps, nplps,
										    &emitted, &stop);
							if (ret)
								return ret;
							if (stop)
								return 0;
						} else if (sys == CXD2880_DVBT2 &&
							   params->plp_mode == CXD2880_SCAN_PLP_LIST) {
							ret = cxd2880_scan_walk_plps(dev, params, cb, opaque,
										    try_hz,
										    params->bandwidths_hz[bw_i],
										    sys, params->plps,
										    params->n_plps,
										    &emitted, &stop);
							if (ret)
								return ret;
							if (stop)
								return 0;
						} else {
							int plp = sys == CXD2880_DVBT2 ? -1 : -1;

							if (cxd2880_scan_emit(dev, params, cb, opaque,
									      try_hz,
									      params->bandwidths_hz[bw_i],
									      sys, params->profile,
									      plp, &st, &stop)) {
								emitted = 1;
								if (stop)
									return 0;
							}
						}
					}
				}
			}
		}
	}
	return 0;
}

void cxd2880_cancel(struct cxd2880_dev *dev)
{
	if (dev)
		__atomic_store_n(&dev->cancel, 1, __ATOMIC_SEQ_CST);
}

void cxd2880_scan_cancel(struct cxd2880_dev *dev)
{
	cxd2880_cancel(dev);
}

static int cxd2880_read_ts_info(struct cxd2880_dev *dev,
				unsigned int *pkt_num)
{
	u8 cmd = 0x20;
	u8 info[2];
	int ret;

	ret = dev->sp.spi.write_read(&dev->sp.spi, &cmd, 1, info, 2);
	if (ret) {
		dev->ts_info_errors++;
		cxd2880_note_ts_error(dev, ret);
		return ret;
	}

	if (info[0] & 0x10) {
		dev->ts_overflow++;
		if (!dev->ts_overflow_on)
			dev->ts_overflow_events++;
	}
	dev->ts_overflow_on = !!(info[0] & 0x10);
	if (info[0] & 0x08)
		dev->ts_underflow++;
	*pkt_num = ((info[0] & 0x07) << 8) | info[1];
	if (*pkt_num > dev->ts_max_backlog)
		dev->ts_max_backlog = *pkt_num;
	return 0;
}

static int cxd2880_read_ts_block(struct cxd2880_dev *dev, void *buf,
				 unsigned int pkts)
{
	u8 cmd[3] = {
		0x10,
		(u8)(pkts >> 8),
		(u8)pkts,
	};
	int ret;

	ret = dev->sp.spi.write_read(&dev->sp.spi, cmd, sizeof(cmd), buf,
				     pkts * 188);
	if (ret) {
		dev->ts_read_errors++;
		cxd2880_note_ts_error(dev, ret);
	}
	return ret;
}

ssize_t cxd2880_read_ts(struct cxd2880_dev *dev, void *buf, size_t buflen,
			int timeout_ms)
{
	int waited = 0;
	int ret;
	int64_t deadline;

	if (!dev || !buf || buflen < 188)
		return -EINVAL;

	/* A faulted bus stays faulted until cxd2880_recover_bus(). */
	if (dev->bus_error)
		return dev->bus_error;

	if (cxd2880_cancel_requested(dev))
		return -ECANCELED;

	/* No TS before phase two; the caller retries after a short sleep. */
	if (dev->settling)
		return -EAGAIN;

	if (!dev->ts_started) {
		ret = cxd2880_clear_ts_buffer(dev);
		if (ret)
			return ret;
	}

	deadline = cxd2880_now_ms() + (timeout_ms > 0 ? timeout_ms : 0);

	for (;;) {
		unsigned int pkts = 0;
		unsigned int budget, cap, got, remaining;

		if (cxd2880_cancel_requested(dev))
			return -ECANCELED;

		ret = cxd2880_read_ts_info(dev, &pkts);
		if (ret)
			return ret;

		if (pkts > 0) {
			budget = (unsigned int)(buflen / 188);
			if (budget > CXD2880_MAX_TS_PKT)
				budget = CXD2880_MAX_TS_PKT;
			if (budget > pkts)
				budget = pkts;
			if (budget == 0)
				return -ENOSPC;

			/*
			 * One transfer can hold less than the caller's buffer
			 * (spidev is 4 KiB on kernels without the BUFSIZ
			 * ioctl). Drain what the chip reported in
			 * transfer-sized blocks under the single status poll:
			 * the caller sees the whole backlog at once instead of
			 * paying a status poll per block.
			 */
			cap = CXD2880_MAX_TS_PKT;
			if (cap > dev->sp.max_xfer / 188)
				cap = dev->sp.max_xfer / 188;
			if (cap == 0)
				return -ENOSPC;

			got = 0;
			remaining = budget;
			while (remaining > 0) {
				unsigned int want = remaining < cap ?
						    remaining : cap;
				size_t kept;

				ret = cxd2880_read_ts_block(dev,
							    buf + got * 188,
							    want);
				if (ret)
					return ret;
				kept = cxd2880_filter_ts_block(dev,
							       buf + got * 188,
							       want);
				got += (unsigned int)kept;
				remaining -= want;
			}
			if (got == 0) {
				/* Everything was filtered out on the host. */
				if (timeout_ms == 0 ||
				    cxd2880_now_ms() >= deadline)
					return 0;
				continue;
			}
			dev->ts_packets += got;
			dev->ts_bytes += (uint64_t)got * 188;
			return (ssize_t)got * 188;
		}

		if (waited >= timeout_ms)
			return 0;
		msleep(5);
		waited += 5;
	}
}

int cxd2880_get_ts_stats(struct cxd2880_dev *dev,
			 struct cxd2880_ts_stats *stats)
{
	if (!dev || !stats)
		return -EINVAL;

	memset(stats, 0, sizeof(*stats));
	stats->packets = dev->ts_packets;
	stats->bytes = dev->ts_bytes;
	stats->starts = dev->ts_starts;
	stats->info_errors = dev->ts_info_errors;
	stats->read_errors = dev->ts_read_errors;
	stats->overflow = dev->ts_overflow;
	stats->underflow = dev->ts_underflow;
	stats->max_backlog = dev->ts_max_backlog;
	return 0;
}

int cxd2880_get_ts_overflow_events(struct cxd2880_dev *dev, uint32_t *events)
{
	if (!dev || !events)
		return -EINVAL;

	*events = dev->ts_overflow_events;
	return 0;
}

int cxd2880_get_pid_stats(struct cxd2880_dev *dev,
			  struct cxd2880_pid_stats *stats)
{
	if (!dev || !stats)
		return -EINVAL;

	memcpy(stats, &dev->pid_stats, sizeof(*stats));
	return 0;
}

static int cxd2880_write_pid_filter(struct cxd2880_dev *dev,
				    const uint16_t *pids, size_t count,
				    int negative)
{
	u8 data[1 + CXD2880_HW_PID_SLOTS * 2];
	size_t i;
	u8 zero = 0x00;
	int ret;

	if (count > CXD2880_HW_PID_SLOTS)
		return -E2BIG;

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_DMD, 0x00, zero);
	if (ret)
		return ret;

	memset(data, 0, sizeof(data));
	data[0] = negative ? 0x01 : 0x00;

	for (i = 0; i < count; i++) {
		data[1 + i * 2] = (u8)((pids[i] >> 8) | 0x20);
		data[2 + i * 2] = (u8)(pids[i] & 0xff);
	}

	return dev->io.write_regs(&dev->io, CXD2880_IO_TGT_DMD, 0x50, data,
				  sizeof(data));
}

int cxd2880_set_pid_filter(struct cxd2880_dev *dev, const uint16_t *pids,
			   size_t count, int negative)
{
	static const uint16_t null_pid = 0x1fff;
	size_t i;
	int ret;

	if (!dev || (!pids && count))
		return -EINVAL;
	if (count > CXD2880_TS_SW_PIDS_MAX)
		return -E2BIG;
	for (i = 0; i < count; i++) {
		if (pids[i] > 0x1fff)
			return -ERANGE;
	}

	if (count > CXD2880_HW_PID_SLOTS) {
		/*
		 * Too many PIDs for the 16 hardware slots. Put the chip in
		 * pass-all mode and keep the real filter in software. If the
		 * hardware write fails the previous filter (and its counters)
		 * stays in place.
		 */
		ret = cxd2880_write_pid_filter(dev, &null_pid, 1, 1);
		if (ret)
			return ret;
		cxd2880_pid_filter_store(dev, pids, count, negative, 1);
		return 0;
	}

	ret = cxd2880_write_pid_filter(dev, pids, count, negative);
	if (ret)
		return ret;
	cxd2880_pid_filter_store(dev, pids, count, negative, 0);
	return 0;
}

int cxd2880_clear_pid_filter(struct cxd2880_dev *dev)
{
	static const uint16_t null_pid = 0x1fff;
	int ret;

	if (!dev)
		return -EINVAL;
	/* Negative filter on the null PID: everything else reaches the host. */
	ret = cxd2880_write_pid_filter(dev, &null_pid, 1, 1);
	if (ret)
		return ret;
	cxd2880_pid_filter_store(dev, NULL, 0, 0, 0);
	return 0;
}

int cxd2880_get_pid_filter(struct cxd2880_dev *dev,
			   struct cxd2880_ts_pid_filter *filter)
{
	u8 data[1 + CXD2880_HW_PID_SLOTS * 2];
	size_t i;
	int ret;

	if (!dev || !filter)
		return -EINVAL;

	memset(filter, 0, sizeof(*filter));

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_DMD, 0x00, 0x00);
	if (ret)
		return ret;
	ret = dev->io.read_regs(&dev->io, CXD2880_IO_TGT_DMD, 0x50, data,
				sizeof(data));
	if (ret)
		return ret;

	filter->negative = !!(data[0] & 0x01);
	for (i = 0; i < CXD2880_HW_PID_SLOTS; i++) {
		u8 hi = data[1 + i * 2];
		u8 lo = data[2 + i * 2];

		if (!(hi & 0x20))
			continue;
		filter->pid[filter->count].pid =
			(uint16_t)(((uint16_t)(hi & 0x1f) << 8) | lo);
		filter->pid[filter->count].enabled = 1;
		filter->count++;
	}

	return 0;
}
