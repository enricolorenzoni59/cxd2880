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
#include <linux/mutex.h>
#include <linux/property.h>
#include <linux/seq_file.h>
#include <linux/spi/spi.h>
#include <linux/vmalloc.h>

#include <media/dvb_frontend.h>
#include <linux/int_log.h>

#include "cxd2880.h"
#include "cxd2880_tnrdmd_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_integ.h"
#include "cxd2880_tnrdmd_dvbt2.h"
#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_spi_device.h"
#include "cxd2880_tnrdmd_driver_version.h"

#ifndef CXD2880_KMOD_GIT
#define CXD2880_KMOD_GIT "unknown"
#endif

struct cxd2880_iqcap_rec;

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
	ktime_t dbg_last;	/* status reads are rate limited */
	u32 init_fail;		/* cxd2880_init() failures, under spi_mutex */
	u32 init_enotty;	/* ... of which chip id/state invalid */
	/* LNA thresholds set through debugfs, rewritten by every chip init */
	struct cxd2880_tnrdmd_lna_thrs_tbl_air lna_tbl;
	/* iqcap and cpucmd are per device: two tuners capture and command
	 * independently, and one never returns the other's data.
	 */
	struct cxd2880_iqcap_rec *iqcap_buf;
	size_t iqcap_len;
	struct mutex iqcap_lock;
	u8 cpucmd_res[32];
	int cpucmd_ret;
	struct mutex cpucmd_lock;
};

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
	}
	ret = cxd2880_integ_init(&priv->tnrdmd);
	if (ret) {
		priv->init_fail++;
		if (ret == -ENOTTY)
			priv->init_enotty++;
		mutex_unlock(priv->spi_mutex);
		dev_err_ratelimited(&priv->spi->dev, "integ init failed %d\n", ret);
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
		pr_info("l1 pre error\n");
		goto error_ber_setting;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_active_plp(&priv->tnrdmd,
						  CXD2880_DVBT2_PLP_DATA, &plp);
	if (ret) {
		pr_info("plp info error\n");
		goto error_ber_setting;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_post(&priv->tnrdmd, &l1post);
	if (ret) {
		pr_info("l1 post error\n");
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
		denominator = ((term_a + term_b) * 71 + (131 / 2)) / 131;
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

	if (plp.til_type && plp.til_len) {
		pre_ber_rate =
			(plp.num_blocks_max * 1000000 + (denominator / 2)) /
			denominator;
		pre_ber_rate = (pre_ber_rate + (plp.til_len / 2)) /
			       plp.til_len;
	} else {
		pre_ber_rate =
			(plp.num_blocks_max * 1000000 + (denominator / 2)) /
			denominator;
	}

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
		pr_info("bb header error\n");
		goto error_ucblock_setting;
	}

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
		pr_info("plp mode is not Normal or HEM\n");
		goto error_ucblock_setting;
	}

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

	pr_debug("sys:%d freq:%d bw:%d\n",
		 c->delivery_system, c->frequency, bw);
	mutex_lock(priv->spi_mutex);
	if (c->delivery_system == SYS_DVBT) {
		priv->tnrdmd.sys = CXD2880_DTV_SYS_DVBT;
		priv->dvbt_tune_param.center_freq_khz = c->frequency / 1000;
		priv->dvbt_tune_param.bandwidth = bw;
		priv->dvbt_tune_param.profile = CXD2880_DVBT_PROFILE_HP;
		ret = cxd2880_dvbt_tune(&priv->tnrdmd,
					&priv->dvbt_tune_param);
	} else if (c->delivery_system == SYS_DVBT2) {
		priv->tnrdmd.sys = CXD2880_DTV_SYS_DVBT2;
		priv->dvbt2_tune_param.center_freq_khz = c->frequency / 1000;
		priv->dvbt2_tune_param.bandwidth = bw;
		priv->dvbt2_tune_param.data_plp_id = (u16)c->stream_id;
		priv->dvbt2_tune_param.profile = CXD2880_DVBT2_PROFILE_BASE;
		ret = cxd2880_dvbt2_tune(&priv->tnrdmd,
					 &priv->dvbt2_tune_param);
	} else {
		pr_err("invalid system\n");
		mutex_unlock(priv->spi_mutex);
		return -EINVAL;
	}
	mutex_unlock(priv->spi_mutex);

	pr_debug("tune result %d\n", ret);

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

	if (priv->tnrdmd.state == CXD2880_TNRDMD_STATE_ACTIVE) {
		mutex_lock(priv->spi_mutex);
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

		mutex_unlock(priv->spi_mutex);
		if (ret) {
			pr_err("failed. sys = %d\n", priv->tnrdmd.sys);
			return  ret;
		}

		if (sync == 6) {
			*status = FE_HAS_SIGNAL |
				  FE_HAS_CARRIER;
		}
		if (lock)
			*status |= FE_HAS_VITERBI |
				   FE_HAS_SYNC |
				   FE_HAS_LOCK;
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
			pr_err_ratelimited("cxd2880_set_frontend failed %d\n", ret);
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
	int ret;
	enum fe_status status;

	if (!fe || !props) {
		pr_err("invalid arg.");
		return -EINVAL;
	}

	/*
	 * The cumulative pre/post/block counters are updated in read_status().
	 * DVBv5 clients that only issue FE_GET_PROPERTY (dvbv5-zap, NeumoDVB)
	 * never call FE_READ_STATUS, so their DTV_STAT_*_ERROR counters would
	 * stay NOT_AVAILABLE. Reading the status here refreshes them; the
	 * per-window reads stay rate limited by the *_ber_interval fields, and
	 * strength/cnr are filled below by get_frontend_t()/get_frontend_t2().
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
 *   status      key=value monitor snapshot, read under spi_mutex
 *   status_fast the cheap part of status, for a poll of a few seconds
 *   chip_id     rereads SYS bank 0x00 register 0xfd
 *   regs        write "<sys|dmd> <bank> <addr> <len>", read back a hex dump
 * The read-only files are 0444 so an unprivileged poller can read them.
 * Values that cannot be read in the current state are printed as "na".
 */
#define CXD2880_DBG_MIN_INTERVAL_MS 200

/*
 * The tuner AGC word sits behind the DMD 0x00:0x21 gate, which the Sony
 * sequences also use during init, tune and sleep. Reading it from status
 * opens and closes that gate under spi_mutex on every read, so it is off by
 * default and can be switched on at run time where it is wanted.
 */
static bool status_gated;
module_param(status_gated, bool, 0644);
MODULE_PARM_DESC(status_gated,
		 "status also reads the gated tuner AGC word (agc_gain_raw)");

static struct dentry *cxd2880_dbg_root;

static void dbg_int(struct seq_file *m, const char *key, int ret, long val)
{
	if (ret)
		seq_printf(m, "%s=na\n", key);
	else
		seq_printf(m, "%s=%ld\n", key, val);
}

static void dbg_ratio(struct seq_file *m, const char *key, int ret,
		      u32 err, u32 cnt)
{
	if (ret)
		seq_printf(m, "%s_err=na\n%s_cnt=na\n", key, key);
	else
		seq_printf(m, "%s_err=%u\n%s_cnt=%u\n", key, err, key, cnt);
}

/*
 * The status block is split in a fast and a slow part: the cheap counters can
 * be polled every few seconds from a UI, while the mux description (TPS, OFDM,
 * L1, PLP, BB header) needs a lock, more SPI traffic and only changes when the
 * tuned service changes. "fast" asks for the first part only.
 */

static void dbg_status_t_tps(struct seq_file *m, struct cxd2880_tnrdmd *t)
{
	struct cxd2880_dvbt_tpsinfo tps;
	int ret;

	ret = cxd2880_tnrdmd_dvbt_mon_tps_info(t, &tps);
	dbg_int(m, "tps_constellation", ret, tps.constellation);
	dbg_int(m, "tps_hierarchy", ret, tps.hierarchy);
	dbg_int(m, "tps_rate_hp", ret, tps.rate_hp);
	dbg_int(m, "tps_rate_lp", ret, tps.rate_lp);
	dbg_int(m, "tps_guard", ret, tps.guard);
	dbg_int(m, "tps_mode", ret, tps.mode);
	dbg_int(m, "tps_fnum", ret, tps.fnum);
	dbg_int(m, "tps_length_indicator", ret, tps.length_indicator);
	dbg_int(m, "tps_cell_id", ret, tps.cell_id);
	dbg_int(m, "tps_cell_id_ok", ret, tps.cell_id_ok);
}

static void dbg_status_t_quality(struct seq_file *m, struct cxd2880_tnrdmd *t)
{
	enum cxd2880_tnrdmd_spectrum_sense sense;
	u8 ssi = 0;
	int ret;

	ret = cxd2880_tnrdmd_dvbt_mon_ssi(t, &ssi);
	dbg_int(m, "ssi_pct", ret, ssi);
	ret = cxd2880_tnrdmd_dvbt_mon_spectrum_sense(t, &sense);
	dbg_int(m, "spectrum_inv", ret, sense);
}

static void dbg_status_t(struct seq_file *m, struct cxd2880_tnrdmd *t, bool fast)
{
	enum cxd2880_dvbt_mode mode;
	enum cxd2880_dvbt_guard guard;
	u8 sync = 0, ts_lock = 0, unlock = 0;
	u32 err = 0, cnt = 0;
	int ret, val = 0;

	ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(t, &sync, &ts_lock, &unlock);
	if (ret == -EAGAIN)
		ret = 0;
	dbg_int(m, "sync_state", ret, sync);
	dbg_int(m, "ts_lock", ret, ts_lock);
	dbg_int(m, "unlock_detected", ret, unlock);

	ret = cxd2880_tnrdmd_dvbt_mon_mode_guard(t, &mode, &guard);
	dbg_int(m, "mode", ret, mode);
	dbg_int(m, "guard", ret, guard);

	if (!fast)
		dbg_status_t_tps(m, t);

	ret = cxd2880_tnrdmd_dvbt_mon_carrier_offset(t, &val);
	dbg_int(m, "carrier_offset_hz", ret, val);
	ret = cxd2880_tnrdmd_dvbt_mon_sampling_offset(t, &val);
	dbg_int(m, "sampling_offset", ret, val);
	ret = cxd2880_tnrdmd_dvbt_mon_snr(t, &val);
	dbg_int(m, "snr_mdb", ret, val);
	if (!fast)
		dbg_status_t_quality(m, t);
	ret = cxd2880_tnrdmd_dvbt_mon_packet_error_number(t, &err);
	dbg_int(m, "packet_errors", ret, err);

	ret = cxd2880_pre_bit_err_t(t, &err, &cnt);
	dbg_ratio(m, "pre_bit", ret, err, cnt);
	ret = cxd2880_post_bit_err_t(t, &err, &cnt);
	dbg_ratio(m, "post_bit", ret, err, cnt);
	ret = cxd2880_read_block_err_t(t, &err, &cnt);
	dbg_ratio(m, "block", ret, err, cnt);
}

static void dbg_status_t2_mux(struct seq_file *m, struct cxd2880_tnrdmd *t)
{
	struct cxd2880_dvbt2_ofdm ofdm;
	struct cxd2880_dvbt2_l1pre l1pre;
	struct cxd2880_dvbt2_plp plp;
	struct cxd2880_dvbt2_l1post l1post;
	struct cxd2880_dvbt2_bbheader bbh;
	enum cxd2880_dvbt2_profile profile;
	enum cxd2880_dvbt2_version ver;
	u8 num_plps = 0, plp_err = 0, l1_change = 0;
	u8 plp_ids[256];
	int ret;

	ret = cxd2880_tnrdmd_dvbt2_mon_ofdm(t, &ofdm);
	dbg_int(m, "ofdm_mixed", ret, ofdm.mixed);
	dbg_int(m, "ofdm_miso", ret, ofdm.is_miso);
	dbg_int(m, "ofdm_mode", ret, ofdm.mode);
	dbg_int(m, "ofdm_gi", ret, ofdm.gi);
	dbg_int(m, "ofdm_pp", ret, ofdm.pp);
	dbg_int(m, "ofdm_bw_ext", ret, ofdm.bw_ext);
	dbg_int(m, "ofdm_papr", ret, ofdm.papr);
	dbg_int(m, "ofdm_num_symbols", ret, ofdm.num_symbols);

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_pre(t, &l1pre);
	dbg_int(m, "l1pre_type", ret, l1pre.type);
	dbg_int(m, "l1pre_t2_version", ret, l1pre.t2_version);
	dbg_int(m, "l1pre_t2_base_lite", ret, l1pre.t2_base_lite);
	dbg_int(m, "l1pre_cell_id", ret, l1pre.cell_id);
	dbg_int(m, "l1pre_network_id", ret, l1pre.network_id);
	dbg_int(m, "l1pre_sys_id", ret, l1pre.sys_id);
	dbg_int(m, "l1pre_tx_id_availability", ret, l1pre.tx_id_availability);
	dbg_int(m, "l1pre_num_frames", ret, l1pre.num_frames);
	dbg_int(m, "l1pre_num_rf_freqs", ret, l1pre.num_rf_freqs);
	dbg_int(m, "l1pre_fft_mode", ret, l1pre.fft_mode);
	dbg_int(m, "l1pre_gi", ret, l1pre.gi);
	dbg_int(m, "l1pre_pp", ret, l1pre.pp);
	dbg_int(m, "l1pre_papr", ret, l1pre.papr);
	dbg_int(m, "l1pre_l1_mod", ret, l1pre.mod);
	dbg_int(m, "l1pre_l1_cr", ret, l1pre.cr);
	dbg_int(m, "l1pre_num_symbols", ret, l1pre.num_symbols);
	dbg_int(m, "l1pre_regen", ret, l1pre.regen);

	ret = cxd2880_tnrdmd_dvbt2_mon_profile(t, &profile);
	dbg_int(m, "t2_profile", ret, profile);
	ret = cxd2880_tnrdmd_dvbt2_mon_version(t, &ver);
	dbg_int(m, "t2_version", ret, ver);
	ret = cxd2880_tnrdmd_dvbt2_mon_l1_post(t, &l1post);
	dbg_int(m, "l1post_num_plps", ret, l1post.num_plps);
	dbg_int(m, "l1post_num_aux", ret, l1post.num_aux);
	dbg_int(m, "l1post_rf_idx", ret, l1post.rf_idx);
	dbg_int(m, "l1post_freq", ret, l1post.freq);
	dbg_int(m, "l1post_fef_type", ret, l1post.fef_type);
	dbg_int(m, "l1post_fef_length", ret, l1post.fef_length);
	dbg_int(m, "l1post_fef_intvl", ret, l1post.fef_intvl);
	ret = cxd2880_tnrdmd_dvbt2_mon_l1_change(t, &l1_change);
	dbg_int(m, "l1_change", ret, l1_change);
	ret = cxd2880_tnrdmd_dvbt2_mon_bbheader(t, CXD2880_DVBT2_PLP_DATA, &bbh);
	dbg_int(m, "bbh_ccm", ret, bbh.is_constant_coding_modulation);
	dbg_int(m, "bbh_issy", ret, bbh.issy_indicator);
	dbg_int(m, "bbh_npd", ret, bbh.null_packet_deletion);
	dbg_int(m, "bbh_plp_mode", ret, bbh.plp_mode);
	ret = cxd2880_tnrdmd_dvbt2_mon_data_plps(t, plp_ids, &num_plps);
	dbg_int(m, "num_data_plps", ret, num_plps);
	ret = cxd2880_tnrdmd_dvbt2_mon_active_plp(t, CXD2880_DVBT2_PLP_DATA, &plp);
	dbg_int(m, "plp_id", ret, plp.id);
	dbg_int(m, "plp_constell", ret, plp.constell);
	dbg_int(m, "plp_cr", ret, plp.plp_cr);
	dbg_int(m, "plp_rot", ret, plp.rot);
	dbg_int(m, "plp_fec", ret, plp.fec);
	dbg_int(m, "plp_til_len", ret, plp.til_len);
	dbg_int(m, "plp_til_type", ret, plp.til_type);
	dbg_int(m, "plp_frm_int", ret, plp.frm_int);
	dbg_int(m, "plp_num_blocks_max", ret, plp.num_blocks_max);
	ret = cxd2880_tnrdmd_dvbt2_mon_data_plp_error(t, &plp_err);
	dbg_int(m, "plp_error", ret, plp_err);
}

static void dbg_status_t2(struct seq_file *m, struct cxd2880_tnrdmd *t, bool fast)
{
	u8 sync = 0, ts_lock = 0, unlock = 0, ssi = 0;
	u32 err = 0, cnt = 0;
	int ret, val = 0;

	ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(t, &sync, &ts_lock, &unlock);
	if (ret == -EAGAIN)
		ret = 0;
	dbg_int(m, "sync_state", ret, sync);
	dbg_int(m, "ts_lock", ret, ts_lock);
	dbg_int(m, "unlock_detected", ret, unlock);

	if (!fast)
		dbg_status_t2_mux(m, t);

	ret = cxd2880_tnrdmd_dvbt2_mon_carrier_offset(t, &val);
	dbg_int(m, "carrier_offset_hz", ret, val);
	ret = cxd2880_tnrdmd_dvbt2_mon_sampling_offset(t, &val);
	dbg_int(m, "sampling_offset", ret, val);
	ret = cxd2880_tnrdmd_dvbt2_mon_snr(t, &val);
	dbg_int(m, "snr_mdb", ret, val);
	if (!fast) {
		ret = cxd2880_tnrdmd_dvbt2_mon_ssi(t, &ssi);
		dbg_int(m, "ssi_pct", ret, ssi);
	}
	ret = cxd2880_tnrdmd_dvbt2_mon_packet_error_number(t, &err);
	dbg_int(m, "packet_errors", ret, err);

	ret = cxd2880_pre_bit_err_t2(t, &err, &cnt);
	dbg_ratio(m, "pre_bit", ret, err, cnt);
	ret = cxd2880_post_bit_err_t2(t, &err, &cnt);
	dbg_ratio(m, "post_bit", ret, err, cnt);
	ret = cxd2880_read_block_err_t2(t, &err, &cnt);
	dbg_ratio(m, "block", ret, err, cnt);
}

static int dbg_read_dmd(struct cxd2880_tnrdmd *t, u8 bank, u8 addr, u8 *val)
{
	int ret;

	ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x00, bank);
	if (ret)
		return ret;
	return t->io->read_regs(t->io, CXD2880_IO_TGT_DMD, addr, val, 1);
}

static int dbg_read_dmd_word(struct cxd2880_tnrdmd *t, u8 bank, u8 addr,
			     u16 *val)
{
	u8 data[2];
	int ret;

	ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x00, bank);
	if (!ret)
		ret = t->io->read_regs(t->io, CXD2880_IO_TGT_DMD, addr, data, 2);
	if (!ret)
		*val = (data[0] << 8) | data[1];
	return ret;
}

/* Caller holds spi_mutex throughout the gate/read/restore sequence. */
static int dbg_read_agc_gain(struct cxd2880_tnrdmd *t, u16 *val)
{
	u8 gate;
	int ret, restore_ret;

	ret = dbg_read_dmd(t, 0x00, 0x21, &gate);
	if (ret)
		return ret;

	ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x21, gate | 1);
	if (!ret)
		ret = dbg_read_dmd_word(t, 0xe1, 0x1a, val);
	/* Also restore after a failed opening write: it may have reached the chip. */
	restore_ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x00, 0x00);
	if (!restore_ret)
		restore_ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x21, gate);
	return ret ? ret : restore_ret;
}

/*
 * Tuner AGC word, DMD 0xe1:0x1a-1b behind the 0x00:0x21 gate. The high byte
 * went from 183 at -30 dBm to 251 at -80 dBm on a controlled level sweep
 * (1.37 LSB per dB) and is pinned at 255 below about -83 dBm.
 */
static void dbg_status_agc(struct seq_file *m, struct cxd2880_tnrdmd *t)
{
	u16 word = 0;
	int ret;

	if (!status_gated)
		return;
	ret = dbg_read_agc_gain(t, &word);
	dbg_int(m, "agc_gain_raw", ret, word);
}

/*
 * Undocumented DVB-T demodulator monitors, identified on 2026-11-16 with a
 * synthetic DVB-T signal while one stimulus at a time was varied (issue
 * #623). These banks belong to the DVB-T demodulator, so the fields are not
 * printed in DVB-T2. One chip and one 8K signal: the widths and units are
 * measured, not specified, and the values are meaningless without sync.
 *
 * 0x12:0x63-64  echo delay, 14 bit two's complement, in elementary periods
 *               (7/64 us at 8 MHz). Echoes of 457, 1371, 1828 and -457
 *               samples read back exactly (the last as 0x3e37); 0x1fff means
 *               no echo, printed as echo_present=0 and echo_delay_samples=na.
 *               The complete word stays available as echo_delay_raw.
 * 0x10:0x49-4a  same quantity unsigned, about 3 samples larger.
 * 0x15:0xd0-d1  grows with the echo amplitude at a fixed delay; the scale
 *               also depends on the delay, so it is a raw value.
 * 0x10:0x50-51  integer carrier offset in carrier spacings (1116 Hz in 8K),
 *               11 bit two's complement: -2/-8/-26 read 0x7fe/0x7f8/0x7e6.
 * 0x10:0xe9     signed byte that followed the transmitter sample rate in the
 *               lab (about 1.4 ppm per LSB between -80 and +80 ppm, offset
 *               near -11). On the live SFN signals of rpi244/rpi251 it did
 *               not follow sampling_offset and wrapped between reads, so it
 *               is the low byte of something wider: raw value, no unit.
 *
 * 0x14:0x3e-3f rises with time variation of the channel: about 2300-2900
 *               with a static echo or none, 5057/6400/7136/8256 for a -10 dB
 *               echo rotating at 3.3/6.6/13/33 Hz (repeatable within 2%),
 *               while SNR and BER stayed at their static values up to
 *               13 Hz. It also falls with the SNR and crosses zero below
 *               about 19 dB (2300 at 25 dB, 770 at 19 dB, 32696 = -72 at
 *               16 dB without echo), so it is 15 bit two's complement.
 *               Printed as chan_var_raw; on 11 live muxes it read 2450-2730
 *               (static SFN paths) on 2026-11-18.
 *
 * Field check on 2026-11-17 (rpi244/rpi251, real SFN): a stable echo delay
 * of 609 samples (66.6 us) with spread 610-611 on one mux, 0x1fff on a
 * single-path mux, cfo_int_carriers equal to round(carrier_offset_hz / 1116)
 * on five readings. Without TS lock every one of these registers returns
 * noise, so they are printed as "na" unless the caller saw ts_lock.
 */
static void dbg_status_channel(struct seq_file *m, struct cxd2880_tnrdmd *t,
			       bool locked)
{
	static const char * const keys[] = {
		"echo_delay_raw", "echo_present", "echo_delay_samples",
		"echo_spread_samples", "echo_level_raw", "cfo_int_carriers",
		"timing_err_raw", "chan_var_raw",
	};
	u16 word = 0;
	u8 byte = 0;
	int ret, val;
	size_t i;

	if (!locked) {
		for (i = 0; i < ARRAY_SIZE(keys); i++)
			dbg_int(m, keys[i], -ENODATA, 0);
		return;
	}
	ret = dbg_read_dmd_word(t, 0x12, 0x63, &word);
	dbg_int(m, "echo_delay_raw", ret, word);
	val = word & 0x3fff;
	dbg_int(m, "echo_present", ret, val != 0x1fff);
	dbg_int(m, "echo_delay_samples", ret ? ret : val == 0x1fff,
		val & 0x2000 ? val - 0x4000 : val);
	ret = dbg_read_dmd_word(t, 0x10, 0x49, &word);
	dbg_int(m, "echo_spread_samples", ret, word);
	ret = dbg_read_dmd_word(t, 0x15, 0xd0, &word);
	dbg_int(m, "echo_level_raw", ret, word);
	ret = dbg_read_dmd_word(t, 0x10, 0x50, &word);
	val = word & 0x07ff;
	dbg_int(m, "cfo_int_carriers", ret, val & 0x0400 ? val - 0x0800 : val);
	ret = dbg_read_dmd(t, 0x10, 0xe9, &byte);
	dbg_int(m, "timing_err_raw", ret, (s8)byte);
	ret = dbg_read_dmd_word(t, 0x14, 0x3e, &word);
	val = word & 0x7fff;
	dbg_int(m, "chan_var_raw", ret, val & 0x4000 ? val - 0x8000 : val);
}

/*
 * DVB-T2 counterparts, identified on 2026-11-17 with a synthetic DVB-T2 signal
 * (8K, GI 19/256, PP5) and checked on the live 32K mux ch40, where the delay
 * matched the Airspy R2 to 0.1 us (181.1 against 181.0 us). Same field names
 * as DVB-T so the exporters need no change; there is no spread or integer
 * CFO word.
 *
 * 0x2b:0xd8-d9  echo delay, 14 bit two's complement, in elementary periods
 *               (7/64 us at 8 MHz): 91, 457, 600 and -457 read back within one
 *               sample; 0x3fff means no echo. The strongest echo, as in DVB-T.
 * 0x2a:0xd1-d2  echo level, raw: 196/1301/3106 for -15/-6/-1 dB at 50 us and
 *               about the same from 50 to 66 us; near zero for a 10 us echo.
 */
static void dbg_status_channel_t2(struct seq_file *m,
				  struct cxd2880_tnrdmd *t, bool locked)
{
	static const char * const keys[] = {
		"echo_delay_raw", "echo_present", "echo_delay_samples",
		"echo_level_raw",
	};
	u16 word = 0;
	int ret, val;
	size_t i;

	if (!locked) {
		for (i = 0; i < ARRAY_SIZE(keys); i++)
			dbg_int(m, keys[i], -ENODATA, 0);
		return;
	}
	ret = dbg_read_dmd_word(t, 0x2b, 0xd8, &word);
	dbg_int(m, "echo_delay_raw", ret, word);
	val = word & 0x3fff;
	dbg_int(m, "echo_present", ret, val != 0x3fff);
	dbg_int(m, "echo_delay_samples", ret ? ret : val == 0x3fff,
		val & 0x2000 ? val - 0x4000 : val);
	ret = dbg_read_dmd_word(t, 0x2a, 0xd1, &word);
	dbg_int(m, "echo_level_raw", ret, word);
}

/*
 * Undocumented DMD 0x63:0x86-87 and 0x63:0x89-8a (DVB-T only, zero in
 * DVB-T2): quality estimators that rise as the signal degrades. On a
 * controlled level sweep both words read about 1400 at 24 dB SNR, 12800 at
 * 12 dB and 50000 at 3 dB; 0x89 also rises with an echo at constant level.
 * Single reads can be far off and the words mean nothing without sync:
 * average them and use them only when locked.
 */
static void dbg_survey(struct seq_file *m, struct cxd2880_tnrdmd *t)
{
	u8 data[2] = { 0 };
	int ret;

	ret = t->io->write_reg(t->io, CXD2880_IO_TGT_DMD, 0x00, 0x63);
	if (!ret)
		ret = t->io->read_regs(t->io, CXD2880_IO_TGT_DMD, 0x86, data, 2);
	/* Preserve the historical byte fields; add explicit complete-word fields. */
	dbg_int(m, "err63_86", ret, data[0]);
	dbg_int(m, "err63_86_word", ret, (data[0] << 8) | data[1]);
	if (!ret)
		ret = t->io->read_regs(t->io, CXD2880_IO_TGT_DMD, 0x89, data, 2);
	dbg_int(m, "err63_89", ret, data[0]);
	dbg_int(m, "err63_89_word", ret, (data[0] << 8) | data[1]);
}

static int cxd2880_dbg_status_emit(struct seq_file *m,
				   struct cxd2880_priv *priv, bool fast)
{
	struct cxd2880_tnrdmd *t = &priv->tnrdmd;
	u16 cpu = 0;
	int ret, val = 0;
	u8 b = 0;
	s64 wait_ms;

	/* Keep status pollers from starving TS reads. */
	wait_ms = CXD2880_DBG_MIN_INTERVAL_MS -
		  ktime_ms_delta(ktime_get(), READ_ONCE(priv->dbg_last));
	if (wait_ms > 0 && msleep_interruptible(wait_ms))
		return -EINTR;
	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	priv->dbg_last = ktime_get();
	seq_puts(m, "status_version=1\n");
	seq_printf(m, "state=%d\nsys=%d\nfreq_khz=%u\nbw_mhz=%d\n",
		   t->state, t->sys, t->frequency_khz, t->bandwidth);
	seq_printf(m, "spi_err=%d\ninit_fail=%u\ninit_enotty=%u\n",
		   atomic_read(&priv->spi_device.err_count),
		   priv->init_fail, priv->init_enotty);
	if (t->state == CXD2880_TNRDMD_STATE_ACTIVE) {
		ret = cxd2880_tnrdmd_mon_internal_cpu_status(t, &cpu);
		dbg_int(m, "cpu_status", ret, cpu);
		ret = cxd2880_tnrdmd_mon_rf_lvl(t, &val);
		dbg_int(m, "rf_level_mdbm", ret, val);
		/*
		 * Channel state, not AGC gain (DVB-T; reads 0 in DVB-T2). 48
		 * below about 28 dB of estimated SNR, about 40 above; with
		 * 5-20 us echoes it also depends on the shape and phase of the
		 * channel (23/24 when a short echo adds in phase at the band
		 * centre). See docs/cxd2880-registers.md. Preserve the
		 * historical gain_code name as an alias of the same reading.
		 */
		ret = dbg_read_dmd(t, 0x14, 0x58, &b);
		dbg_int(m, "chan_state", ret, b);
		dbg_int(m, "gain_code", ret, b);
		if (!fast) {
			dbg_survey(m, t);
			dbg_status_agc(m, t);
		}
		if (t->sys == CXD2880_DTV_SYS_DVBT) {
			u8 sync = 0, ts_lock = 0, unlock = 0;

			ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(t, &sync,
								&ts_lock,
								&unlock);
			if (!fast)
				dbg_status_channel(m, t,
						   (!ret || ret == -EAGAIN) &&
						   ts_lock);
			dbg_status_t(m, t, fast);
		} else if (t->sys == CXD2880_DTV_SYS_DVBT2) {
			u8 sync = 0, ts_lock = 0, unlock = 0;

			ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(t, &sync,
								 &ts_lock,
								 &unlock);
			if (!fast)
				dbg_status_channel_t2(m, t,
						      (!ret || ret == -EAGAIN) &&
						      ts_lock);
			dbg_status_t2(m, t, fast);
		}
	}
	mutex_unlock(priv->spi_mutex);
	return 0;
}

static int cxd2880_dbg_status_show(struct seq_file *m, void *v)
{
	return cxd2880_dbg_status_emit(m, m->private, false);
}

static int cxd2880_dbg_status_fast_show(struct seq_file *m, void *v)
{
	return cxd2880_dbg_status_emit(m, m->private, true);
}

DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_status);
DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_status_fast);

static int cxd2880_dbg_chip_id_show(struct seq_file *m, void *v)
{
	struct cxd2880_priv *priv = m->private;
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
	if (ret)
		seq_printf(m, "raw=na err=%d valid=0\n", ret);
	else
		seq_printf(m, "raw=0x%02x valid=%d\n", data,
			   data == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X ||
			   data == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(cxd2880_dbg_chip_id);

#define CXD2880_REG_BANK_SIZE 0x100

struct cxd2880_dbg_regs_request {
	enum cxd2880_io_tgt tgt;
	u8 bank;
	u8 addr;
	u16 len;
};

struct cxd2880_dbg_regs_context {
	struct cxd2880_priv *priv;
	struct cxd2880_dbg_regs_request request;
};

static int cxd2880_dbg_regs_show(struct seq_file *m, void *v)
{
	struct cxd2880_dbg_regs_context *ctx = m->private;
	const struct cxd2880_dbg_regs_request *req = &ctx->request;
	struct cxd2880_priv *priv = ctx->priv;
	u8 buf[CXD2880_REG_BANK_SIZE];
	int ret, i;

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
	} else {
		for (i = 0; i < req->len; i++)
			seq_printf(m, "%02x%c", buf[i], i % 16 == 15 ||
				   i + 1 == req->len ? '\n' : ' ');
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

static char *cxd2880_dbg_regs_arg(char **args)
{
	char *token;

	while ((token = strsep(args, " \t\r\n")))
		if (*token)
			return token;

	return NULL;
}

static int cxd2880_dbg_regs_poke(struct cxd2880_priv *priv,
				 const struct cxd2880_dbg_regs_request *req,
				 char *args)
{
	u8 data[16];
	char *token;
	int n = 0, ret;

	while ((token = cxd2880_dbg_regs_arg(&args))) {
		if (n == ARRAY_SIZE(data) || kstrtou8(token, 0, &data[n]))
			return -EINVAL;
		n++;
	}
	if (!n || n > CXD2880_REG_BANK_SIZE - req->addr)
		return -EINVAL;

	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, req->tgt, 0x00, req->bank);
	if (!ret)
		ret = priv->regio.write_regs(&priv->regio, req->tgt, req->addr,
					     data, n);
	mutex_unlock(priv->spi_mutex);
	return ret;
}

static ssize_t cxd2880_dbg_regs_write(struct file *file,
				      const char __user *ubuf,
				      size_t count, loff_t *ppos)
{
	struct seq_file *m = file->private_data;
	struct cxd2880_dbg_regs_context *ctx = m->private;
	struct cxd2880_dbg_regs_request req = {};
	char kbuf[128], *args = kbuf, *token;
	bool poke;
	int ret;

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	if (memchr(kbuf, '\0', count))
		return -EINVAL;
	kbuf[count] = '\0';

	token = cxd2880_dbg_regs_arg(&args);
	if (!token)
		return -EINVAL;
	poke = !strcmp(token, "w");
	if (poke)
		token = cxd2880_dbg_regs_arg(&args);
	if (!token)
		return -EINVAL;
	if (!strcmp(token, "sys"))
		req.tgt = CXD2880_IO_TGT_SYS;
	else if (!strcmp(token, "dmd"))
		req.tgt = CXD2880_IO_TGT_DMD;
	else
		return -EINVAL;

	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou8(token, 0, &req.bank))
		return -EINVAL;
	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou8(token, 0, &req.addr))
		return -EINVAL;

	if (poke) {
		ret = cxd2880_dbg_regs_poke(ctx->priv, &req, args);
		return ret ?: count;
	}

	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou16(token, 0, &req.len) ||
	    !req.len || req.len > CXD2880_REG_BANK_SIZE - req.addr ||
	    cxd2880_dbg_regs_arg(&args))
		return -EINVAL;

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
 * lna_thrs: "<off_on> <on_off>" applies one threshold pair to all 24 entries
 * of the air table, "default" goes back to the SDK values. The table pointer
 * makes every later chip init write it again; the registers are also updated
 * now so the next tune uses them.
 */
static int cxd2880_dbg_lna_show(struct seq_file *m, void *v)
{
	struct cxd2880_priv *priv = m->private;

	if (priv->tnrdmd.lna_thrs_tbl_air)
		seq_printf(m, "%u %u\n", priv->lna_tbl.thrs[0].off_on,
			   priv->lna_tbl.thrs[0].on_off);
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
	struct cxd2880_priv *priv =
		((struct seq_file *)file->private_data)->private;
	struct cxd2880_tnrdmd *t = &priv->tnrdmd;
	unsigned int off_on, on_off;
	char kbuf[32];
	int i, ret = 0;
	u8 data[2];

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	if (sysfs_streq(kbuf, "default")) {
		/* rf_init1() defaults for stationary_use, set in cxd2880_attach() */
		off_on = 0x06;
		on_off = 0x07;
	} else if (sscanf(kbuf, "%i %i", &off_on, &on_off) != 2 ||
		   off_on > 0xff || on_off > 0xff) {
		return -EINVAL;
	}

	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	if (sysfs_streq(kbuf, "default")) {
		t->lna_thrs_tbl_air = NULL;
	} else {
		for (i = 0; i < ARRAY_SIZE(priv->lna_tbl.thrs); i++) {
			priv->lna_tbl.thrs[i].off_on = off_on;
			priv->lna_tbl.thrs[i].on_off = on_off;
		}
		t->lna_thrs_tbl_air = &priv->lna_tbl;
	}
	if (t->state != CXD2880_TNRDMD_STATE_UNKNOWN) {
		data[0] = off_on;
		data[1] = on_off;
		ret = t->io->write_reg(t->io, CXD2880_IO_TGT_SYS, 0x00, 0x12);
		for (i = 0; !ret && i < ARRAY_SIZE(priv->lna_tbl.thrs); i++)
			ret = t->io->write_regs(t->io, CXD2880_IO_TGT_SYS,
						0x10 + 6 * i, data, 2);
	}
	mutex_unlock(priv->spi_mutex);
	return ret ? ret : count;
}

static const struct file_operations cxd2880_dbg_lna_fops = {
	.owner = THIS_MODULE,
	.open = cxd2880_dbg_lna_open,
	.read = seq_read,
	.write = cxd2880_dbg_lna_write,
	.llseek = seq_lseek,
	.release = single_release,
};

/*
 * iqcap: experimental capture of the undocumented I/Q sample monitor, DMD bank
 * 0x1b, 0x45-0x48 (two 12-bit two's complement values, I then Q; found
 * 2026-11-16: zero mean, equal variance, uncorrelated, Gaussian like a
 * time-domain OFDM baseband signal, fresh on every read).
 * Write N (1..IQCAP_MAX) to capture N samples as fast as SPI allows; the SPI
 * mutex is dropped every 256 samples so TS reads keep going. Read returns N
 * records of 8 bytes, little endian: u32 ns since the first sample, s16 I,
 * s16 Q. Not a stream: each read returns the sample present at that moment.
 */
#define IQCAP_MAX 262144

struct cxd2880_iqcap_rec {
	__le32 t_ns;
	__le16 i;
	__le16 q;
};

static s16 iqcap_s12(u8 hi, u8 lo)
{
	return (s16)((((hi & 0x0f) << 8) | lo) << 4) >> 4;
}

static ssize_t cxd2880_dbg_iqcap_write(struct file *file,
				       const char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	unsigned int n, k = 0, j;
	ktime_t t0;
	u8 d[4];
	int ret = 0;

	if (kstrtouint_from_user(ubuf, count, 0, &n) || !n || n > IQCAP_MAX)
		return -EINVAL;
	mutex_lock(&priv->iqcap_lock);
	if (!priv->iqcap_buf)
		priv->iqcap_buf = vmalloc(IQCAP_MAX * sizeof(*priv->iqcap_buf));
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
		ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_DMD,
					    0x00, 0x1b);
		for (j = 0; !ret && j < 256 && k < n; j++, k++) {
			ret = priv->regio.read_regs(&priv->regio,
						    CXD2880_IO_TGT_DMD, 0x45, d, 4);
			priv->iqcap_buf[k].t_ns =
				cpu_to_le32(ktime_to_ns(ktime_sub(ktime_get(), t0)));
			priv->iqcap_buf[k].i = cpu_to_le16(iqcap_s12(d[0], d[1]));
			priv->iqcap_buf[k].q = cpu_to_le16(iqcap_s12(d[2], d[3]));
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

	mutex_lock(&priv->iqcap_lock);
	r = priv->iqcap_buf ?
		simple_read_from_buffer(ubuf, count, ppos, priv->iqcap_buf,
					priv->iqcap_len) : 0;
	mutex_unlock(&priv->iqcap_lock);
	return r;
}

static const struct file_operations cxd2880_dbg_iqcap_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = cxd2880_dbg_iqcap_read,
	.write = cxd2880_dbg_iqcap_write,
	.llseek = default_llseek,
};

/*
 * cpucmd: experimental access to the internal CPU command mailbox (issue #623).
 * The RF level monitor writes {0x80, 0x00} to SYS bank 0x10, 0x5b-0x5c, waits
 * ~2 ms, checks SYS 0x1a:0x15-0x16 == 0 and reads the result at 0x1a:0x11.
 * Write "<b5b> <b5c> [wait_us]" to run one command atomically under the SPI
 * mutex; read returns the 32 bytes of SYS 0x1a:0x10-0x2f captured after it.
 */
static ssize_t cxd2880_dbg_cpucmd_write(struct file *file,
					const char __user *ubuf,
					size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	unsigned int b5b, b5c, wait_us = 3000;
	char kbuf[48];
	u8 cmd[2];
	int ret;

	if (count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	if (sscanf(kbuf, "%i %i %i", &b5b, &b5c, &wait_us) < 2 ||
	    b5b > 0xff || b5c > 0xff || wait_us > 100000)
		return -EINVAL;
	cmd[0] = b5b;
	cmd[1] = b5c;
	if (mutex_lock_interruptible(priv->spi_mutex))
		return -EINTR;
	ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_SYS, 0x00, 0x10);
	if (!ret)
		ret = priv->regio.write_regs(&priv->regio, CXD2880_IO_TGT_SYS,
					     0x5b, cmd, 2);
	if (!ret) {
		usleep_range(wait_us, wait_us + 500);
		ret = priv->regio.write_reg(&priv->regio, CXD2880_IO_TGT_SYS,
					    0x00, 0x1a);
	}
	mutex_lock(&priv->cpucmd_lock);
	if (!ret)
		ret = priv->regio.read_regs(&priv->regio, CXD2880_IO_TGT_SYS,
					    0x10, priv->cpucmd_res,
					    sizeof(priv->cpucmd_res));
	priv->cpucmd_ret = ret;
	mutex_unlock(&priv->cpucmd_lock);
	mutex_unlock(priv->spi_mutex);
	return ret ? ret : count;
}

static ssize_t cxd2880_dbg_cpucmd_read(struct file *file, char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct cxd2880_priv *priv = file->private_data;
	u8 res[sizeof(priv->cpucmd_res)];
	char out[3 * sizeof(res) + 16];
	int i, n = 0, ret;

	mutex_lock(&priv->cpucmd_lock);
	memcpy(res, priv->cpucmd_res, sizeof(res));
	ret = priv->cpucmd_ret;
	mutex_unlock(&priv->cpucmd_lock);

	if (ret)
		n = scnprintf(out, sizeof(out), "err=%d\n", ret);
	else
		for (i = 0; i < sizeof(res); i++)
			n += scnprintf(out + n, sizeof(out) - n, "%02x%c",
				       res[i], i == sizeof(res) - 1 ? '\n' : ' ');
	return simple_read_from_buffer(ubuf, count, ppos, out, n);
}

static const struct file_operations cxd2880_dbg_cpucmd_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = cxd2880_dbg_cpucmd_read,
	.write = cxd2880_dbg_cpucmd_write,
	.llseek = default_llseek,
};

static void cxd2880_debugfs_create(struct cxd2880_priv *priv)
{
	priv->dbg_dir = debugfs_create_dir(dev_name(&priv->spi->dev),
					   cxd2880_dbg_root);
	/* Read-only files are world-readable: the metrics exporter and the
	 * Tvheadend container poll them as an unprivileged user. Writes stay
	 * root-only, debugfs is not a security boundary.
	 */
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
static void cxd2880_debugfs_create(struct cxd2880_priv *priv) {}
static void cxd2880_debugfs_remove(struct cxd2880_priv *priv) {}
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
	priv->cpucmd_ret = -ENODATA;

	memcpy(&fe->ops, &cxd2880_dvbt_t2_ops,
	       sizeof(struct dvb_frontend_ops));

	ret = device_property_read_u32(&cfg->spi->dev, "spi-max-frequency",
				       &speed_hz);
	if (ret)
		speed_hz = cfg->spi->max_speed_hz;

	ret = cxd2880_spi_device_initialize(&priv->spi_device,
					    CXD2880_SPI_MODE_0,
					    speed_hz);
	if (ret) {
		pr_err("spi_device_initialize failed. %d\n", ret);
		kfree(priv);
		return NULL;
	}
	dev_info(&cfg->spi->dev, "SPI max frequency=%u Hz\n",
		 cfg->spi->max_speed_hz);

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

	fe->demodulator_priv = priv;
	cxd2880_debugfs_create(priv);
	pr_info("CXD2880 driver version: Ver %s\n",
		CXD2880_TNRDMD_DRIVER_VERSION);

	return fe;
}
EXPORT_SYMBOL_GPL(cxd2880_attach);

MODULE_DESCRIPTION("Sony CXD2880 DVB-T2/T tuner + demod driver");
MODULE_AUTHOR("Sony Semiconductor Solutions Corporation");
MODULE_INFO(cxd2880_kmod_git, CXD2880_KMOD_GIT);
MODULE_LICENSE("GPL v2");
