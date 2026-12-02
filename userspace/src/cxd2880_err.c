// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_err.c - bit and block error counters.
 *
 * The register sequences and the DVB-T period arithmetic are ported from the
 * kernel frontend driver (kmod/cxd2880_top.c). The kernel schedules the
 * reads from its poll timer and accumulates the counters in the frontend
 * cache; userspace reads one measurement period on demand and leaves the
 * accumulation to the caller.
 *
 * DVB-T2 measurement periods still use the kernel's conservative fallback
 * (1000 ms, LBER/BBER period 0, PER period 8) instead of the L1-derived
 * values. The counters themselves are read for both systems.
 */

#include <errno.h>
#include <string.h>

#include <linux/int_log.h>

#include "cxd2880_dvbt.h"
#include "cxd2880_err.h"

/* ------------------------------------------------------------------ */
/* Measurement periods (pure, shared with the unit test)               */
/* ------------------------------------------------------------------ */

#define BER_PERIOD_DEFAULT_MS 1000U
#define BER_PERIOD_DEFAULT_PER_MES 8

static void periods_default(struct cxd2880_ber_periods *out)
{
	out->pre_ms = BER_PERIOD_DEFAULT_MS;
	out->post_ms = BER_PERIOD_DEFAULT_MS;
	out->block_ms = BER_PERIOD_DEFAULT_MS;
	out->vber_period = 0;
	out->bern_period = 0;
	out->per_mes = BER_PERIOD_DEFAULT_PER_MES;
}

void cxd2880_ber_periods_default(struct cxd2880_ber_periods *out)
{
	if (out)
		periods_default(out);
}

static unsigned int interval_ms(u32 rate, unsigned int mes_exp)
{
	return ((1U << mes_exp) * 1000U + (rate / 2)) / rate;
}

int cxd2880_dvbt_ber_periods(const struct cxd2880_dvbt_tpsinfo *tps,
			     unsigned int bw_mhz, int low_priority,
			     struct cxd2880_ber_periods *out)
{
	static const int cr_table[5] = { 31500, 42000, 47250, 52500, 55125 };
	static const int denominator_tbl[4] = {
		125664, 129472, 137088, 152320
	};
	u32 pre_rate;
	u32 post_rate;
	u32 block_rate;
	u32 mes_exp;
	unsigned int constellation;

	if (!tps || !out)
		return -EINVAL;

	/* A reserved TPS value would index past the tables. */
	if (tps->guard > CXD2880_DVBT_GUARD_1_4 ||
	    tps->constellation > CXD2880_DVBT_CONSTELLATION_64QAM ||
	    tps->hierarchy > CXD2880_DVBT_HIERARCHY_4 ||
	    tps->rate_hp > CXD2880_DVBT_CODERATE_7_8 ||
	    tps->rate_lp > CXD2880_DVBT_CODERATE_7_8)
		return -EINVAL;
	if (bw_mhz != 1 && bw_mhz != 5 && bw_mhz != 6 && bw_mhz != 7 &&
	    bw_mhz != 8)
		return -EINVAL;

	constellation = tps->constellation * 2 + 2;

	if (tps->hierarchy == CXD2880_DVBT_HIERARCHY_NON) {
		pre_rate = 63000000U * bw_mhz * constellation /
			   denominator_tbl[tps->guard];
		post_rate = 1000U * cr_table[tps->rate_hp] * bw_mhz *
			    constellation / denominator_tbl[tps->guard];
		block_rate = 875U * cr_table[tps->rate_hp] * bw_mhz *
			     constellation / denominator_tbl[tps->guard];
	} else if (low_priority) {
		pre_rate = 63000000U * bw_mhz * constellation /
			   denominator_tbl[tps->guard];
		post_rate = 1000U * cr_table[tps->rate_lp] * bw_mhz *
			    constellation / denominator_tbl[tps->guard];
		block_rate = (1000U * 7 / 8) * cr_table[tps->rate_lp] *
			     bw_mhz * constellation /
			     denominator_tbl[tps->guard];
	} else {
		pre_rate = 63000000U * bw_mhz * 2 /
			   denominator_tbl[tps->guard];
		post_rate = 1000U * cr_table[tps->rate_hp] * bw_mhz * 2 /
			    denominator_tbl[tps->guard];
		block_rate = (1000U * 7 / 8) * cr_table[tps->rate_hp] *
			     bw_mhz * 2 / denominator_tbl[tps->guard];
	}

	if (!pre_rate || !post_rate || !block_rate)
		return -EINVAL;

	/* The kernel polls pre-Viterbi conservatively below 8192 bit/s. */
	mes_exp = pre_rate < 8192 ? 8 : intlog2(pre_rate) >> 24;
	out->pre_ms = interval_ms(pre_rate, mes_exp);
	out->vber_period = mes_exp == 8 ? 0 : (int)mes_exp - 12;

	mes_exp = intlog2(post_rate) >> 24;
	out->post_ms = interval_ms(post_rate, mes_exp);
	out->bern_period = (int)mes_exp;

	mes_exp = intlog2(block_rate) >> 24;
	out->block_ms = interval_ms(block_rate, mes_exp);
	out->per_mes = (int)mes_exp;

	return 0;
}

/* ------------------------------------------------------------------ */
/* Register reads                                                      */
/* ------------------------------------------------------------------ */

#ifndef CXD2880_ERR_PERIOD_ONLY

#include "cxd2880_priv.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"

static int err_pre_bit_dvbt(struct cxd2880_tnrdmd *tnr, u32 *errors,
			    u32 *total)
{
	u8 data[2];
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = slvt_freeze_reg(tnr);
	if (ret)
		return ret;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x10);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x39, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	if (!(data[0] & 0x01)) {
		slvt_unfreeze_reg(tnr);
		return -EAGAIN;
	}

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x22, data, 2);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	*errors = (data[0] << 8) | data[1];

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x6f, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	slvt_unfreeze_reg(tnr);

	*total = (data[0] & 0x07) == 0 ? 256 : (0x1000U << (data[0] & 0x07));
	return 0;
}

static int err_post_bit_dvbt(struct cxd2880_tnrdmd *tnr, u32 *errors,
			     u32 *total)
{
	u8 data[3];
	u32 period_exp;
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x0d);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x15, data, 3);
	if (ret)
		return ret;
	if (!(data[0] & 0x40))
		return -EAGAIN;

	*errors = ((data[0] & 0x3f) << 16) | (data[1] << 8) | data[2];

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x10);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x60, data, 1);
	if (ret)
		return ret;

	period_exp = data[0] & 0x1f;
	*total = (1U << period_exp) * 204 * 8;
	if (period_exp <= 11 && *errors > *total)
		return -EAGAIN;

	return 0;
}

static int err_block_dvbt(struct cxd2880_tnrdmd *tnr, u32 *errors,
			  u32 *total)
{
	u8 data[3];
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x0d);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x18, data, 3);
	if (ret)
		return ret;
	if (!(data[0] & 0x01))
		return -EAGAIN;

	*errors = (data[1] << 8) | data[2];

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x10);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x5c, data, 1);
	if (ret)
		return ret;

	*total = 1U << (data[0] & 0x0f);
	if (!*total || *errors > *total)
		return -EAGAIN;

	return 0;
}

static int err_pre_bit_dvbt2(struct cxd2880_tnrdmd *tnr, u32 *errors,
			     u32 *total)
{
	u8 data[5];
	u32 period_exp;
	u32 n_ldpc;
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = slvt_freeze_reg(tnr);
	if (ret)
		return ret;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x0b);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x3c, data,
				 sizeof(data));
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	if (!(data[0] & 0x01)) {
		slvt_unfreeze_reg(tnr);
		return -EAGAIN;
	}
	*errors = ((data[1] & 0x0f) << 24) | (data[2] << 16) |
		  (data[3] << 8) | data[4];

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0xa0, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	n_ldpc = ((data[0] & 0x03) == CXD2880_DVBT2_FEC_LDPC_16K) ?
		 16200 : 64800;
	slvt_unfreeze_reg(tnr);

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x20);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x6f, data, 1);
	if (ret)
		return ret;

	period_exp = data[0] & 0x0f;
	*total = (1U << period_exp) * n_ldpc;
	return 0;
}

static int err_post_bit_dvbt2(struct cxd2880_tnrdmd *tnr, u32 *errors,
			      u32 *total)
{
	static const u16 n_bch_bits[2][8] = {
		{ 7200, 9720, 10800, 11880, 12600, 13320, 5400, 6480 },
		{ 32400, 38880, 43200, 48600, 51840, 54000, 21600, 25920 }
	};
	u8 data[3];
	u32 period_exp;
	unsigned int fec_type;
	unsigned int code_rate;
	u32 n_bch;
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = slvt_freeze_reg(tnr);
	if (ret)
		return ret;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x0b);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x15, data, 3);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	if (!(data[0] & 0x40)) {
		slvt_unfreeze_reg(tnr);
		return -EAGAIN;
	}
	*errors = ((data[0] & 0x3f) << 16) | (data[1] << 8) | data[2];

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x9d, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	code_rate = data[0] & 0x07;

	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0xa0, data, 1);
	if (ret) {
		slvt_unfreeze_reg(tnr);
		return ret;
	}
	fec_type = data[0] & 0x03;
	slvt_unfreeze_reg(tnr);

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x20);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x72, data, 1);
	if (ret)
		return ret;

	period_exp = data[0] & 0x0f;
	if (fec_type > CXD2880_DVBT2_FEC_LDPC_64K ||
	    code_rate > CXD2880_DVBT2_R2_5)
		return -EAGAIN;

	n_bch = n_bch_bits[fec_type][code_rate];
	*total = (1U << period_exp) * n_bch;
	if (*errors > *total)
		return -EAGAIN;

	return 0;
}

static int err_block_dvbt2(struct cxd2880_tnrdmd *tnr, u32 *errors,
			   u32 *total)
{
	u8 data[3];
	int ret;

	if (tnr->diver_mode == CXD2880_TNRDMD_DIVERMODE_SUB)
		return -EINVAL;
	if (tnr->state != CXD2880_TNRDMD_STATE_ACTIVE)
		return -EINVAL;
	if (tnr->sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x0b);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x18, data, 3);
	if (ret)
		return ret;
	if (!(data[0] & 0x01))
		return -EAGAIN;

	*errors = (data[1] << 8) | data[2];

	ret = tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x24);
	if (ret)
		return ret;
	ret = tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0xdc, data, 1);
	if (ret)
		return ret;

	*total = 1U << (data[0] & 0x0f);
	if (!*total || *errors > *total)
		return -EAGAIN;

	return 0;
}

int cxd2880_err_read(struct cxd2880_dev *dev,
		     struct cxd2880_err_counters *out)
{
	u32 errors = 0, total = 0;
	int dvbt;

	if (!dev || !out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;

	dvbt = dev->tnr.sys == CXD2880_DTV_SYS_DVBT;
	if (!dvbt && dev->tnr.sys != CXD2880_DTV_SYS_DVBT2)
		return 0;

	if ((dvbt ? err_pre_bit_dvbt(&dev->tnr, &errors, &total) :
		    err_pre_bit_dvbt2(&dev->tnr, &errors, &total)) == 0) {
		out->pre_bit_errors = errors;
		out->pre_bit_total = total;
		out->pre_bit_valid = 1;
	}

	if ((dvbt ? err_post_bit_dvbt(&dev->tnr, &errors, &total) :
		    err_post_bit_dvbt2(&dev->tnr, &errors, &total)) == 0) {
		out->post_bit_errors = errors;
		out->post_bit_total = total;
		out->post_bit_valid = 1;
	}

	if ((dvbt ? err_block_dvbt(&dev->tnr, &errors, &total) :
		    err_block_dvbt2(&dev->tnr, &errors, &total)) == 0) {
		out->block_errors = errors;
		out->block_total = total;
		out->block_valid = 1;
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* Period setup                                                        */
/* ------------------------------------------------------------------ */

static int err_dvbt_low_priority(struct cxd2880_tnrdmd *tnr)
{
	u8 data = 0;

	if (tnr->io->write_reg(tnr->io, CXD2880_IO_TGT_DMD, 0x00, 0x10) == 0)
		tnr->io->read_regs(tnr->io, CXD2880_IO_TGT_DMD, 0x67, &data, 1);
	return (data & 0x01) ? 1 : 0;
}

static void err_apply_periods(struct cxd2880_tnrdmd *tnr,
			      const struct cxd2880_ber_periods *p)
{
	if (tnr->sys == CXD2880_DTV_SYS_DVBT) {
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT_VBER_PERIOD,
				       p->vber_period);
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT_BERN_PERIOD,
				       p->bern_period);
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT_PER_MES,
				       p->per_mes);
	} else if (tnr->sys == CXD2880_DTV_SYS_DVBT2) {
		/* DVB-T2 L1-derived periods are not ported yet. */
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT2_LBER_MES,
				       p->vber_period);
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT2_BBER_MES,
				       p->bern_period);
		cxd2880_tnrdmd_set_cfg(tnr, CXD2880_TNRDMD_CFG_DVBT2_PER_MES,
				       p->per_mes);
	}
}

int cxd2880_err_setup(struct cxd2880_dev *dev)
{
	struct cxd2880_ber_periods p;
	unsigned int bw_mhz;

	if (!dev)
		return -EINVAL;

	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;

	periods_default(&p);
	bw_mhz = (unsigned int)dev->tnr.bandwidth;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		struct cxd2880_dvbt_tpsinfo tps;
		int low_priority = 0;

		if (cxd2880_tnrdmd_dvbt_mon_tps_info(&dev->tnr, &tps) == 0) {
			if (tps.hierarchy != CXD2880_DVBT_HIERARCHY_NON)
				low_priority = err_dvbt_low_priority(&dev->tnr);
			if (cxd2880_dvbt_ber_periods(&tps, bw_mhz,
						     low_priority, &p) != 0)
				periods_default(&p);
		}
	}

	err_apply_periods(&dev->tnr, &p);
	return 0;
}

#endif /* CXD2880_ERR_PERIOD_ONLY */
