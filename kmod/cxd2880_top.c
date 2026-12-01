// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_top.c
 * Sony CXD2880 DVB-T2/T tuner + demodulator driver
 *
 * Copyright (C) 2016, 2017, 2018 Sony Semiconductor Solutions Corporation
 */

#define pr_fmt(fmt) KBUILD_MODNAME ": %s: " fmt, __func__

#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/property.h>
#include <linux/seqlock.h>
#include <linux/sysfs.h>
#include <linux/seq_file.h>
#include <linux/spi/spi.h>
#include <linux/vmalloc.h>

#include <media/dvb_frontend.h>
#include <linux/int_log.h>

#include "cxd2880.h"
#include "cxd2880_attach.h"
#include "cxd2880_ber_period.h"
#include "cxd2880_dbg_chip_id.h"
#include "cxd2880_dbg_cpucmd.h"
#include "cxd2880_dbg_iqcap.h"
#include "cxd2880_dbg_lna.h"
#include "cxd2880_dbg_regs.h"
#include "cxd2880_dbg_status.h"
#include "cxd2880_fe_status.h"
#include "cxd2880_log.h"
#include "cxd2880_tune_state.h"
#include "cxd2880_tnrdmd_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_integ.h"
#include "cxd2880_tnrdmd_dvbt2.h"
#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_spi_device.h"
#include "cxd2880_sysfs.h"
#include "cxd2880_tnrdmd_driver_version.h"

/* Per-tune messages at info level; see cxd2880_op_log() in cxd2880_log.h. */
static bool tune_log;
module_param(tune_log, bool, 0644);
MODULE_PARM_DESC(tune_log,
		 "Log each tune, lock and status race at info level (default: debug)");

struct cxd2880_priv;

/* One attribute of the cxd2880/ group: show() finds its device and field. */
struct cxd2880_sysfs_attr {
	struct device_attribute attr;
	struct cxd2880_priv *priv;
	enum cxd2880_sysfs_field field;
};

struct cxd2880_priv {
	struct cxd2880_tnrdmd tnrdmd;
	struct spi_device *spi;
	struct cxd2880_io regio;
	struct cxd2880_spi_device spi_device;
	struct cxd2880_spi cxd2880_spi;
	struct cxd2880_dvbt_tune_param dvbt_tune_param;
	struct cxd2880_dvbt2_tune_param dvbt2_tune_param;
	struct mutex *spi_mutex; /* For SPI access exclusive control */
	unsigned long pre_ber_update;
	unsigned long pre_ber_interval;
	unsigned long post_ber_update;
	unsigned long post_ber_interval;
	unsigned long ucblock_update;
	unsigned long ucblock_interval;
	enum fe_status s;
	struct dentry *dbg_dir;
	s64 dbg_last_ms;	/* status reads are rate limited */
	struct cxd2880_dbg_lna_state lna;
	struct cxd2880_dbg_iqcap_rec *iqcap_buf;
	size_t iqcap_len;
	struct mutex iqcap_lock;	/* serialises a capture and its read */
	struct cxd2880_dbg_cpucmd_state cpucmd;
	struct mutex cpucmd_lock;	/* serialises a command and its read */
	seqlock_t tune_lock;	/* set_frontend writes tune, readers copy it */
	struct cxd2880_tune_snap tune;
	seqlock_t sysfs_lock;	/* publishes the sysfs snapshot */
	struct cxd2880_sysfs_snap sysfs;
	s64 sysfs_last_ms;	/* the 200 ms slot shared with debugfs */
	struct cxd2880_sysfs_attr *sysfs_attrs;
	struct attribute **sysfs_group_attrs;
	struct attribute_group sysfs_group;
	bool sysfs_group_created;
};

/* Copy the tune snapshot; true while a tune holds spi_mutex. */
static bool cxd2880_tune_peek(struct cxd2880_priv *priv,
			      struct cxd2880_tune_snap *snap)
{
	unsigned int seq;

	do {
		seq = read_seqbegin(&priv->tune_lock);
		*snap = priv->tune;
	} while (read_seqretry(&priv->tune_lock, seq));

	return cxd2880_tune_busy(snap);
}

/*
 * A status read that finds a tune running answers without spi_mutex: the
 * tune keeps it for about a second. The check is made before the read
 * queues on the mutex; a read that checked just before set_frontend set the
 * flag can still wait once, everything after it does not.
 *
 * Only the debugfs status path (cxd2880_tune_peek directly) ever sees a tune
 * running. The frontend ops that call this (read_status, get_frontend, the
 * legacy signal/SNR/UCB reads) are defensive: dvb-core's frontend thread holds fepriv->sem across
 * set_frontend, and every frontend ioctl takes that semaphore first, so a
 * dvb-core caller waits for the tune in dvb-core and never sees it running.
 */
static bool cxd2880_tuning(struct cxd2880_priv *priv)
{
	struct cxd2880_tune_snap snap;

	return cxd2880_tune_peek(priv, &snap);
}

static void cxd2880_sysfs_publish(struct cxd2880_priv *priv,
				  const struct cxd2880_sysfs_snap *snap)
{
	write_seqlock(&priv->sysfs_lock);
	priv->sysfs = *snap;
	write_sequnlock(&priv->sysfs_lock);
}

/* A tune starts or ends: the snapshot says the measurements are not current. */
static void cxd2880_sysfs_tuning(struct cxd2880_priv *priv, bool tuning)
{
	write_seqlock(&priv->sysfs_lock);
	cxd2880_sysfs_set_tuning(&priv->sysfs, tuning);
	write_sequnlock(&priv->sysfs_lock);
}

/* The DVBv5 counters are only meaningful once the path has read them. */
static void cxd2880_sysfs_set_counter(struct cxd2880_sysfs_snap *snap,
				      enum cxd2880_sysfs_field field,
				      const struct dtv_fe_stats *stats)
{
	bool valid = stats->stat[0].scale == FE_SCALE_COUNTER;

	cxd2880_sysfs_set(snap, field, valid ? 0 : -EINVAL,
			  stats->stat[0].uvalue);
}

/*
 * Refresh the sysfs snapshot. The monitors go over SPI, so this runs under
 * spi_mutex and at most once per CXD2880_DBG_MIN_INTERVAL_MS, from the status
 * path that is reading the frontend anyway. The attributes only copy the
 * published struct: a reader never waits for any of this.
 *
 * @sync, @ts_lock, @unlock come from the sync monitor read_status just made.
 */
static void cxd2880_sysfs_refresh(struct cxd2880_priv *priv,
				  struct dtv_frontend_properties *c,
				  u8 sync, u8 ts_lock, u8 unlock)
{
	struct cxd2880_tnrdmd *t = &priv->tnrdmd;
	struct cxd2880_sysfs_snap snap;
	unsigned int seq;
	s64 khz;
	u16 cpu = 0;
	u32 err = 0;
	int ret, val = 0;

	/* Seed the sequence from what is published: begin() moves it. */
	do {
		seq = read_seqbegin(&priv->sysfs_lock);
		snap = priv->sysfs;
	} while (read_seqretry(&priv->sysfs_lock, seq));
	cxd2880_sysfs_begin(&snap);

	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_STATE, 0, t->state);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_DELIVERY_SYSTEM, 0,
			  c->delivery_system);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_FREQUENCY_KHZ, 0,
			  c->frequency / 1000);
	khz = cxd2880_sysfs_bandwidth_khz(t->bandwidth);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_BANDWIDTH_KHZ,
			  khz ? 0 : -EINVAL, khz);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SYNC_STATE, 0, sync);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_TS_LOCK, 0, ts_lock);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_UNLOCK_DETECTED, 0, unlock);

	ret = cxd2880_tnrdmd_mon_internal_cpu_status(t, &cpu);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_CPU_STATUS, ret, cpu);

	ret = cxd2880_tnrdmd_mon_rf_lvl(t, &val);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_RF_LEVEL_MDBM, ret, val);

	if (t->sys == CXD2880_DTV_SYS_DVBT) {
		ret = cxd2880_tnrdmd_dvbt_mon_carrier_offset(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ,
				  ret, val);
		ret = cxd2880_tnrdmd_dvbt_mon_sampling_offset(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SAMPLING_OFFSET,
				  ret, val);
		ret = cxd2880_tnrdmd_dvbt_mon_snr(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SNR_MDB, ret, val);
		ret = cxd2880_tnrdmd_dvbt_mon_packet_error_number(t, &err);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_PACKET_ERRORS, ret, err);
	} else if (t->sys == CXD2880_DTV_SYS_DVBT2) {
		ret = cxd2880_tnrdmd_dvbt2_mon_carrier_offset(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ,
				  ret, val);
		ret = cxd2880_tnrdmd_dvbt2_mon_sampling_offset(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SAMPLING_OFFSET,
				  ret, val);
		ret = cxd2880_tnrdmd_dvbt2_mon_snr(t, &val);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SNR_MDB, ret, val);
		ret = cxd2880_tnrdmd_dvbt2_mon_packet_error_number(t, &err);
		cxd2880_sysfs_set(&snap, CXD2880_SYSFS_PACKET_ERRORS, ret, err);
	}

	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_PRE_BIT_ERR,
				  &c->pre_bit_error);
	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_PRE_BIT_CNT,
				  &c->pre_bit_count);
	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_POST_BIT_ERR,
				  &c->post_bit_error);
	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_POST_BIT_CNT,
				  &c->post_bit_count);
	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_BLOCK_ERR,
				  &c->block_error);
	cxd2880_sysfs_set_counter(&snap, CXD2880_SYSFS_BLOCK_CNT,
				  &c->block_count);

	cxd2880_sysfs_publish(priv, &snap);
}

/* One attribute: a copy of the published snapshot, never an SPI read. */
static ssize_t cxd2880_sysfs_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct cxd2880_sysfs_attr *sa =
		container_of(attr, struct cxd2880_sysfs_attr, attr);
	struct cxd2880_sysfs_snap snap;
	unsigned int seq;
	int ret;

	do {
		seq = read_seqbegin(&sa->priv->sysfs_lock);
		snap = sa->priv->sysfs;
	} while (read_seqretry(&sa->priv->sysfs_lock, seq));

	ret = cxd2880_sysfs_format(buf, PAGE_SIZE, &snap, sa->field);
	if (ret < 0)
		return ret;

	return ret;
}

static void cxd2880_sysfs_remove(struct cxd2880_priv *priv)
{
	if (!priv->sysfs_group_created)
		return;

	sysfs_remove_group(&priv->spi->dev.kobj, &priv->sysfs_group);
	priv->sysfs_group_created = false;
	kfree(priv->sysfs_group_attrs);
	priv->sysfs_group_attrs = NULL;
	kfree(priv->sysfs_attrs);
	priv->sysfs_attrs = NULL;
}

static int cxd2880_sysfs_create(struct cxd2880_priv *priv)
{
	unsigned int i;
	int ret;

	priv->sysfs_attrs = kcalloc(CXD2880_SYSFS_COUNT,
				    sizeof(*priv->sysfs_attrs), GFP_KERNEL);
	priv->sysfs_group_attrs = kcalloc(CXD2880_SYSFS_COUNT + 1,
					  sizeof(*priv->sysfs_group_attrs),
					  GFP_KERNEL);
	if (!priv->sysfs_attrs || !priv->sysfs_group_attrs) {
		ret = -ENOMEM;
		goto free;
	}

	for (i = 0; i < CXD2880_SYSFS_COUNT; i++) {
		struct cxd2880_sysfs_attr *sa = &priv->sysfs_attrs[i];

		sa->attr.attr.name = cxd2880_sysfs_name(i);
		sa->attr.attr.mode = 0444;
		sa->attr.show = cxd2880_sysfs_show;
		sa->priv = priv;
		sa->field = i;
		priv->sysfs_group_attrs[i] = &sa->attr.attr;
	}
	priv->sysfs_group.name = "cxd2880";
	priv->sysfs_group.attrs = priv->sysfs_group_attrs;

	ret = sysfs_create_group(&priv->spi->dev.kobj, &priv->sysfs_group);
	if (ret)
		goto free;

	priv->sysfs_group_created = true;
	return 0;

free:
	kfree(priv->sysfs_group_attrs);
	priv->sysfs_group_attrs = NULL;
	kfree(priv->sysfs_attrs);
	priv->sysfs_attrs = NULL;
	return ret;
}

static void cxd2880_debugfs_create(struct cxd2880_priv *priv);
static void cxd2880_debugfs_remove(struct cxd2880_priv *priv);

static int cxd2880_pre_bit_err_t(struct cxd2880_tnrdmd *tnrdmd,
				 u32 *pre_bit_err, u32 *pre_bit_count)
{
	u8 rdata[2];
	int ret;

	if (!tnrdmd || !pre_bit_err || !pre_bit_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = slvt_freeze_reg(tnrdmd);
	if (ret)
		return ret;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x10);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x39, rdata, 1);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	if ((rdata[0] & 0x01) == 0) {
		slvt_unfreeze_reg(tnrdmd);
		return -EAGAIN;
	}

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x22, rdata, 2);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	*pre_bit_err = (rdata[0] << 8) | rdata[1];

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x6f, rdata, 1);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	slvt_unfreeze_reg(tnrdmd);

	*pre_bit_count = ((rdata[0] & 0x07) == 0) ?
			 256 : (0x1000 << (rdata[0] & 0x07));

	return 0;
}

static int cxd2880_pre_bit_err_t2(struct cxd2880_tnrdmd *tnrdmd,
				  u32 *pre_bit_err,
				  u32 *pre_bit_count)
{
	u32 period_exp = 0;
	u32 n_ldpc = 0;
	u8 data[5];
	int ret;

	if (!tnrdmd || !pre_bit_err || !pre_bit_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = slvt_freeze_reg(tnrdmd);
	if (ret)
		return ret;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x0b);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x3c, data, sizeof(data));
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	if (!(data[0] & 0x01)) {
		slvt_unfreeze_reg(tnrdmd);
		return -EAGAIN;
	}
	*pre_bit_err =
	((data[1] & 0x0f) << 24) | (data[2] << 16) | (data[3] << 8) | data[4];

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0xa0, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	if (((enum cxd2880_dvbt2_plp_fec)(data[0] & 0x03)) ==
	    CXD2880_DVBT2_FEC_LDPC_16K)
		n_ldpc = 16200;
	else
		n_ldpc = 64800;
	slvt_unfreeze_reg(tnrdmd);

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x20);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x6f, data, 1);
	if (ret)
		return ret;

	period_exp = data[0] & 0x0f;

	*pre_bit_count = (1U << period_exp) * n_ldpc;

	return 0;
}

static int cxd2880_post_bit_err_t(struct cxd2880_tnrdmd *tnrdmd,
				  u32 *post_bit_err,
				  u32 *post_bit_count)
{
	u8 rdata[3];
	u32 bit_error = 0;
	u32 period_exp = 0;
	int ret;

	if (!tnrdmd || !post_bit_err || !post_bit_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x0d);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x15, rdata, 3);
	if (ret)
		return ret;

	if ((rdata[0] & 0x40) == 0)
		return -EAGAIN;

	*post_bit_err = ((rdata[0] & 0x3f) << 16) | (rdata[1] << 8) | rdata[2];

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x10);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x60, rdata, 1);
	if (ret)
		return ret;

	period_exp = (rdata[0] & 0x1f);

	if (period_exp <= 11 && (bit_error > (1U << period_exp) * 204 * 8))
		return -EAGAIN;

	*post_bit_count = (1U << period_exp) * 204 * 8;

	return 0;
}

static int cxd2880_post_bit_err_t2(struct cxd2880_tnrdmd *tnrdmd,
				   u32 *post_bit_err,
				   u32 *post_bit_count)
{
	u32 period_exp = 0;
	u32 n_bch = 0;
	u8 data[3];
	enum cxd2880_dvbt2_plp_fec plp_fec_type =
		CXD2880_DVBT2_FEC_LDPC_16K;
	enum cxd2880_dvbt2_plp_code_rate plp_code_rate =
		CXD2880_DVBT2_R1_2;
	int ret;
	static const u16 n_bch_bits_lookup[2][8] = {
		{7200, 9720, 10800, 11880, 12600, 13320, 5400, 6480},
		{32400, 38880, 43200, 48600, 51840, 54000, 21600, 25920}
	};

	if (!tnrdmd || !post_bit_err || !post_bit_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = slvt_freeze_reg(tnrdmd);
	if (ret)
		return ret;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x0b);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x15, data, 3);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	if (!(data[0] & 0x40)) {
		slvt_unfreeze_reg(tnrdmd);
		return -EAGAIN;
	}

	*post_bit_err =
		((data[0] & 0x3f) << 16) | (data[1] << 8) | data[2];

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x9d, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	plp_code_rate =
	(enum cxd2880_dvbt2_plp_code_rate)(data[0] & 0x07);

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0xa0, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnrdmd);
		return ret;
	}

	plp_fec_type = (enum cxd2880_dvbt2_plp_fec)(data[0] & 0x03);

	slvt_unfreeze_reg(tnrdmd);

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x20);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x72, data, 1);
	if (ret)
		return ret;

	period_exp = data[0] & 0x0f;

	if (plp_fec_type > CXD2880_DVBT2_FEC_LDPC_64K ||
	    plp_code_rate > CXD2880_DVBT2_R2_5)
		return -EAGAIN;

	n_bch = n_bch_bits_lookup[plp_fec_type][plp_code_rate];

	if (*post_bit_err > ((1U << period_exp) * n_bch))
		return -EAGAIN;

	*post_bit_count = (1U << period_exp) * n_bch;

	return 0;
}

static int cxd2880_read_block_err_t(struct cxd2880_tnrdmd *tnrdmd,
				    u32 *block_err,
				    u32 *block_count)
{
	u8 rdata[3];
	int ret;

	if (!tnrdmd || !block_err || !block_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x0d);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x18, rdata, 3);
	if (ret)
		return ret;

	if ((rdata[0] & 0x01) == 0)
		return -EAGAIN;

	*block_err = (rdata[1] << 8) | rdata[2];

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x10);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x5c, rdata, 1);
	if (ret)
		return ret;

	*block_count = 1U << (rdata[0] & 0x0f);

	if ((*block_count == 0) || (*block_err > *block_count))
		return -EAGAIN;

	return 0;
}

static int cxd2880_read_block_err_t2(struct cxd2880_tnrdmd *tnrdmd,
				     u32 *block_err,
				     u32 *block_count)
{
	u8 rdata[3];
	int ret;

	if (!tnrdmd || !block_err || !block_count)
		return -EINVAL;

	if (tnrdmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnrdmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnrdmd->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x0b);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x18, rdata, 3);
	if (ret)
		return ret;

	if ((rdata[0] & 0x01) == 0)
		return -EAGAIN;

	*block_err = (rdata[1] << 8) | rdata[2];

	ret = tnrdmd->io->write_reg(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0x00, 0x24);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io,
				    CXD2880_IO_TGT_DMD,
				    0xdc, rdata, 1);
	if (ret)
		return ret;

	*block_count = 1U << (rdata[0] & 0x0f);

	if ((*block_count == 0) || (*block_err > *block_count))
		return -EAGAIN;

	return 0;
}

static void cxd2880_release(struct dvb_frontend *fe)
{
	struct cxd2880_priv *priv = NULL;

	if (!fe) {
		pr_err("invalid arg.\n");
		return;
	}
	priv = fe->demodulator_priv;
	cxd2880_sysfs_remove(priv);
	cxd2880_debugfs_remove(priv);
	kfree(priv);
}

static int cxd2880_init(struct dvb_frontend *fe)
{
	int ret;
	struct cxd2880_priv *priv = NULL;
	struct cxd2880_tnrdmd_create_param create_param;

	if (!fe) {
		pr_err("invalid arg.\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;

	create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	create_param.xtal_share_type = CXD2880_TNRDMD_XTAL_SHARE_NONE;
	create_param.en_internal_ldo = 1;
	create_param.xosc_cap = 18;
	create_param.xosc_i = 8;
	create_param.stationary_use = 1;

	mutex_lock(priv->spi_mutex);
	if (priv->tnrdmd.io != &priv->regio) {
		ret = cxd2880_tnrdmd_create(&priv->tnrdmd,
					    &priv->regio, &create_param);
		if (ret) {
			mutex_unlock(priv->spi_mutex);
			pr_info("cxd2880 tnrdmd create failed %d\n", ret);
			return ret;
		}
		/* create() cleared the tuner: keep an override set before it. */
		cxd2880_dbg_lna_bind(&priv->lna, &priv->tnrdmd);
	}
	ret = cxd2880_integ_init(&priv->tnrdmd);
	if (ret) {
		mutex_unlock(priv->spi_mutex);
		pr_err("cxd2880 integ init failed %d\n", ret);
		return ret;
	}

	ret = cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
				     CXD2880_TNRDMD_CFG_TSPIN_CURRENT,
				     0x00);
	if (ret) {
		mutex_unlock(priv->spi_mutex);
		pr_err("cxd2880 set config failed %d\n", ret);
		return ret;
	}
	mutex_unlock(priv->spi_mutex);

	pr_debug("OK.\n");

	return ret;
}

static int cxd2880_sleep(struct dvb_frontend *fe)
{
	int ret;
	struct cxd2880_priv *priv = NULL;

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_sleep(&priv->tnrdmd);
	mutex_unlock(priv->spi_mutex);

	pr_debug("tnrdmd_sleep ret %d\n", ret);

	return ret;
}

static int cxd2880_read_signal_strength(struct dvb_frontend *fe,
					u16 *strength)
{
	int ret;
	struct cxd2880_priv *priv = NULL;
	struct dtv_frontend_properties *c = NULL;
	int level = 0;

	if (!fe || !strength) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;

	/*
	 * No signal yet. An error would make Tvheadend drop the ioctl.
	 * Defensive: unreachable during a dvb-core tune (see cxd2880_tuning).
	 */
	if (cxd2880_tuning(priv)) {
		*strength = 0;
		return 0;
	}

	mutex_lock(priv->spi_mutex);
	if (c->delivery_system == SYS_DVBT ||
	    c->delivery_system == SYS_DVBT2) {
		ret = cxd2880_tnrdmd_mon_rf_lvl(&priv->tnrdmd, &level);
	} else {
		pr_debug("invalid system\n");
		mutex_unlock(priv->spi_mutex);
		return -EINVAL;
	}
	mutex_unlock(priv->spi_mutex);

	level /= 125;
	/*
	 * level should be between -105dBm and -30dBm.
	 * E.g. they should be between:
	 * -105000/125 = -840 and -30000/125 = -240
	 */
	level = clamp(level, -840, -240);
	/* scale value to 0x0000-0xffff */
	*strength = ((level + 840) * 0xffff) / (-240 + 840);

	if (ret)
		pr_debug("ret = %d\n", ret);

	return ret;
}

static int cxd2880_read_snr(struct dvb_frontend *fe, u16 *snr)
{
	int ret;
	int snrvalue = 0;
	struct cxd2880_priv *priv = NULL;
	struct dtv_frontend_properties *c = NULL;

	if (!fe || !snr) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;

	/* Defensive: unreachable during a dvb-core tune (see cxd2880_tuning). */
	if (cxd2880_tuning(priv)) {
		*snr = 0;
		return 0;
	}

	mutex_lock(priv->spi_mutex);
	if (c->delivery_system == SYS_DVBT) {
		ret = cxd2880_tnrdmd_dvbt_mon_snr(&priv->tnrdmd,
						  &snrvalue);
	} else if (c->delivery_system == SYS_DVBT2) {
		ret = cxd2880_tnrdmd_dvbt2_mon_snr(&priv->tnrdmd,
						   &snrvalue);
	} else {
		pr_err("invalid system\n");
		mutex_unlock(priv->spi_mutex);
		return -EINVAL;
	}
	mutex_unlock(priv->spi_mutex);

	if (snrvalue < 0)
		snrvalue = 0;
	*snr = snrvalue;

	if (ret)
		pr_debug("ret = %d\n", ret);

	return ret;
}

static int cxd2880_read_ucblocks(struct dvb_frontend *fe, u32 *ucblocks)
{
	int ret;
	struct cxd2880_priv *priv = NULL;
	struct dtv_frontend_properties *c = NULL;

	if (!fe || !ucblocks) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;

	/* Defensive: unreachable during a dvb-core tune (see cxd2880_tuning). */
	if (cxd2880_tuning(priv)) {
		*ucblocks = 0;
		return 0;
	}

	mutex_lock(priv->spi_mutex);
	if (c->delivery_system == SYS_DVBT) {
		ret = cxd2880_tnrdmd_dvbt_mon_packet_error_number(&priv->tnrdmd,
								  ucblocks);
	} else if (c->delivery_system == SYS_DVBT2) {
		ret = cxd2880_tnrdmd_dvbt2_mon_packet_error_number(&priv->tnrdmd,
								   ucblocks);
	} else {
		pr_err("invalid system\n");
		mutex_unlock(priv->spi_mutex);
		return -EINVAL;
	}
	mutex_unlock(priv->spi_mutex);

	if (ret)
		pr_debug("ret = %d\n", ret);

	return ret;
}

static int cxd2880_read_ber(struct dvb_frontend *fe, u32 *ber)
{
	*ber = 0;

	return 0;
}

static int cxd2880_set_ber_per_period_t(struct dvb_frontend *fe)
{
	int ret;
	struct cxd2880_priv *priv;
	struct cxd2880_dvbt_tpsinfo info;
	enum cxd2880_dtv_bandwidth bw;
	u32 pre_ber_rate = 0;
	u32 post_ber_rate = 0;
	u32 ucblock_rate = 0;
	u32 mes_exp = 0;
	static const int cr_table[5] = {31500, 42000, 47250, 52500, 55125};
	static const int denominator_tbl[4] = {125664, 129472, 137088, 152320};

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	bw = priv->dvbt_tune_param.bandwidth;

	ret = cxd2880_tnrdmd_dvbt_mon_tps_info(&priv->tnrdmd,
					       &info);
	if (ret) {
		pr_err("tps monitor error ret = %d\n", ret);
		info.hierarchy = CXD2880_DVBT_HIERARCHY_NON;
		info.constellation = CXD2880_DVBT_CONSTELLATION_QPSK;
		info.guard = CXD2880_DVBT_GUARD_1_4;
		info.rate_hp = CXD2880_DVBT_CODERATE_1_2;
		info.rate_lp = CXD2880_DVBT_CODERATE_1_2;
	}

	if (!cxd2880_ber_dvbt_in_range(info.guard, info.constellation,
				       info.hierarchy, info.rate_hp,
				       info.rate_lp)) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"TPS outside the BER tables, polling conservatively\n");
		goto use_default_periods;
	}

	if (info.hierarchy == CXD2880_DVBT_HIERARCHY_NON) {
		pre_ber_rate = 63000000 * bw * (info.constellation * 2 + 2) /
			       denominator_tbl[info.guard];

		post_ber_rate =	1000 * cr_table[info.rate_hp] * bw *
				(info.constellation * 2 + 2) /
				denominator_tbl[info.guard];

		ucblock_rate = 875 * cr_table[info.rate_hp] * bw *
			       (info.constellation * 2 + 2) /
			       denominator_tbl[info.guard];
	} else {
		u8 data = 0;
		struct cxd2880_tnrdmd *tnrdmd = &priv->tnrdmd;

		ret = tnrdmd->io->write_reg(tnrdmd->io,
					    CXD2880_IO_TGT_DMD,
					    0x00, 0x10);
		if (!ret) {
			ret = tnrdmd->io->read_regs(tnrdmd->io,
						    CXD2880_IO_TGT_DMD,
						    0x67, &data, 1);
			if (ret)
				data = 0x00;
		} else {
			data = 0x00;
		}

		if (data & 0x01) { /* Low priority */
			pre_ber_rate =
				63000000 * bw * (info.constellation * 2 + 2) /
				denominator_tbl[info.guard];

			post_ber_rate = 1000 * cr_table[info.rate_lp] * bw *
					(info.constellation * 2 + 2) /
					denominator_tbl[info.guard];

			ucblock_rate = (1000 * 7 / 8) *	cr_table[info.rate_lp] *
				       bw * (info.constellation * 2 + 2) /
				       denominator_tbl[info.guard];
		} else { /* High priority */
			pre_ber_rate =
				63000000 * bw * 2 / denominator_tbl[info.guard];

			post_ber_rate = 1000 * cr_table[info.rate_hp] * bw * 2 /
					denominator_tbl[info.guard];

			ucblock_rate = (1000 * 7 / 8) * cr_table[info.rate_hp] *
					bw * 2 / denominator_tbl[info.guard];
		}
	}

	if (!cxd2880_ber_rates_valid(pre_ber_rate, post_ber_rate, ucblock_rate)) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"BER rates are zero, polling conservatively\n");
		goto use_default_periods;
	}

	mes_exp = pre_ber_rate < 8192 ? 8 : intlog2(pre_ber_rate) >> 24;
	priv->pre_ber_interval =
		((1U << mes_exp) * 1000 + (pre_ber_rate / 2)) /
		pre_ber_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_VBER_PERIOD,
			       mes_exp == 8 ? 0 : mes_exp - 12);

	mes_exp = intlog2(post_ber_rate) >> 24;
	priv->post_ber_interval =
		((1U << mes_exp) * 1000 + (post_ber_rate / 2)) /
		post_ber_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_BERN_PERIOD,
			       mes_exp);

	mes_exp = intlog2(ucblock_rate) >> 24;
	priv->ucblock_interval =
		((1U << mes_exp) * 1000 + (ucblock_rate / 2)) /
		ucblock_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_PER_MES,
			       mes_exp);

	return 0;

use_default_periods:
	priv->pre_ber_interval = CXD2880_BER_PERIOD_DEFAULT_MS;
	priv->post_ber_interval = CXD2880_BER_PERIOD_DEFAULT_MS;
	priv->ucblock_interval = CXD2880_BER_PERIOD_DEFAULT_MS;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_VBER_PERIOD, 0);
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_BERN_PERIOD, 0);
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT_PER_MES,
			       CXD2880_BER_PERIOD_DEFAULT_PER_MES);

	return 0;
}

static int cxd2880_set_ber_per_period_t2(struct dvb_frontend *fe)
{
	int ret;
	struct cxd2880_priv *priv;
	struct cxd2880_dvbt2_l1pre l1pre;
	struct cxd2880_dvbt2_l1post l1post;
	struct cxd2880_dvbt2_plp plp;
	struct cxd2880_dvbt2_bbheader bbheader;
	enum cxd2880_dtv_bandwidth bw = CXD2880_DTV_BW_1_7_MHZ;
	u32 pre_ber_rate = 0;
	u32 post_ber_rate = 0;
	u32 ucblock_rate = 0;
	u32 mes_exp = 0;
	u32 term_a = 0;
	u32 term_b = 0;
	u32 denominator = 0;
	static const u32 gi_tbl[7] = {32, 64, 128, 256, 8, 152, 76};
	static const u8 n_tbl[6] = {8, 2, 4, 16, 1, 1};
	static const u8 mode_tbl[6] = {2, 8, 4, 1, 16, 32};
	static const u32 kbch_tbl[2][8] = {
		{6952, 9472, 10552, 11632, 12352, 13072, 5152, 6232},
		{32128, 38608, 42960, 48328, 51568, 53760, 0, 0}
	};

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	bw = priv->dvbt2_tune_param.bandwidth;

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_pre(&priv->tnrdmd, &l1pre);
	if (ret) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"l1 pre error %d\n", ret);
		goto error_ber_setting;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_active_plp(&priv->tnrdmd,
						  CXD2880_DVBT2_PLP_DATA, &plp);
	if (ret) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"plp info error %d\n", ret);
		goto error_ber_setting;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_post(&priv->tnrdmd, &l1post);
	if (ret) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"l1 post error %d\n", ret);
		goto error_ber_setting;
	}

	if (!cxd2880_ber_dvbt2_in_range(l1pre.fft_mode, l1pre.gi)) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"L1 outside the BER tables, polling conservatively\n");
		goto error_ber_setting;
	}

	term_a =
		(mode_tbl[l1pre.fft_mode] * (1024 + gi_tbl[l1pre.gi])) *
		(l1pre.num_symbols + n_tbl[l1pre.fft_mode]) + 2048;

	if (l1pre.mixed && l1post.fef_intvl) {
		term_b = (l1post.fef_length + (l1post.fef_intvl / 2)) /
			 l1post.fef_intvl;
	} else {
		term_b = 0;
	}

	switch (bw) {
	case CXD2880_DTV_BW_1_7_MHZ:
		denominator = div_u64((u64)(term_a + term_b) * 71 + (131 / 2),
				      131);
		break;
	case CXD2880_DTV_BW_5_MHZ:
		denominator = ((term_a + term_b) * 7 + 20) / 40;
		break;
	case CXD2880_DTV_BW_6_MHZ:
		denominator = ((term_a + term_b) * 7 + 24) / 48;
		break;
	case CXD2880_DTV_BW_7_MHZ:
		denominator = ((term_a + term_b) + 4) / 8;
		break;
	case CXD2880_DTV_BW_8_MHZ:
	default:
		denominator = ((term_a + term_b) * 7 + 32) / 64;
		break;
	}

	if (!denominator)
		goto error_ber_setting;

	pre_ber_rate = (plp.num_blocks_max * 1000000 + (denominator / 2)) /
		       denominator;
	if (plp.til_type && plp.til_len)
		pre_ber_rate = (pre_ber_rate + (plp.til_len / 2)) / plp.til_len;
	if (!pre_ber_rate)
		goto error_ber_setting;

	post_ber_rate = pre_ber_rate;

	mes_exp = intlog2(pre_ber_rate) >> 24;
	priv->pre_ber_interval =
		((1U << mes_exp) * 1000 + (pre_ber_rate / 2)) /
		pre_ber_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT2_LBER_MES,
			       mes_exp);

	mes_exp = intlog2(post_ber_rate) >> 24;
	priv->post_ber_interval =
		((1U << mes_exp) * 1000 + (post_ber_rate / 2)) /
		post_ber_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT2_BBER_MES,
			       mes_exp);

	ret = cxd2880_tnrdmd_dvbt2_mon_bbheader(&priv->tnrdmd,
						CXD2880_DVBT2_PLP_DATA,
						&bbheader);
	if (ret) {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"bb header error %d\n", ret);
		goto error_ucblock_setting;
	}

	if (plp.fec >= ARRAY_SIZE(kbch_tbl) ||
	    plp.plp_cr >= ARRAY_SIZE(kbch_tbl[0]))
		goto error_ucblock_setting;

	if (bbheader.plp_mode == CXD2880_DVBT2_PLP_MODE_NM) {
		if (!bbheader.issy_indicator) {
			ucblock_rate =
				(pre_ber_rate * kbch_tbl[plp.fec][plp.plp_cr] +
				752) / 1504;
		} else {
			ucblock_rate =
				(pre_ber_rate * kbch_tbl[plp.fec][plp.plp_cr] +
				764) / 1528;
		}
	} else if (bbheader.plp_mode == CXD2880_DVBT2_PLP_MODE_HEM) {
		ucblock_rate =
			(pre_ber_rate * kbch_tbl[plp.fec][plp.plp_cr] + 748) /
			1496;
	} else {
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"plp mode is not Normal or HEM\n");
		goto error_ucblock_setting;
	}

	if (!ucblock_rate)
		goto error_ucblock_setting;

	mes_exp = intlog2(ucblock_rate) >> 24;
	priv->ucblock_interval =
		((1U << mes_exp) * 1000 + (ucblock_rate / 2)) /
		ucblock_rate;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT2_PER_MES,
			       mes_exp);

	return 0;

error_ber_setting:
	priv->pre_ber_interval = 1000;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
				     CXD2880_TNRDMD_CFG_DVBT2_LBER_MES, 0);

	priv->post_ber_interval = 1000;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT2_BBER_MES, 0);

error_ucblock_setting:
	priv->ucblock_interval = 1000;
	cxd2880_tnrdmd_set_cfg(&priv->tnrdmd,
			       CXD2880_TNRDMD_CFG_DVBT2_PER_MES, 8);

	return 0;
}

static int cxd2880_dvbt_tune(struct cxd2880_tnrdmd *tnr_dmd,
			     struct cxd2880_dvbt_tune_param
			     *tune_param)
{
	int ret;

	if (!tnr_dmd || !tune_param)
		return -EINVAL;

	if (tnr_dmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnr_dmd->state != CXD2880_TNRDMD_STATE_SLEEP &&
	    tnr_dmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	atomic_set(&tnr_dmd->cancel, 0);

	if (tune_param->bandwidth != CXD2880_DTV_BW_5_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_6_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_7_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_8_MHZ) {
		return -ENOTTY;
	}

	ret = cxd2880_tnrdmd_dvbt_tune1(tnr_dmd, tune_param);
	if (ret)
		return ret;

	usleep_range(CXD2880_TNRDMD_WAIT_AGC_STABLE * 10000,
		     CXD2880_TNRDMD_WAIT_AGC_STABLE * 10000 + 1000);

	return cxd2880_tnrdmd_dvbt_tune2(tnr_dmd, tune_param);
}

static int cxd2880_dvbt2_tune(struct cxd2880_tnrdmd *tnr_dmd,
			      struct cxd2880_dvbt2_tune_param
			      *tune_param)
{
	int ret;

	if (!tnr_dmd || !tune_param)
		return -EINVAL;

	if (tnr_dmd->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;

	if (tnr_dmd->state != CXD2880_TNRDMD_STATE_SLEEP &&
	    tnr_dmd->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;

	atomic_set(&tnr_dmd->cancel, 0);

	if (tune_param->bandwidth != CXD2880_DTV_BW_1_7_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_5_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_6_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_7_MHZ &&
	    tune_param->bandwidth != CXD2880_DTV_BW_8_MHZ) {
		return -ENOTTY;
	}

	if (tune_param->profile != CXD2880_DVBT2_PROFILE_BASE &&
	    tune_param->profile != CXD2880_DVBT2_PROFILE_LITE)
		return -EINVAL;

	ret = cxd2880_tnrdmd_dvbt2_tune1(tnr_dmd, tune_param);
	if (ret)
		return ret;

	usleep_range(CXD2880_TNRDMD_WAIT_AGC_STABLE * 10000,
		     CXD2880_TNRDMD_WAIT_AGC_STABLE * 10000 + 1000);

	return cxd2880_tnrdmd_dvbt2_tune2(tnr_dmd, tune_param);
}

static int cxd2880_set_frontend(struct dvb_frontend *fe)
{
	int ret;
	struct dtv_frontend_properties *c;
	struct cxd2880_priv *priv;
	enum cxd2880_dtv_bandwidth bw = CXD2880_DTV_BW_1_7_MHZ;
	enum cxd2880_dtv_sys sys;

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;

	c->pre_bit_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->pre_bit_error.stat[0].uvalue = 0;
	c->pre_bit_error.len = 1;
	c->pre_bit_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->pre_bit_count.stat[0].uvalue = 0;
	c->pre_bit_count.len = 1;
	c->post_bit_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->post_bit_error.stat[0].uvalue = 0;
	c->post_bit_error.len = 1;
	c->post_bit_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->post_bit_count.stat[0].uvalue = 0;
	c->post_bit_count.len = 1;
	c->block_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->block_error.stat[0].uvalue = 0;
	c->block_error.len = 1;
	c->block_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
	c->block_count.stat[0].uvalue = 0;
	c->block_count.len = 1;

	switch (c->bandwidth_hz) {
	case 1712000:
		bw = CXD2880_DTV_BW_1_7_MHZ;
		break;
	case 5000000:
		bw = CXD2880_DTV_BW_5_MHZ;
		break;
	case 6000000:
		bw = CXD2880_DTV_BW_6_MHZ;
		break;
	case 7000000:
		bw = CXD2880_DTV_BW_7_MHZ;
		break;
	case 8000000:
		bw = CXD2880_DTV_BW_8_MHZ;
		break;
	default:
		return -EINVAL;
	}

	priv->s = 0;

	cxd2880_op_log(tune_log, &priv->spi->dev,
		"sys:%d freq:%u bw:%d\n",
		c->delivery_system, c->frequency, bw);
	if (c->delivery_system == SYS_DVBT) {
		sys = CXD2880_DTV_SYS_DVBT;
	} else if (c->delivery_system == SYS_DVBT2) {
		sys = CXD2880_DTV_SYS_DVBT2;
	} else {
		pr_err("invalid system\n");
		return -EINVAL;
	}

	/*
	 * Status readers stop queueing on spi_mutex from here: the tune keeps
	 * it for the AGC settling time. set_frontend runs only in the frontend
	 * thread, so it is the only writer of priv->tune.
	 */
	write_seqlock(&priv->tune_lock);
	cxd2880_tune_begin(&priv->tune, priv->tnrdmd.state, sys,
			   c->frequency / 1000, bw);
	write_sequnlock(&priv->tune_lock);

	mutex_lock(priv->spi_mutex);
	cxd2880_sysfs_tuning(priv, true);
	if (sys == CXD2880_DTV_SYS_DVBT) {
		priv->tnrdmd.sys = CXD2880_DTV_SYS_DVBT;
		priv->dvbt_tune_param.center_freq_khz = c->frequency / 1000;
		priv->dvbt_tune_param.bandwidth = bw;
		priv->dvbt_tune_param.profile = CXD2880_DVBT_PROFILE_HP;
		ret = cxd2880_dvbt_tune(&priv->tnrdmd,
					&priv->dvbt_tune_param);
	} else {
		priv->tnrdmd.sys = CXD2880_DTV_SYS_DVBT2;
		priv->dvbt2_tune_param.center_freq_khz = c->frequency / 1000;
		priv->dvbt2_tune_param.bandwidth = bw;
		priv->dvbt2_tune_param.data_plp_id = (u16)c->stream_id;
		priv->dvbt2_tune_param.profile = CXD2880_DVBT2_PROFILE_BASE;
		ret = cxd2880_dvbt2_tune(&priv->tnrdmd,
					 &priv->dvbt2_tune_param);
	}
	cxd2880_sysfs_tuning(priv, false);
	mutex_unlock(priv->spi_mutex);

	write_seqlock(&priv->tune_lock);
	cxd2880_tune_end(&priv->tune);
	write_sequnlock(&priv->tune_lock);

	if (ret)
		dev_err(&priv->spi->dev,
			"tune failed %d, sys:%d freq:%u bw:%d\n",
			ret, c->delivery_system, c->frequency, bw);
	else
		cxd2880_op_log(tune_log, &priv->spi->dev,
			"tune result %d\n", ret);

	return ret;
}

static int cxd2880_get_stats(struct dvb_frontend *fe,
			     enum fe_status status)
{
	struct cxd2880_priv *priv = NULL;
	struct dtv_frontend_properties *c = NULL;
	u32 pre_bit_err = 0, pre_bit_count = 0;
	u32 post_bit_err = 0, post_bit_count = 0;
	u32 block_err = 0, block_count = 0;
	int ret;

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;

	if (!(status & FE_HAS_LOCK) || !(status & FE_HAS_CARRIER)) {
		c->pre_bit_error.len = 1;
		c->pre_bit_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		c->pre_bit_count.len = 1;
		c->pre_bit_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		c->post_bit_error.len = 1;
		c->post_bit_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		c->post_bit_count.len = 1;
		c->post_bit_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		c->block_error.len = 1;
		c->block_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		c->block_count.len = 1;
		c->block_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;

		return 0;
	}

	if (time_after(jiffies, priv->pre_ber_update)) {
		priv->pre_ber_update =
			 jiffies + msecs_to_jiffies(priv->pre_ber_interval);
		if (c->delivery_system == SYS_DVBT) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_pre_bit_err_t(&priv->tnrdmd,
						    &pre_bit_err,
						    &pre_bit_count);
			mutex_unlock(priv->spi_mutex);
		} else if (c->delivery_system == SYS_DVBT2) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_pre_bit_err_t2(&priv->tnrdmd,
						     &pre_bit_err,
						     &pre_bit_count);
			mutex_unlock(priv->spi_mutex);
		} else {
			return -EINVAL;
		}

		if (!ret) {
			c->pre_bit_error.len = 1;
			c->pre_bit_error.stat[0].scale = FE_SCALE_COUNTER;
			c->pre_bit_error.stat[0].uvalue += pre_bit_err;
			c->pre_bit_count.len = 1;
			c->pre_bit_count.stat[0].scale = FE_SCALE_COUNTER;
			c->pre_bit_count.stat[0].uvalue += pre_bit_count;
		} else {
			c->pre_bit_error.len = 1;
			c->pre_bit_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
			c->pre_bit_count.len = 1;
			c->pre_bit_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
			pr_debug("pre_bit_error_t failed %d\n", ret);
		}
	}

	if (time_after(jiffies, priv->post_ber_update)) {
		priv->post_ber_update =
			jiffies + msecs_to_jiffies(priv->post_ber_interval);
		if (c->delivery_system == SYS_DVBT) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_post_bit_err_t(&priv->tnrdmd,
						     &post_bit_err,
						     &post_bit_count);
			mutex_unlock(priv->spi_mutex);
		} else if (c->delivery_system == SYS_DVBT2) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_post_bit_err_t2(&priv->tnrdmd,
						      &post_bit_err,
						      &post_bit_count);
			mutex_unlock(priv->spi_mutex);
		} else {
			return -EINVAL;
		}

		if (!ret) {
			c->post_bit_error.len = 1;
			c->post_bit_error.stat[0].scale = FE_SCALE_COUNTER;
			c->post_bit_error.stat[0].uvalue += post_bit_err;
			c->post_bit_count.len = 1;
			c->post_bit_count.stat[0].scale = FE_SCALE_COUNTER;
			c->post_bit_count.stat[0].uvalue += post_bit_count;
		} else {
			c->post_bit_error.len = 1;
			c->post_bit_error.stat[0].scale =
							FE_SCALE_NOT_AVAILABLE;
			c->post_bit_count.len = 1;
			c->post_bit_count.stat[0].scale =
							FE_SCALE_NOT_AVAILABLE;
			pr_debug("post_bit_err_t %d\n", ret);
		}
	}

	if (time_after(jiffies, priv->ucblock_update)) {
		priv->ucblock_update =
			jiffies + msecs_to_jiffies(priv->ucblock_interval);
		if (c->delivery_system == SYS_DVBT) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_read_block_err_t(&priv->tnrdmd,
						       &block_err,
						       &block_count);
			mutex_unlock(priv->spi_mutex);
		} else if (c->delivery_system == SYS_DVBT2) {
			mutex_lock(priv->spi_mutex);
			ret = cxd2880_read_block_err_t2(&priv->tnrdmd,
							&block_err,
							&block_count);
			mutex_unlock(priv->spi_mutex);
		} else {
			return -EINVAL;
		}
		if (!ret) {
			c->block_error.len = 1;
			c->block_error.stat[0].scale = FE_SCALE_COUNTER;
			c->block_error.stat[0].uvalue += block_err;
			c->block_count.len = 1;
			c->block_count.stat[0].scale = FE_SCALE_COUNTER;
			c->block_count.stat[0].uvalue += block_count;
		} else {
			c->block_error.len = 1;
			c->block_error.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
			c->block_count.len = 1;
			c->block_count.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
			pr_debug("read_block_err_t  %d\n", ret);
		}
	}

	return 0;
}

static int cxd2880_check_l1post_plp(struct dvb_frontend *fe)
{
	u8 valid = 0;
	u8 plp_not_found;
	int ret;
	struct cxd2880_priv *priv = NULL;

	if (!fe) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;

	ret = cxd2880_tnrdmd_dvbt2_check_l1post_valid(&priv->tnrdmd,
						      &valid);
	if (ret)
		return ret;

	if (!valid)
		return -EAGAIN;

	ret = cxd2880_tnrdmd_dvbt2_mon_data_plp_error(&priv->tnrdmd,
						      &plp_not_found);
	if (ret)
		return ret;

	if (plp_not_found) {
		priv->dvbt2_tune_param.tune_info =
			CXD2880_TNRDMD_DVBT2_TUNE_INFO_INVALID_PLP_ID;
	} else {
		priv->dvbt2_tune_param.tune_info =
			CXD2880_TNRDMD_DVBT2_TUNE_INFO_OK;
	}

	return 0;
}

static int cxd2880_read_status(struct dvb_frontend *fe,
			       enum fe_status *status)
{
	int ret;
	u8 sync = 0;
	u8 lock = 0;
	u8 unlock = 0;
	struct cxd2880_priv *priv = NULL;
	struct dtv_frontend_properties *c = NULL;

	if (!fe || !status) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;
	c = &fe->dtv_property_cache;
	*status = 0;

	/*
	 * No lock while tuning. set_frontend has already reset the error
	 * counters to FE_SCALE_NOT_AVAILABLE, so get_stats has nothing to do.
	 * Defensive: unreachable during a dvb-core tune (see cxd2880_tuning).
	 */
	if (cxd2880_tuning(priv))
		return 0;

	if (priv->tnrdmd.state == CXD2880_TNRDMD_STATE_ACTIVE) {
		mutex_lock(priv->spi_mutex);
		if (cxd2880_fe_tune_pending(c->delivery_system,
					    priv->tnrdmd.sys)) {
			cxd2880_op_log(tune_log, &priv->spi->dev,
				"sys:%d waits for its tune, tuned to %d\n",
				c->delivery_system, priv->tnrdmd.sys);
			mutex_unlock(priv->spi_mutex);
			goto stats;
		}
		if (c->delivery_system == SYS_DVBT) {
			ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(&priv->tnrdmd,
								&sync,
								&lock,
								&unlock);
		} else if (c->delivery_system == SYS_DVBT2) {
			ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(&priv->tnrdmd,
								 &sync,
								 &lock,
								 &unlock);
		} else {
			pr_err("invalid system");
			mutex_unlock(priv->spi_mutex);
			return -EINVAL;
		}

		if (!ret &&
		    cxd2880_sysfs_should_refresh(ktime_to_ms(ktime_get()),
						 &priv->sysfs_last_ms))
			cxd2880_sysfs_refresh(priv, c, sync, lock, unlock);
		mutex_unlock(priv->spi_mutex);
		if (ret) {
			dev_err(&priv->spi->dev,
				"sync state read failed %d, sys = %d\n",
				ret, priv->tnrdmd.sys);
			return  ret;
		}

		*status = cxd2880_fe_status(sync, lock);
	}

	pr_debug("status %d\n", *status);

	if (priv->s == 0 && (*status & FE_HAS_LOCK) &&
	    (*status & FE_HAS_CARRIER)) {
		mutex_lock(priv->spi_mutex);
		if (c->delivery_system == SYS_DVBT) {
			ret = cxd2880_set_ber_per_period_t(fe);
			priv->s = *status;
		} else if (c->delivery_system == SYS_DVBT2) {
			ret = cxd2880_check_l1post_plp(fe);
			if (!ret) {
				ret = cxd2880_set_ber_per_period_t2(fe);
				priv->s = *status;
			}
		} else {
			pr_err("invalid system\n");
			mutex_unlock(priv->spi_mutex);
			return -EINVAL;
		}
		mutex_unlock(priv->spi_mutex);
	}

stats:
	cxd2880_get_stats(fe, *status);
	return  0;
}

static int cxd2880_tune(struct dvb_frontend *fe,
			bool retune,
			unsigned int mode_flags,
			unsigned int *delay,
			enum fe_status *status)
{
	int ret;

	if (!fe || !delay || !status) {
		pr_err("invalid arg.");
		return -EINVAL;
	}

	if (retune) {
		ret = cxd2880_set_frontend(fe);
		if (ret) {
			pr_err("cxd2880_set_frontend failed %d\n", ret);
			return ret;
		}
	}

	*delay = HZ / 5;

	return cxd2880_read_status(fe, status);
}

static int cxd2880_get_frontend_t(struct dvb_frontend *fe,
				  struct dtv_frontend_properties *c)
{
	int ret;
	struct cxd2880_priv *priv = NULL;
	enum cxd2880_dvbt_mode mode = CXD2880_DVBT_MODE_2K;
	enum cxd2880_dvbt_guard guard = CXD2880_DVBT_GUARD_1_32;
	struct cxd2880_dvbt_tpsinfo tps;
	enum cxd2880_tnrdmd_spectrum_sense sense;
	u16 snr = 0;
	int strength = 0;

	if (!fe || !c) {
		pr_err("invalid arg\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt_mon_mode_guard(&priv->tnrdmd,
						 &mode, &guard);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (mode) {
		case CXD2880_DVBT_MODE_2K:
			c->transmission_mode = TRANSMISSION_MODE_2K;
			break;
		case CXD2880_DVBT_MODE_8K:
			c->transmission_mode = TRANSMISSION_MODE_8K;
			break;
		default:
			c->transmission_mode = TRANSMISSION_MODE_2K;
			pr_debug("transmission mode is invalid %d\n", mode);
			break;
		}
		switch (guard) {
		case CXD2880_DVBT_GUARD_1_32:
			c->guard_interval = GUARD_INTERVAL_1_32;
			break;
		case CXD2880_DVBT_GUARD_1_16:
			c->guard_interval = GUARD_INTERVAL_1_16;
			break;
		case CXD2880_DVBT_GUARD_1_8:
			c->guard_interval = GUARD_INTERVAL_1_8;
			break;
		case CXD2880_DVBT_GUARD_1_4:
			c->guard_interval = GUARD_INTERVAL_1_4;
			break;
		default:
			c->guard_interval = GUARD_INTERVAL_1_32;
			pr_debug("guard interval is invalid %d\n",
				 guard);
			break;
		}
	} else {
		c->transmission_mode = TRANSMISSION_MODE_2K;
		c->guard_interval = GUARD_INTERVAL_1_32;
		pr_debug("ModeGuard err %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt_mon_tps_info(&priv->tnrdmd, &tps);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (tps.hierarchy) {
		case CXD2880_DVBT_HIERARCHY_NON:
			c->hierarchy = HIERARCHY_NONE;
			break;
		case CXD2880_DVBT_HIERARCHY_1:
			c->hierarchy = HIERARCHY_1;
			break;
		case CXD2880_DVBT_HIERARCHY_2:
			c->hierarchy = HIERARCHY_2;
			break;
		case CXD2880_DVBT_HIERARCHY_4:
			c->hierarchy = HIERARCHY_4;
			break;
		default:
			c->hierarchy = HIERARCHY_NONE;
			pr_debug("TPSInfo hierarchy is invalid %d\n",
				 tps.hierarchy);
			break;
		}

		switch (tps.rate_hp) {
		case CXD2880_DVBT_CODERATE_1_2:
			c->code_rate_HP = FEC_1_2;
			break;
		case CXD2880_DVBT_CODERATE_2_3:
			c->code_rate_HP = FEC_2_3;
			break;
		case CXD2880_DVBT_CODERATE_3_4:
			c->code_rate_HP = FEC_3_4;
			break;
		case CXD2880_DVBT_CODERATE_5_6:
			c->code_rate_HP = FEC_5_6;
			break;
		case CXD2880_DVBT_CODERATE_7_8:
			c->code_rate_HP = FEC_7_8;
			break;
		default:
			c->code_rate_HP = FEC_NONE;
			pr_debug("TPSInfo rateHP is invalid %d\n",
				 tps.rate_hp);
			break;
		}
		switch (tps.rate_lp) {
		case CXD2880_DVBT_CODERATE_1_2:
			c->code_rate_LP = FEC_1_2;
			break;
		case CXD2880_DVBT_CODERATE_2_3:
			c->code_rate_LP = FEC_2_3;
			break;
		case CXD2880_DVBT_CODERATE_3_4:
			c->code_rate_LP = FEC_3_4;
			break;
		case CXD2880_DVBT_CODERATE_5_6:
			c->code_rate_LP = FEC_5_6;
			break;
		case CXD2880_DVBT_CODERATE_7_8:
			c->code_rate_LP = FEC_7_8;
			break;
		default:
			c->code_rate_LP = FEC_NONE;
			pr_debug("TPSInfo rateLP is invalid %d\n",
				 tps.rate_lp);
			break;
		}
		switch (tps.constellation) {
		case CXD2880_DVBT_CONSTELLATION_QPSK:
			c->modulation = QPSK;
			break;
		case CXD2880_DVBT_CONSTELLATION_16QAM:
			c->modulation = QAM_16;
			break;
		case CXD2880_DVBT_CONSTELLATION_64QAM:
			c->modulation = QAM_64;
			break;
		default:
			c->modulation = QPSK;
			pr_debug("TPSInfo constellation is invalid %d\n",
				 tps.constellation);
			break;
		}
	} else {
		c->hierarchy = HIERARCHY_NONE;
		c->code_rate_HP = FEC_NONE;
		c->code_rate_LP = FEC_NONE;
		c->modulation = QPSK;
		pr_debug("TPS info err %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt_mon_spectrum_sense(&priv->tnrdmd, &sense);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (sense) {
		case CXD2880_TNRDMD_SPECTRUM_NORMAL:
			c->inversion = INVERSION_OFF;
			break;
		case CXD2880_TNRDMD_SPECTRUM_INV:
			c->inversion = INVERSION_ON;
			break;
		default:
			c->inversion = INVERSION_OFF;
			pr_debug("spectrum sense is invalid %d\n", sense);
			break;
		}
	} else {
		c->inversion = INVERSION_OFF;
		pr_debug("spectrum_sense %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_mon_rf_lvl(&priv->tnrdmd, &strength);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		c->strength.len = 1;
		c->strength.stat[0].scale = FE_SCALE_DECIBEL;
		c->strength.stat[0].svalue = strength;
	} else {
		c->strength.len = 1;
		c->strength.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		pr_debug("mon_rf_lvl %d\n", ret);
	}

	ret = cxd2880_read_snr(fe, &snr);
	if (!ret) {
		c->cnr.len = 1;
		c->cnr.stat[0].scale = FE_SCALE_DECIBEL;
		c->cnr.stat[0].svalue = snr;
	} else {
		c->cnr.len = 1;
		c->cnr.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		pr_debug("read_snr %d\n", ret);
	}

	return 0;
}

static int cxd2880_get_frontend_t2(struct dvb_frontend *fe,
				   struct dtv_frontend_properties *c)
{
	int ret;
	struct cxd2880_priv *priv = NULL;
	struct cxd2880_dvbt2_l1pre l1pre;
	enum cxd2880_dvbt2_plp_code_rate coderate;
	enum cxd2880_dvbt2_plp_constell qam;
	enum cxd2880_tnrdmd_spectrum_sense sense;
	u16 snr = 0;
	int strength = 0;

	if (!fe || !c) {
		pr_err("invalid arg.\n");
		return -EINVAL;
	}

	priv = fe->demodulator_priv;

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt2_mon_l1_pre(&priv->tnrdmd, &l1pre);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (l1pre.fft_mode) {
		case CXD2880_DVBT2_M2K:
			c->transmission_mode = TRANSMISSION_MODE_2K;
			break;
		case CXD2880_DVBT2_M8K:
			c->transmission_mode = TRANSMISSION_MODE_8K;
			break;
		case CXD2880_DVBT2_M4K:
			c->transmission_mode = TRANSMISSION_MODE_4K;
			break;
		case CXD2880_DVBT2_M1K:
			c->transmission_mode = TRANSMISSION_MODE_1K;
			break;
		case CXD2880_DVBT2_M16K:
			c->transmission_mode = TRANSMISSION_MODE_16K;
			break;
		case CXD2880_DVBT2_M32K:
			c->transmission_mode = TRANSMISSION_MODE_32K;
			break;
		default:
			c->transmission_mode = TRANSMISSION_MODE_2K;
			pr_debug("L1Pre fft_mode is invalid %d\n",
				 l1pre.fft_mode);
			break;
		}
		switch (l1pre.gi) {
		case CXD2880_DVBT2_G1_32:
			c->guard_interval = GUARD_INTERVAL_1_32;
			break;
		case CXD2880_DVBT2_G1_16:
			c->guard_interval = GUARD_INTERVAL_1_16;
			break;
		case CXD2880_DVBT2_G1_8:
			c->guard_interval = GUARD_INTERVAL_1_8;
			break;
		case CXD2880_DVBT2_G1_4:
			c->guard_interval = GUARD_INTERVAL_1_4;
			break;
		case CXD2880_DVBT2_G1_128:
			c->guard_interval = GUARD_INTERVAL_1_128;
			break;
		case CXD2880_DVBT2_G19_128:
			c->guard_interval = GUARD_INTERVAL_19_128;
			break;
		case CXD2880_DVBT2_G19_256:
			c->guard_interval = GUARD_INTERVAL_19_256;
			break;
		default:
			c->guard_interval = GUARD_INTERVAL_1_32;
			pr_debug("L1Pre guard interval is invalid %d\n",
				 l1pre.gi);
			break;
		}
	} else {
		c->transmission_mode = TRANSMISSION_MODE_2K;
		c->guard_interval = GUARD_INTERVAL_1_32;
		pr_debug("L1Pre err %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt2_mon_code_rate(&priv->tnrdmd,
						 CXD2880_DVBT2_PLP_DATA,
						 &coderate);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (coderate) {
		case CXD2880_DVBT2_R1_2:
			c->fec_inner = FEC_1_2;
			break;
		case CXD2880_DVBT2_R3_5:
			c->fec_inner = FEC_3_5;
			break;
		case CXD2880_DVBT2_R2_3:
			c->fec_inner = FEC_2_3;
			break;
		case CXD2880_DVBT2_R3_4:
			c->fec_inner = FEC_3_4;
			break;
		case CXD2880_DVBT2_R4_5:
			c->fec_inner = FEC_4_5;
			break;
		case CXD2880_DVBT2_R5_6:
			c->fec_inner = FEC_5_6;
			break;
		default:
			c->fec_inner = FEC_NONE;
			pr_debug("CodeRate is invalid %d\n", coderate);
			break;
		}
	} else {
		c->fec_inner = FEC_NONE;
		pr_debug("CodeRate %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt2_mon_qam(&priv->tnrdmd,
					   CXD2880_DVBT2_PLP_DATA,
					   &qam);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (qam) {
		case CXD2880_DVBT2_QPSK:
			c->modulation = QPSK;
			break;
		case CXD2880_DVBT2_QAM16:
			c->modulation = QAM_16;
			break;
		case CXD2880_DVBT2_QAM64:
			c->modulation = QAM_64;
			break;
		case CXD2880_DVBT2_QAM256:
			c->modulation = QAM_256;
			break;
		default:
			c->modulation = QPSK;
			pr_debug("QAM is invalid %d\n", qam);
			break;
		}
	} else {
		c->modulation = QPSK;
		pr_debug("QAM %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(&priv->tnrdmd, &sense);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		switch (sense) {
		case CXD2880_TNRDMD_SPECTRUM_NORMAL:
			c->inversion = INVERSION_OFF;
			break;
		case CXD2880_TNRDMD_SPECTRUM_INV:
			c->inversion = INVERSION_ON;
			break;
		default:
			c->inversion = INVERSION_OFF;
			pr_debug("spectrum sense is invalid %d\n", sense);
			break;
		}
	} else {
		c->inversion = INVERSION_OFF;
		pr_debug("SpectrumSense %d\n", ret);
	}

	mutex_lock(priv->spi_mutex);
	ret = cxd2880_tnrdmd_mon_rf_lvl(&priv->tnrdmd, &strength);
	mutex_unlock(priv->spi_mutex);
	if (!ret) {
		c->strength.len = 1;
		c->strength.stat[0].scale = FE_SCALE_DECIBEL;
		c->strength.stat[0].svalue = strength;
	} else {
		c->strength.len = 1;
		c->strength.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		pr_debug("mon_rf_lvl %d\n", ret);
	}

	ret = cxd2880_read_snr(fe, &snr);
	if (!ret) {
		c->cnr.len = 1;
		c->cnr.stat[0].scale = FE_SCALE_DECIBEL;
		c->cnr.stat[0].svalue = snr;
	} else {
		c->cnr.len = 1;
		c->cnr.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		pr_debug("read_snr %d\n", ret);
	}

	return 0;
}

static int cxd2880_get_frontend(struct dvb_frontend *fe,
				struct dtv_frontend_properties *props)
{
	enum fe_status status;
	int ret;

	if (!fe || !props) {
		pr_err("invalid arg.");
		return -EINVAL;
	}

	/*
	 * While tuning there is nothing to read: keep the requested
	 * parameters, and say the signal measures are not available. Leaving
	 * len at 0 would make Tvheadend fall back to the legacy ioctls.
	 * Defensive: unreachable during a dvb-core tune (see cxd2880_tuning).
	 */
	if (cxd2880_tuning(fe->demodulator_priv)) {
		props->strength.len = 1;
		props->strength.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		props->cnr.len = 1;
		props->cnr.stat[0].scale = FE_SCALE_NOT_AVAILABLE;
		return 0;
	}

	/*
	 * The cumulative pre/post/block counters are refreshed in
	 * read_status(). DVBv5 clients that only issue FE_GET_PROPERTY
	 * (dvbv5-zap, NeumoDVB) never call FE_READ_STATUS, so their
	 * DTV_STAT_*_ERROR counters would stay NOT_AVAILABLE; the per-window
	 * reads below stay rate limited by the *_ber_interval fields.
	 */
	cxd2880_read_status(fe, &status);

	pr_debug("system=%d\n", fe->dtv_property_cache.delivery_system);
	switch (fe->dtv_property_cache.delivery_system) {
	case SYS_DVBT:
		ret = cxd2880_get_frontend_t(fe, props);
		break;
	case SYS_DVBT2:
		ret = cxd2880_get_frontend_t2(fe, props);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	return ret;
}

static enum dvbfe_algo cxd2880_get_frontend_algo(struct dvb_frontend *fe)
{
	return DVBFE_ALGO_HW;
}

static struct dvb_frontend_ops cxd2880_dvbt_t2_ops = {
	.info = {
		.name = "Sony CXD2880",
		.frequency_min_hz = 174 * MHz,
		.frequency_max_hz = 862 * MHz,
		.frequency_stepsize_hz = 1 * kHz,
		.caps = FE_CAN_INVERSION_AUTO |
				FE_CAN_FEC_1_2 |
				FE_CAN_FEC_2_3 |
				FE_CAN_FEC_3_4 |
				FE_CAN_FEC_4_5 |
				FE_CAN_FEC_5_6	|
				FE_CAN_FEC_7_8	|
				FE_CAN_FEC_AUTO |
				FE_CAN_QPSK |
				FE_CAN_QAM_16 |
				FE_CAN_QAM_32 |
				FE_CAN_QAM_64 |
				FE_CAN_QAM_128 |
				FE_CAN_QAM_256 |
				FE_CAN_QAM_AUTO |
				FE_CAN_TRANSMISSION_MODE_AUTO |
				FE_CAN_GUARD_INTERVAL_AUTO |
				FE_CAN_2G_MODULATION |
				FE_CAN_RECOVER |
				FE_CAN_MUTE_TS,
	},
	.delsys = { SYS_DVBT, SYS_DVBT2 },

	.release = cxd2880_release,
	.init = cxd2880_init,
	.sleep = cxd2880_sleep,
	.tune = cxd2880_tune,
	.set_frontend = cxd2880_set_frontend,
	.get_frontend = cxd2880_get_frontend,
	.read_status = cxd2880_read_status,
	.read_ber = cxd2880_read_ber,
	.read_signal_strength = cxd2880_read_signal_strength,
	.read_snr = cxd2880_read_snr,
	.read_ucblocks = cxd2880_read_ucblocks,
	.get_frontend_algo = cxd2880_get_frontend_algo,
};

#ifdef CONFIG_DEBUG_FS
/*
 * debugfs: /sys/kernel/debug/cxd2880/<spi device>/
 *   chip_id  rereads SYS bank 0x00 register 0xfd
 */
static struct dentry *cxd2880_dbg_root;

static int cxd2880_dbg_chip_id_show(struct seq_file *m, void *v)
{
	struct cxd2880_priv *priv = m->private;
	char line[CXD2880_DBG_CHIP_ID_LINE + 1];
	u8 data = 0;
	int ret;

	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_SYS,
				    0x00, 0x00);
	if (!ret)
		ret = priv->regio.read_regs(&priv->regio, CXD2880_IO_TGT_SYS,
					    0xfd, &data, 1);
	mutex_unlock(priv->spi_mutex);
	if (ret) {
		seq_printf(m, "raw=na err=%d valid=0\n", ret);
		return 0;
	}

	cxd2880_dbg_chip_id_format(line, sizeof(line), data);
	seq_puts(m, line);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_chip_id);

struct cxd2880_dbg_regs_context {
	struct cxd2880_priv *priv;
	struct cxd2880_dbg_regs_request request;
};

static int cxd2880_dbg_regs_poke(struct cxd2880_priv *priv,
				 const struct cxd2880_dbg_regs_request *req,
				 const struct cxd2880_dbg_regs_poke *poke)
{
	int ret;

	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, req->tgt, 0x00, req->bank);
	if (!ret)
		ret = priv->regio.write_regs(&priv->regio, req->tgt, req->addr,
					     poke->data, poke->len);
	mutex_unlock(priv->spi_mutex);

	return ret;
}

static int cxd2880_dbg_regs_show(struct seq_file *m, void *v)
{
	struct cxd2880_dbg_regs_context *ctx = m->private;
	const struct cxd2880_dbg_regs_request *req = &ctx->request;
	struct cxd2880_priv *priv = ctx->priv;
	u8 buf[CXD2880_REG_BANK_SIZE];
	unsigned int i, n;
	int ret;

	/* seq_read() and seq_lseek() hold m->lock while calling show. */
	if (!req->len)
		return 0;
	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, req->tgt, 0x00, req->bank);
	if (!ret)
		ret = priv->regio.read_regs(&priv->regio, req->tgt, req->addr,
					    buf, req->len);
	mutex_unlock(priv->spi_mutex);
	if (ret) {
		seq_printf(m, "err=%d\n", ret);
		return 0;
	}

	for (i = 0; i < req->len; i += CXD2880_REG_LINE_SIZE) {
		char line[CXD2880_REG_LINE_SIZE * 3 + 1];

		n = req->len - i;
		if (n > CXD2880_REG_LINE_SIZE)
			n = CXD2880_REG_LINE_SIZE;
		if (cxd2880_dbg_regs_format(line, sizeof(line), buf + i, n) < 0) {
			seq_printf(m, "err=%d\n", -EINVAL);
			break;
		}
		seq_puts(m, line);
	}

	return 0;
}

static int cxd2880_dbg_regs_open(struct inode *inode, struct file *file)
{
	struct cxd2880_dbg_regs_context *ctx;
	int ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;
	ctx->priv = inode->i_private;

	ret = single_open(file, cxd2880_dbg_regs_show, ctx);
	if (ret)
		kfree(ctx);
	return ret;
}

static ssize_t cxd2880_dbg_regs_write(struct file *file,
				      const char __user *ubuf,
				      size_t count, loff_t *ppos)
{
	struct seq_file *m = file->private_data;
	struct cxd2880_dbg_regs_context *ctx = m->private;
	struct cxd2880_dbg_regs_request req = {};
	struct cxd2880_dbg_regs_poke poke = {};
	char kbuf[128];
	int is_poke;
	int ret;

	if (!count)
		return 0;
	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	if (memchr(kbuf, '\0', count))
		return -EINVAL;
	kbuf[count] = '\0';

	ret = cxd2880_dbg_regs_parse(kbuf, &req, &poke, &is_poke);
	if (ret)
		return ret;

	if (is_poke) {
		ret = cxd2880_dbg_regs_poke(ctx->priv, &req, &poke);
		return ret ?: count;
	}

	if (mutex_lock_interruptible(&m->lock))
		return -EINTR;
	ctx->request = req;
	/* Restart sequential reads and invalidate cached results for pread(). */
	m->read_pos = 0;
	*ppos = 0;
	mutex_unlock(&m->lock);

	return count;
}

static int cxd2880_dbg_regs_release(struct inode *inode, struct file *file)
{
	struct seq_file *m = file->private_data;

	kfree(m->private);
	return single_release(inode, file);
}

static const struct file_operations cxd2880_dbg_regs_fops = {
	.owner = THIS_MODULE,
	.open = cxd2880_dbg_regs_open,
	.read = seq_read,
	.write = cxd2880_dbg_regs_write,
	.llseek = seq_lseek,
	.release = cxd2880_dbg_regs_release,
};

/*
 * status: key=value snapshot read under spi_mutex. Each read costs SPI
 * transactions, so pollers are limited to one read every 200 ms per device.
 */
/* TPS: the multiplex description, read once per lock. */
static void cxd2880_dbg_status_dvbt_tps(struct seq_file *m,
					struct cxd2880_tnrdmd *t)
{
	struct cxd2880_dvbt_tpsinfo tps;
	char buf[320];
	int ret;

	ret = cxd2880_tnrdmd_dvbt_mon_tps_info(t, &tps);
	{
		const struct cxd2880_dbg_field fields[] = {
			{ "tps_constellation", ret, tps.constellation },
			{ "tps_hierarchy", ret, tps.hierarchy },
			{ "tps_rate_hp", ret, tps.rate_hp },
			{ "tps_rate_lp", ret, tps.rate_lp },
			{ "tps_guard", ret, tps.guard },
			{ "tps_mode", ret, tps.mode },
			{ "tps_fnum", ret, tps.fnum },
			{ "tps_length_indicator", ret, tps.length_indicator },
			{ "tps_cell_id", ret, tps.cell_id },
			{ "tps_cell_id_ok", ret, tps.cell_id_ok },
		};

		if (cxd2880_dbg_fields_format(buf, sizeof(buf), fields,
					      ARRAY_SIZE(fields)) > 0)
			seq_puts(m, buf);
	}
}

/* One "key_err" / "key_cnt" pair. */
static void cxd2880_dbg_status_ratio(struct seq_file *m, const char *key,
				     int ret, u32 err, u32 cnt)
{
	char buf[96];

	if (cxd2880_dbg_ratio_format(buf, sizeof(buf), key, ret, err, cnt) > 0)
		seq_puts(m, buf);
}

/* Signal strength and spectrum inversion, both cheap reads. */
static void cxd2880_dbg_status_dvbt_quality(struct seq_file *m,
					    struct cxd2880_tnrdmd *t)
{
	enum cxd2880_tnrdmd_spectrum_sense sense = 0;
	u8 ssi = 0;
	char buf[96];
	int ret_ssi, ret_sense;

	ret_ssi = cxd2880_tnrdmd_dvbt_mon_ssi(t, &ssi);
	ret_sense = cxd2880_tnrdmd_dvbt_mon_spectrum_sense(t, &sense);
	{
		const struct cxd2880_dbg_field fields[] = {
			{ "ssi_pct", ret_ssi, ssi },
			{ "spectrum_inv", ret_sense, sense },
		};

		if (cxd2880_dbg_fields_format(buf, sizeof(buf), fields,
					      ARRAY_SIZE(fields)) > 0)
			seq_puts(m, buf);
	}
}

/*
 * DVB-T2: synchronisation, the shared offsets and counters, and the error
 * counters through the T2 sampling helpers.
 */
/* Echo monitors: a two-byte big-endian word in a DMD bank, selected through
 * register 0x00. See cxd2880_dbg_status.h for the encoding of the delay.
 */
struct cxd2880_dbg_echo_regs {
	u8 delay_bank;
	u8 delay_addr;
	u8 level_bank;
	u8 level_addr;
	u8 spread_bank;
	u8 spread_addr;
	u16 sentinel;
};

static const struct cxd2880_dbg_echo_regs cxd2880_dbg_echo_dvbt = {
	.delay_bank = 0x12,
	.delay_addr = 0x63,
	.level_bank = 0x15,
	.level_addr = 0xd0,
	.spread_bank = 0x10,
	.spread_addr = 0x49,
	.sentinel = 0x1fff,
};

static const struct cxd2880_dbg_echo_regs cxd2880_dbg_echo_dvbt2 = {
	.delay_bank = 0x2b,
	.delay_addr = 0xd8,
	.level_bank = 0x2a,
	.level_addr = 0xd1,
	.sentinel = 0x3fff,
};

static int cxd2880_dbg_echo_read_word(struct cxd2880_tnrdmd *tnrdmd,
				      u8 bank, u8 addr, u16 *word)
{
	u8 rdata[2];
	int ret;

	ret = tnrdmd->io->write_reg(tnrdmd->io, CXD2880_IO_TGT_DMD, 0x00, bank);
	if (ret)
		return ret;

	ret = tnrdmd->io->read_regs(tnrdmd->io, CXD2880_IO_TGT_DMD, addr,
				    rdata, sizeof(rdata));
	if (ret)
		return ret;

	*word = ((u16)rdata[0] << 8) | rdata[1];

	return 0;
}

static void cxd2880_dbg_status_echo(struct seq_file *m,
				    struct cxd2880_tnrdmd *tnrdmd, bool read,
				    const struct cxd2880_dbg_echo_regs *regs)
{
	struct cxd2880_dbg_echo_sample sample = {
		.delay_ret = -ENODATA,
		.level_ret = -ENODATA,
		.spread_ret = -ENODATA,
	};
	bool has_spread = regs->spread_addr != 0;
	char buf[160];

	if (read) {
		sample.delay_ret = cxd2880_dbg_echo_read_word(tnrdmd, regs->delay_bank,
							     regs->delay_addr, &sample.delay);
		sample.level_ret = cxd2880_dbg_echo_read_word(tnrdmd, regs->level_bank,
							     regs->level_addr, &sample.level);
		if (has_spread)
			sample.spread_ret = cxd2880_dbg_echo_read_word(tnrdmd, regs->spread_bank,
								      regs->spread_addr, &sample.spread);
	}

	if (cxd2880_dbg_echo_format(buf, sizeof(buf), &sample, regs->sentinel,
				    has_spread) > 0)
		seq_puts(m, buf);
}

static void cxd2880_dbg_status_l1pre_ids(struct seq_file *m,
					struct cxd2880_tnrdmd *t, bool read)
{
	struct cxd2880_dvbt2_l1pre l1 = { 0 };
	char buf[128];
	int ret = -ENODATA;

	if (read)
		ret = cxd2880_tnrdmd_dvbt2_mon_l1_pre(t, &l1);

	if (cxd2880_dbg_l1pre_ids_format(buf, sizeof(buf), ret, &l1) > 0)
		seq_puts(m, buf);
}

static void cxd2880_dbg_status_dvbt2(struct seq_file *m,
				     struct cxd2880_tnrdmd *t, bool fast)
{
	struct cxd2880_dbg_status_common common;
	struct cxd2880_dbg_field fields[4];
	enum cxd2880_dbg_echo_action echo;
	u8 sync = 0, ts_lock = 0, unlock = 0, ssi = 0;
	u32 err = 0, cnt = 0;
	char line[64], buf[160];
	int ret, val = 0, sync_ret;

	sync_ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(t, &sync, &ts_lock,
						      &unlock);
	ret = cxd2880_dbg_status_ret(sync_ret);
	cxd2880_dbg_kv_format(line, sizeof(line), "sync_state", ret, sync);
	seq_puts(m, line);
	cxd2880_dbg_kv_format(line, sizeof(line), "ts_lock", ret, ts_lock);
	seq_puts(m, line);
	cxd2880_dbg_kv_format(line, sizeof(line), "unlock_detected", ret,
			      unlock);
	seq_puts(m, line);

	if (cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_SSI, fast)) {
		ret = cxd2880_tnrdmd_dvbt2_mon_ssi(t, &ssi);
		cxd2880_dbg_kv_format(line, sizeof(line), "ssi_pct", ret, ssi);
		seq_puts(m, line);
	}

	common.carrier_ret = cxd2880_tnrdmd_dvbt2_mon_carrier_offset(t, &val);
	common.carrier_hz = val;
	common.sampling_ret = cxd2880_tnrdmd_dvbt2_mon_sampling_offset(t, &val);
	common.sampling_ppm = val;
	common.snr_ret = cxd2880_tnrdmd_dvbt2_mon_snr(t, &val);
	common.snr_mdb = val;
	common.pen_ret = cxd2880_tnrdmd_dvbt2_mon_packet_error_number(t, &err);
	common.packet_errors = err;
	cxd2880_dbg_status_fill_common(fields, &common);
	if (cxd2880_dbg_fields_format(buf, sizeof(buf), fields,
				      ARRAY_SIZE(fields)) > 0)
		seq_puts(m, buf);

	echo = cxd2880_dbg_echo_action(fast, sync_ret == 0 && ts_lock);
	if (echo != CXD2880_DBG_ECHO_OMIT) {
		bool read = echo == CXD2880_DBG_ECHO_READ;

		cxd2880_dbg_status_echo(m, t, read, &cxd2880_dbg_echo_dvbt2);
		cxd2880_dbg_status_l1pre_ids(m, t, read);
	}

	ret = cxd2880_pre_bit_err_t2(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "pre_bit", ret, err, cnt);
	ret = cxd2880_post_bit_err_t2(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "post_bit", ret, err, cnt);
	ret = cxd2880_read_block_err_t2(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "block", ret, err, cnt);
}

/*
 * DVB-T channel state: synchronisation, transmission parameters, offsets and
 * SNR. sync_stat() reports -EAGAIN while the demodulator has not locked, with
 * the fields filled: print the reading, do not turn it into "na".
 */
static void cxd2880_dbg_status_dvbt(struct seq_file *m,
				    struct cxd2880_tnrdmd *t, bool fast)
{
	enum cxd2880_dvbt_mode mode;
	enum cxd2880_dvbt_guard guard;
	u8 sync = 0, ts_lock = 0, unlock = 0;
	struct cxd2880_dbg_status_common common;
	struct cxd2880_dbg_field fields[4];
	enum cxd2880_dbg_echo_action echo;
	u32 err = 0, cnt = 0;
	char line[64], buf[160];
	int ret, val = 0, sync_ret;

	sync_ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(t, &sync, &ts_lock,
						     &unlock);
	ret = cxd2880_dbg_status_ret(sync_ret);
	cxd2880_dbg_kv_format(line, sizeof(line), "sync_state", ret, sync);
	seq_puts(m, line);
	cxd2880_dbg_kv_format(line, sizeof(line), "ts_lock", ret, ts_lock);
	seq_puts(m, line);
	cxd2880_dbg_kv_format(line, sizeof(line), "unlock_detected", ret,
			      unlock);
	seq_puts(m, line);

	ret = cxd2880_tnrdmd_dvbt_mon_mode_guard(t, &mode, &guard);
	cxd2880_dbg_kv_format(line, sizeof(line), "mode", ret, mode);
	seq_puts(m, line);
	cxd2880_dbg_kv_format(line, sizeof(line), "guard", ret, guard);
	seq_puts(m, line);

	if (cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_MUX, fast))
		cxd2880_dbg_status_dvbt_tps(m, t);

	if (cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_QUALITY, fast))
		cxd2880_dbg_status_dvbt_quality(m, t);

	common.carrier_ret = cxd2880_tnrdmd_dvbt_mon_carrier_offset(t, &val);
	common.carrier_hz = val;
	common.sampling_ret = cxd2880_tnrdmd_dvbt_mon_sampling_offset(t, &val);
	common.sampling_ppm = val;
	common.snr_ret = cxd2880_tnrdmd_dvbt_mon_snr(t, &val);
	common.snr_mdb = val;
	common.pen_ret = cxd2880_tnrdmd_dvbt_mon_packet_error_number(t, &err);
	common.packet_errors = err;
	cxd2880_dbg_status_fill_common(fields, &common);
	if (cxd2880_dbg_fields_format(buf, sizeof(buf), fields,
				      ARRAY_SIZE(fields)) > 0)
		seq_puts(m, buf);

	echo = cxd2880_dbg_echo_action(fast, sync_ret == 0 && ts_lock);
	if (echo != CXD2880_DBG_ECHO_OMIT)
		cxd2880_dbg_status_echo(m, t, echo == CXD2880_DBG_ECHO_READ,
					&cxd2880_dbg_echo_dvbt);

	ret = cxd2880_pre_bit_err_t(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "pre_bit", ret, err, cnt);
	ret = cxd2880_post_bit_err_t(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "post_bit", ret, err, cnt);
	ret = cxd2880_read_block_err_t(t, &err, &cnt);
	cxd2880_dbg_status_ratio(m, "block", ret, err, cnt);
}

static int cxd2880_dbg_status_emit(struct seq_file *m, void *v, bool fast)
{
	struct cxd2880_priv *priv = m->private;
	struct cxd2880_tnrdmd *t = &priv->tnrdmd;
	struct cxd2880_tune_snap tune;
	char line[64];
	u16 cpu = 0;
	int ret, val = 0;
	s64 wait_ms;

	/*
	 * Rate limit: the slot is claimed under spi_mutex so concurrent
	 * readers cannot both see an expired deadline, and the sleep happens
	 * with the lock released. A tune keeps the mutex for about a second:
	 * then the snapshot says what is being tuned and "tuning=1", without
	 * waiting for it and without the monitors.
	 */
	for (;;) {
		if (cxd2880_tune_peek(priv, &tune)) {
			ret = cxd2880_dbg_tuning_format(line, sizeof(line),
							&tune);
			if (ret < 0)
				return ret;
			seq_puts(m, line);
			return 0;
		}
		if (mutex_lock_interruptible(priv->spi_mutex))
			return -EINTR;
		wait_ms = cxd2880_dbg_status_claim(ktime_to_ms(ktime_get()),
						   &priv->dbg_last_ms,
						   CXD2880_DBG_MIN_INTERVAL_MS);
		if (!wait_ms)
			break;
		mutex_unlock(priv->spi_mutex);
		if (msleep_interruptible(wait_ms))
			return -EINTR;
	}
	seq_printf(m, "state=%d\nsys=%d\nfreq_khz=%u\nbw_mhz=%d\n",
		   t->state, t->sys, t->frequency_khz, t->bandwidth);
	if (t->state == CXD2880_TNRDMD_STATE_ACTIVE) {
		ret = cxd2880_tnrdmd_mon_internal_cpu_status(t, &cpu);
		cxd2880_dbg_kv_format(line, sizeof(line), "cpu_status", ret,
				      cpu);
		seq_puts(m, line);
		ret = cxd2880_tnrdmd_mon_rf_lvl(t, &val);
		cxd2880_dbg_kv_format(line, sizeof(line), "rf_level_mdbm", ret,
				      val);
		seq_puts(m, line);
		if (t->sys == CXD2880_DTV_SYS_DVBT)
			cxd2880_dbg_status_dvbt(m, t, fast);
		else if (t->sys == CXD2880_DTV_SYS_DVBT2)
			cxd2880_dbg_status_dvbt2(m, t, fast);
	}
	mutex_unlock(priv->spi_mutex);

	return 0;
}

static int cxd2880_dbg_status_show(struct seq_file *m, void *v)
{
	return cxd2880_dbg_status_emit(m, v, false);
}

static int cxd2880_dbg_status_fast_show(struct seq_file *m, void *v)
{
	return cxd2880_dbg_status_emit(m, v, true);
}

DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_status);
DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_status_fast);

/*
 * lna_thrs: "<off_on> <on_off>" applies one threshold pair to all 24 entries
 * of the air table, "default" goes back to the SDK values. The table pointer
 * makes every later chip init write it again; the registers are also updated
 * now so the next tune uses them.
 */
static int cxd2880_dbg_lna_show(struct seq_file *m, void *v)
{
	struct cxd2880_priv *priv = m->private;

	if (priv->lna.enabled)
		seq_printf(m, "%u %u\n", priv->lna.tbl.thrs[0].off_on,
			   priv->lna.tbl.thrs[0].on_off);
	else
		seq_puts(m, "default\n");

	return 0;
}

static int cxd2880_dbg_lna_open(struct inode *inode, struct file *file)
{
	return single_open(file, cxd2880_dbg_lna_show, inode->i_private);
}

static ssize_t cxd2880_dbg_lna_write(struct file *file,
				     const char __user *ubuf,
				     size_t count, loff_t *ppos)
{
	struct seq_file *m = file->private_data;
	struct cxd2880_priv *priv = m->private;
	struct cxd2880_tnrdmd *t = &priv->tnrdmd;
	struct cxd2880_dbg_lna_values values;
	char kbuf[32];
	int i, is_default, ret;
	u8 data[2];

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	ret = cxd2880_dbg_lna_parse(kbuf, &values, &is_default);
	if (ret)
		return ret;

	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	cxd2880_dbg_lna_apply(&priv->lna, &values, is_default);
	cxd2880_dbg_lna_bind(&priv->lna, t);
	ret = 0;
	if (t->state != CXD2880_TNRDMD_STATE_UNKNOWN) {
		data[0] = priv->lna.tbl.thrs[0].off_on;
		data[1] = priv->lna.tbl.thrs[0].on_off;
		ret = t->io->write_reg(t->io, CXD2880_IO_TGT_SYS, 0x00, 0x12);
		for (i = 0; !ret && i < ARRAY_SIZE(priv->lna.tbl.thrs); i++)
			ret = t->io->write_regs(t->io, CXD2880_IO_TGT_SYS,
						0x10 + 6 * i, data, 2);
	}
	mutex_unlock(priv->spi_mutex);

	return ret ? ret : count;
}

/*
 * iqcap: capture of the undocumented I/Q sample monitor in DMD bank 0x1b,
 * registers 0x45-0x48: two 12-bit two's complement values, I then Q, fresh
 * on every read. Write the sample count, then read that many records of
 * eight bytes: u32 nanoseconds since the first sample, s16 I, s16 Q. The
 * SPI mutex is released every 256 samples so TS reads keep flowing.
 */
static ssize_t cxd2880_dbg_iqcap_write(struct file *file,
				       const char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	unsigned int n, k = 0, j;
	u64 dt_ns;
	ktime_t t0;
	u8 d[4];
	char kbuf[32];
	int ret = 0;

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	if (cxd2880_dbg_iqcap_parse(kbuf, &n))
		return -EINVAL;

	if (mutex_lock_interruptible(&priv->iqcap_lock))
		return -EINTR;
	if (!priv->iqcap_buf) {
		size_t size = array_size(CXD2880_DBG_IQCAP_MAX,
					 sizeof(*priv->iqcap_buf));

		priv->iqcap_buf = vmalloc(size);
	}
	if (!priv->iqcap_buf) {
		mutex_unlock(&priv->iqcap_lock);
		return -ENOMEM;
	}
	priv->iqcap_len = 0;
	t0 = ktime_get();
	while (k < n && !ret) {
		if (mutex_lock_interruptible(priv->spi_mutex)) {
			ret = -EINTR;
			break;
		}
		/*
		 * A failed bank select must abort before the reads: they would
		 * succeed and overwrite the error, capturing another bank.
		 */
		ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_DMD,
					    0x00, 0x1b);
		for (j = 0; !ret && j < 256 && k < n; j++) {
			ret = priv->regio.read_regs(&priv->regio,
						    CXD2880_IO_TGT_DMD, 0x45,
						    d, sizeof(d));
			if (ret)
				break;
			dt_ns = ktime_to_ns(ktime_sub(ktime_get(), t0));
			cxd2880_dbg_iqcap_decode(&priv->iqcap_buf[k], dt_ns, d);
			k++;
		}
		mutex_unlock(priv->spi_mutex);
		cond_resched();
	}
	priv->iqcap_len = k * sizeof(*priv->iqcap_buf);
	mutex_unlock(&priv->iqcap_lock);

	return ret ? ret : count;
}

static ssize_t cxd2880_dbg_iqcap_read(struct file *file, char __user *ubuf,
				      size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	ssize_t r;

	if (mutex_lock_interruptible(&priv->iqcap_lock))
		return -EINTR;
	r = priv->iqcap_buf ?
	    simple_read_from_buffer(ubuf, count, ppos, priv->iqcap_buf,
				    priv->iqcap_len) : 0;
	mutex_unlock(&priv->iqcap_lock);

	return r;
}

/*
 * cpucmd: the internal CPU command mailbox. Write "<b5b> <b5c> [wait_us]" to
 * run one command atomically under spi_mutex: bank 0x10, write the two bytes
 * at 0x5b-0x5c, wait, then switch to bank 0x1a and read the 32-byte result at
 * 0x10-0x2f. The read returns the result of the last command.
 */
static ssize_t cxd2880_dbg_cpucmd_write(struct file *file,
					const char __user *ubuf,
					size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	struct cxd2880_dbg_cpucmd_cmd cmd;
	u8 res[CXD2880_DBG_CPUCMD_RESULT_SIZE];
	u8 bytes[2];
	char kbuf[48];
	int ret;

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	if (cxd2880_dbg_cpucmd_parse(kbuf, &cmd))
		return -EINVAL;

	bytes[0] = cmd.b5b;
	bytes[1] = cmd.b5c;
	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_SYS, 0x00,
				    0x10);
	if (!ret)
		ret = priv->regio.write_regs(&priv->regio, CXD2880_IO_TGT_SYS,
					     0x5b, bytes, sizeof(bytes));
	if (!ret) {
		usleep_range(cmd.wait_us, cmd.wait_us + 500);
		ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_SYS,
					    0x00, 0x1a);
	}
	if (!ret)
		ret = priv->regio.read_regs(&priv->regio, CXD2880_IO_TGT_SYS,
					    0x10, res, sizeof(res));
	if (mutex_lock_interruptible(&priv->cpucmd_lock)) {
		mutex_unlock(priv->spi_mutex);
		return -EINTR;
	}
	cxd2880_dbg_cpucmd_publish(&priv->cpucmd, ret, res, ppos);
	mutex_unlock(&priv->cpucmd_lock);
	mutex_unlock(priv->spi_mutex);

	return ret ? ret : count;
}

static ssize_t cxd2880_dbg_cpucmd_read(struct file *file, char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	u8 res[sizeof(priv->cpucmd.res)];
	char out[3 * sizeof(res) + 16];
	int n, ret;

	if (mutex_lock_interruptible(&priv->cpucmd_lock))
		return -EINTR;
	memcpy(res, priv->cpucmd.res, sizeof(res));
	ret = priv->cpucmd.ret;
	mutex_unlock(&priv->cpucmd_lock);

	n = cxd2880_dbg_cpucmd_format(out, sizeof(out), ret, res);
	if (n < 0)
		return n;

	return simple_read_from_buffer(ubuf, count, ppos, out, n);
}

static const struct file_operations cxd2880_dbg_cpucmd_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = cxd2880_dbg_cpucmd_read,
	.write = cxd2880_dbg_cpucmd_write,
	.llseek = default_llseek,
};

static const struct file_operations cxd2880_dbg_iqcap_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = cxd2880_dbg_iqcap_read,
	.write = cxd2880_dbg_iqcap_write,
	.llseek = default_llseek,
};

static const struct file_operations cxd2880_dbg_lna_fops = {
	.owner = THIS_MODULE,
	.open = cxd2880_dbg_lna_open,
	.read = seq_read,
	.write = cxd2880_dbg_lna_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static void cxd2880_debugfs_create(struct cxd2880_priv *priv)
{
	priv->dbg_dir = debugfs_create_dir(dev_name(&priv->spi->dev),
					   cxd2880_dbg_root);
	debugfs_create_file("status", 0444, priv->dbg_dir, priv,
			    &cxd2880_dbg_status_fops);
	debugfs_create_file("status_fast", 0444, priv->dbg_dir, priv,
			    &cxd2880_dbg_status_fast_fops);
	debugfs_create_file("chip_id", 0444, priv->dbg_dir, priv,
			    &cxd2880_dbg_chip_id_fops);
	debugfs_create_file("regs", 0600, priv->dbg_dir, priv,
			    &cxd2880_dbg_regs_fops);
	debugfs_create_file("lna_thrs", 0600, priv->dbg_dir, priv,
			    &cxd2880_dbg_lna_fops);
	debugfs_create_file("iqcap", 0600, priv->dbg_dir, priv,
			    &cxd2880_dbg_iqcap_fops);
	debugfs_create_file("cpucmd", 0600, priv->dbg_dir, priv,
			    &cxd2880_dbg_cpucmd_fops);
}

static void cxd2880_debugfs_remove(struct cxd2880_priv *priv)
{
	debugfs_remove_recursive(priv->dbg_dir);
	priv->dbg_dir = NULL;
	vfree(priv->iqcap_buf);
	priv->iqcap_buf = NULL;
}

static int __init cxd2880_module_init(void)
{
	cxd2880_dbg_root = debugfs_create_dir("cxd2880", NULL);
	return 0;
}

static void __exit cxd2880_module_exit(void)
{
	debugfs_remove_recursive(cxd2880_dbg_root);
}

module_init(cxd2880_module_init);
module_exit(cxd2880_module_exit);
#else
static void cxd2880_debugfs_create(struct cxd2880_priv *priv) { }
static void cxd2880_debugfs_remove(struct cxd2880_priv *priv) { }
#endif

struct dvb_frontend *cxd2880_attach(struct dvb_frontend *fe,
				    struct cxd2880_config *cfg)
{
	int ret;
	u32 speed_hz;
	enum cxd2880_tnrdmd_chip_id chipid =
					CXD2880_TNRDMD_CHIP_ID_UNKNOWN;
	struct cxd2880_priv *priv;
	u8 data = 0;

	if (!fe) {
		pr_err("invalid arg.\n");
		return NULL;
	}

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return NULL;

	priv->spi = cfg->spi;
	priv->spi_mutex = cfg->spi_mutex;
	priv->spi_device.spi = cfg->spi;
	mutex_init(&priv->iqcap_lock);
	mutex_init(&priv->cpucmd_lock);
	seqlock_init(&priv->tune_lock);
	seqlock_init(&priv->sysfs_lock);

	memcpy(&fe->ops, &cxd2880_dvbt_t2_ops,
	       sizeof(struct dvb_frontend_ops));

	ret = device_property_read_u32(&cfg->spi->dev, "spi-max-frequency",
				       &speed_hz);
	speed_hz = cxd2880_spi_clock_hz(speed_hz, ret, cfg->spi->max_speed_hz);

	ret = cxd2880_spi_device_initialize(&priv->spi_device,
					    CXD2880_SPI_MODE_0,
					    speed_hz);
	if (ret) {
		pr_err("spi_device_initialize failed. %d\n", ret);
		kfree(priv);
		return NULL;
	}
	dev_info(&cfg->spi->dev, "SPI max frequency=%u Hz\n", speed_hz);

	ret = cxd2880_spi_device_create_spi(&priv->cxd2880_spi,
					    &priv->spi_device);
	if (ret) {
		pr_err("spi_device_create_spi failed. %d\n", ret);
		kfree(priv);
		return NULL;
	}

	ret = cxd2880_io_spi_create(&priv->regio, &priv->cxd2880_spi, 0);
	if (ret) {
		pr_err("io_spi_create failed. %d\n", ret);
		kfree(priv);
		return NULL;
	}
	ret = priv->regio.write_reg(&priv->regio,
				    CXD2880_IO_TGT_SYS, 0x00, 0x00);
	if (ret) {
		pr_err("set bank to 0x00 failed.\n");
		kfree(priv);
		return NULL;
	}
	ret = priv->regio.read_regs(&priv->regio,
				    CXD2880_IO_TGT_SYS, 0xfd, &data, 1);
	if (ret) {
		pr_err("read chip id failed.\n");
		kfree(priv);
		return NULL;
	}
	dev_info(&cfg->spi->dev, "chip id register 0xfd raw=0x%02x\n", data);

	chipid = (enum cxd2880_tnrdmd_chip_id)data;
	if (chipid != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X &&
	    chipid != CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11) {
		pr_err("chip id invalid.\n");
		kfree(priv);
		return NULL;
	}

	cxd2880_debugfs_create(priv);
	ret = cxd2880_sysfs_create(priv);
	if (ret)
		dev_warn(&cfg->spi->dev,
			 "sysfs attributes not created: %d\n", ret);

	fe->demodulator_priv = priv;
	pr_info("CXD2880 driver version: Ver %s\n",
		CXD2880_TNRDMD_DRIVER_VERSION);

	return fe;
}
EXPORT_SYMBOL_GPL(cxd2880_attach);

MODULE_DESCRIPTION("Sony CXD2880 DVB-T2/T tuner + demod driver");
MODULE_AUTHOR("Sony Semiconductor Solutions Corporation");
MODULE_LICENSE("GPL v2");

#ifdef CXD2880_KMOD_GIT
MODULE_VERSION(CXD2880_KMOD_GIT);
MODULE_INFO(cxd2880_kmod_git, CXD2880_KMOD_GIT);
#endif
