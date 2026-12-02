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

#include "cxd2880.h"
#include "cxd2880_fe_status.h"
#include "cxd2880_integ.h"
#include "cxd2880_io.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_tnrdmd.h"
#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_tnrdmd_dvbt2.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"
#include "cxd2880_spidev.h"

#define CXD2880_HW_PID_SLOTS 16
#define CXD2880_MAX_TS_PKT 1000
#define CXD2880_AGC_SETTLE_MS 1000
#define CXD2880_AUTO_LOCK_MS 3000
#define CXD2880_TYPE_MASK 0x1fu

struct cxd2880_dev {
	struct cxd2880_spidev sp;
	struct cxd2880_io io;
	struct cxd2880_tnrdmd tnr;
	struct cxd2880_dvbt_tune_param dvbt;
	struct cxd2880_dvbt2_tune_param dvbt2;
	uint32_t freq_hz;
	uint32_t bw_hz;
	enum cxd2880_std std;
	int ts_started;
};

struct cxd2880_probe_ctx {
	struct cxd2880_spidev sp;
	struct cxd2880_io io;
};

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

	memset(&globbuf, 0, sizeof(globbuf));
	ret = glob("/dev/spidev*", 0, NULL, &globbuf);
	if (ret == GLOB_NOMATCH)
		return 0;
	if (ret)
		return -ENOENT;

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

int cxd2880_open(struct cxd2880_dev **devp, const char *spi_path,
		 uint32_t speed_hz)
{
	struct cxd2880_dev *dev;
	struct cxd2880_tnrdmd_create_param create;
	u8 id = 0;
	int ret;
	u8 bank_zero = 0;

	if (!devp || !spi_path)
		return -EINVAL;

	dev = calloc(1, sizeof(*dev));
	if (!dev)
		return -ENOMEM;

	dev->sp.fd = -1;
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

	memset(&create, 0, sizeof(create));
	create.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	create.xtal_share_type = CXD2880_TNRDMD_XTAL_SHARE_NONE;
	create.en_internal_ldo = 1;
	create.xosc_cap = 18;
	create.xosc_i = 8;
	create.stationary_use = 1;

	ret = cxd2880_tnrdmd_create(&dev->tnr, &dev->io, &create);
	if (ret)
		goto err_close;

	ret = cxd2880_integ_init(&dev->tnr);
	if (ret)
		goto err_close;

	ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
				     CXD2880_TNRDMD_CFG_TSPIN_CURRENT, 0x00);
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

void cxd2880_close(struct cxd2880_dev *dev)
{
	if (!dev)
		return;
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

static int cxd2880_clear_ts_buffer(struct cxd2880_dev *dev)
{
	u8 cmd = 0x03;
	int ret;

	ret = dev->sp.spi.write(&dev->sp.spi, &cmd, 1);
	if (ret)
		return ret;
	dev->ts_started = 1;
	return 0;
}

static int cxd2880_tune_one(struct cxd2880_dev *dev, enum cxd2880_std std,
			    uint16_t plp_id)
{
	enum cxd2880_dtv_bandwidth bw;
	int ret;

	ret = cxd2880_bw_map(dev->bw_hz, &bw);
	if (ret)
		return ret;

	if (std == CXD2880_DVBT2) {
		dev->dvbt2.center_freq_khz = dev->freq_hz / 1000;
		dev->dvbt2.bandwidth = bw;
		dev->dvbt2.data_plp_id = plp_id;
		dev->dvbt2.profile = CXD2880_DVBT2_PROFILE_BASE;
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

	/* The demodulator needs a second of AGC settling before phase two. */
	msleep(CXD2880_AGC_SETTLE_MS);

	if (std == CXD2880_DVBT2)
		ret = cxd2880_tnrdmd_dvbt2_tune2(&dev->tnr, &dev->dvbt2);
	else
		ret = cxd2880_tnrdmd_dvbt_tune2(&dev->tnr, &dev->dvbt);
	if (ret)
		return ret;

	dev->std = std;
	dev->ts_started = 0;
	return 0;
}

int cxd2880_tune(struct cxd2880_dev *dev, uint32_t frequency_hz,
		 uint32_t bandwidth_hz, enum cxd2880_std standard,
		 uint16_t plp_id)
{
	int ret;
	int waited;

	if (!dev || frequency_hz == 0)
		return -EINVAL;
	if (standard != CXD2880_AUTO && standard != CXD2880_DVBT &&
	    standard != CXD2880_DVBT2)
		return -EINVAL;

	dev->freq_hz = frequency_hz;
	dev->bw_hz = bandwidth_hz;

	if (standard != CXD2880_AUTO)
		return cxd2880_tune_one(dev, standard, plp_id);

	ret = cxd2880_tune_one(dev, CXD2880_DVBT2, plp_id);
	if (ret)
		return ret;

	/* Give DVB-T2 a fair shot before falling back to DVB-T. */
	for (waited = 0; waited < CXD2880_AUTO_LOCK_MS; waited += 200) {
		struct cxd2880_status st;

		msleep(200);
		if (cxd2880_read_status(dev, &st) == 0 && st.has_lock)
			return 0;
	}

	return cxd2880_tune_one(dev, CXD2880_DVBT, 0);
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

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		if (cxd2880_tnrdmd_dvbt_mon_snr(&dev->tnr, &snr) == 0)
			status->snr_mdb = snr;
	} else {
		if (cxd2880_tnrdmd_dvbt2_mon_snr(&dev->tnr, &snr) == 0)
			status->snr_mdb = snr;
	}

	return 0;
}

int cxd2880_read_signal(struct cxd2880_dev *dev, int *strength_percent)
{
	u8 ssi = 0;
	int ret;

	if (!dev || !strength_percent)
		return -EINVAL;

	*strength_percent = 0;
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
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

static int cxd2880_read_ts_info(struct cxd2880_dev *dev,
				unsigned int *pkt_num)
{
	u8 cmd = 0x20;
	u8 info[2];
	int ret;

	ret = dev->sp.spi.write_read(&dev->sp.spi, &cmd, 1, info, 2);
	if (ret)
		return ret;

	*pkt_num = ((info[0] & 0x07) << 8) | info[1];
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

	return dev->sp.spi.write_read(&dev->sp.spi, cmd, sizeof(cmd), buf,
				      pkts * 188);
}

ssize_t cxd2880_read_ts(struct cxd2880_dev *dev, void *buf, size_t buflen,
			int timeout_ms)
{
	int waited = 0;
	int ret;

	if (!dev || !buf || buflen < 188)
		return -EINVAL;

	if (!dev->ts_started) {
		ret = cxd2880_clear_ts_buffer(dev);
		if (ret)
			return ret;
	}

	for (;;) {
		unsigned int pkts = 0;
		unsigned int want;

		ret = cxd2880_read_ts_info(dev, &pkts);
		if (ret)
			return ret;

		if (pkts > 0) {
			want = (unsigned int)(buflen / 188);
			if (want > pkts)
				want = pkts;
			if (want > CXD2880_MAX_TS_PKT)
				want = CXD2880_MAX_TS_PKT;
			if (want > dev->sp.max_xfer / 188)
				want = dev->sp.max_xfer / 188;
			if (want == 0)
				return -ENOSPC;

			ret = cxd2880_read_ts_block(dev, buf, want);
			if (ret)
				return ret;
			return (ssize_t)want * 188;
		}

		if (waited >= timeout_ms)
			return 0;
		msleep(5);
		waited += 5;
	}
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
		return -EINVAL;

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
	if (!dev || !pids)
		return -EINVAL;
	return cxd2880_write_pid_filter(dev, pids, count, negative);
}

int cxd2880_clear_pid_filter(struct cxd2880_dev *dev)
{
	static const uint16_t null_pid = 0x1fff;

	if (!dev)
		return -EINVAL;
	/* Negative filter on the null PID: everything else reaches the host. */
	return cxd2880_write_pid_filter(dev, &null_pid, 1, 1);
}
