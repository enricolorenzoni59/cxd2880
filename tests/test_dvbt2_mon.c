// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_tnrdmd_dvbt2_mon.h"
#include "mon_fixture.h"

/* The real freeze helper lives in cxd2880_tnrdmd.c, which is not linked here. */
int slvt_freeze_reg(struct cxd2880_tnrdmd *tnr_dmd)
{
	(void)tnr_dmd;
	return 0;
}

#define T2 CXD2880_DTV_SYS_DVBT2
#define COMMON_SOFT CXD2880_DVBT2_PLP_COMMON
#define DATA_PLP CXD2880_DVBT2_PLP_DATA

static void test_sync_stat(void)
{
	struct mon_fixture mon;
	u8 sync = 0;
	u8 ts_lock = 0;
	u8 unlock = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sync_stat(NULL, &sync, &ts_lock,
						  &unlock) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						  &unlock) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						  &unlock) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_sync_stat(
				   &mon.dmd, &sync, &ts_lock, &unlock));
}

static void test_sync_stat_sub(void)
{
	struct mon_pair pair;
	u8 sync = 0;
	u8 unlock = 0;

	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sync_stat_sub(NULL, &sync, &unlock) ==
	       -EINVAL);
	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sync_stat_sub(&pair.main.dmd, &sync,
						      &unlock) == -EINVAL);
	mon_pair_reset(&pair, T2);
	MON_SWEEP_PAIR(pair, T2, cxd2880_tnrdmd_dvbt2_mon_sync_stat_sub(
					  &pair.main.dmd, &sync, &unlock));
}

static void test_carrier_offset(void)
{
	struct mon_fixture mon;
	int offset = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_carrier_offset(NULL, &offset) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_carrier_offset(&mon.dmd, &offset) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_carrier_offset(&mon.dmd, &offset) ==
	       -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_carrier_offset(
				   &mon.dmd, &offset));
}

static void test_carrier_offset_sub(void)
{
	struct mon_pair pair;
	int offset = 0;

	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_carrier_offset_sub(NULL, &offset) ==
	       -EINVAL);
	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_carrier_offset_sub(&pair.main.dmd,
							   &offset) == -EINVAL);
	mon_pair_reset(&pair, T2);
	MON_SWEEP_PAIR(pair, T2,
		       cxd2880_tnrdmd_dvbt2_mon_carrier_offset_sub(
			       &pair.main.dmd, &offset));
}

static void test_l1_pre(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt2_l1pre l1_pre;

	memset(&l1_pre, 0, sizeof(l1_pre));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_pre(NULL, &l1_pre) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_pre(&mon.dmd, &l1_pre) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_pre(&mon.dmd, &l1_pre) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_l1_pre(&mon.dmd, &l1_pre));
}

static void test_version(void)
{
	struct mon_fixture mon;
	enum cxd2880_dvbt2_version ver = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_version(NULL, &ver) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_version(&mon.dmd, &ver) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_version(&mon.dmd, &ver) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_version(&mon.dmd, &ver));
}

static void test_ofdm(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt2_ofdm ofdm;

	memset(&ofdm, 0, sizeof(ofdm));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_ofdm(NULL, &ofdm) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_ofdm(&mon.dmd, &ofdm) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_ofdm(&mon.dmd, &ofdm) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_ofdm(&mon.dmd, &ofdm));
}

static void test_data_plps(void)
{
	struct mon_fixture mon;
	u8 plp_ids[256];
	u8 num_plps = 0;

	memset(plp_ids, 0, sizeof(plp_ids));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plps(NULL, plp_ids, &num_plps) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0x86,
		    (const u8[]){ 0x01 }, 1);
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0xc1,
		    (const u8[]){ 0x03 }, 1);
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plps(&mon.dmd, NULL,
						  &num_plps) == 0);
	assert(num_plps == 3);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plps(&mon.dmd, plp_ids,
						  &num_plps) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plps(&mon.dmd, plp_ids,
						  &num_plps) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_data_plps(
				   &mon.dmd, plp_ids, &num_plps));
}

static void test_active_plp(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt2_plp plp;

	memset(&plp, 0, sizeof(plp));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_active_plp(NULL, COMMON_SOFT, &plp) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_active_plp(&mon.dmd, COMMON_SOFT,
						   &plp) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_active_plp(&mon.dmd, COMMON_SOFT,
						   &plp) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_active_plp(
				   &mon.dmd, COMMON_SOFT, &plp));
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_active_plp(
				   &mon.dmd, DATA_PLP, &plp));
}

static void test_data_plp_error(void)
{
	struct mon_fixture mon;
	u8 plp_error = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plp_error(NULL, &plp_error) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plp_error(&mon.dmd,
						       &plp_error) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_data_plp_error(&mon.dmd,
						       &plp_error) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_data_plp_error(
				   &mon.dmd, &plp_error));
}

static void test_l1_change(void)
{
	struct mon_fixture mon;
	u8 l1_change = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_change(NULL, &l1_change) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_change(&mon.dmd, &l1_change) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_change(&mon.dmd, &l1_change) ==
	       -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_l1_change(
				   &mon.dmd, &l1_change));
}

static void test_l1_post(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt2_l1post l1_post;

	memset(&l1_post, 0, sizeof(l1_post));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_post(NULL, &l1_post) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_post(&mon.dmd, &l1_post) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_l1_post(&mon.dmd, &l1_post) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_l1_post(&mon.dmd,
							    &l1_post));
}

static void test_bbheader(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt2_bbheader bbheader;

	memset(&bbheader, 0, sizeof(bbheader));
	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_bbheader(NULL, COMMON_SOFT,
						 &bbheader) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_bbheader(&mon.dmd, COMMON_SOFT,
						 &bbheader) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_bbheader(&mon.dmd, COMMON_SOFT,
						 &bbheader) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_bbheader(
				   &mon.dmd, COMMON_SOFT, &bbheader));
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_bbheader(
				   &mon.dmd, DATA_PLP, &bbheader));
}

static void test_in_bandb_ts_rate(void)
{
	struct mon_fixture mon;
	u32 ts_rate = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(
		       NULL, COMMON_SOFT, &ts_rate) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(
		       &mon.dmd, COMMON_SOFT, &ts_rate) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(
		       &mon.dmd, COMMON_SOFT, &ts_rate) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(
				   &mon.dmd, COMMON_SOFT, &ts_rate));
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(
				   &mon.dmd, DATA_PLP, &ts_rate));
}

static void test_spectrum_sense(void)
{
	struct mon_fixture mon;
	enum cxd2880_tnrdmd_spectrum_sense sense = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(NULL, &sense) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(&mon.dmd, &sense) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(&mon.dmd, &sense) ==
	       -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(
				   &mon.dmd, &sense));
}

static void test_snr(void)
{
	struct mon_fixture mon;
	int snr = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_snr(NULL, &snr) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_snr(&mon.dmd, &snr) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_snr(&mon.dmd, &snr) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_snr(&mon.dmd, &snr));
}

static void test_snr_diver(void)
{
	struct mon_pair pair;
	int snr = 0;
	int snr_main = 0;
	int snr_sub = 0;

	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_snr_diver(NULL, &snr, &snr_main,
						  &snr_sub) == -EINVAL);
	mon_reset(&pair.main, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_snr_diver(&pair.main.dmd, &snr,
						  &snr_main, &snr_sub) ==
	       -EINVAL);
	mon_reset(&pair.main, T2);
	pair.main.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_snr_diver(&pair.main.dmd, &snr,
						  &snr_main, &snr_sub) ==
	       -EINVAL);
	mon_pair_reset(&pair, T2);
	MON_SWEEP_PAIR(pair, T2, cxd2880_tnrdmd_dvbt2_mon_snr_diver(
					 &pair.main.dmd, &snr, &snr_main,
					 &snr_sub));
}

static void test_packet_error_number(void)
{
	struct mon_fixture mon;
	u32 pen = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_packet_error_number(NULL, &pen) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_packet_error_number(&mon.dmd, &pen) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_packet_error_number(&mon.dmd, &pen) ==
	       -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_packet_error_number(
				   &mon.dmd, &pen));
}

static void test_sampling_offset(void)
{
	struct mon_fixture mon;
	int ppm = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset(NULL, &ppm) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EINVAL);
	/*
	 * A zero nominal rate must not divide by zero. The fake must distinguish
	 * the sync bank (0x0b) from the nominal-rate bank (0x04), otherwise the
	 * nominal read would see the 0x26 sync byte and exit at diff_upper.
	 */
	mon_reset(&mon, T2);
	mon.fake.use_banks = 1;
	fake_io_set_banked(&mon.fake, CXD2880_IO_TGT_DMD, 0x0b, 0x10,
			   (const u8[]){ 0x06 }, 1);
	fake_io_set_banked(&mon.fake, CXD2880_IO_TGT_DMD, 0x0b, 0x34,
			   (const u8[]){ 0, 0, 0, 0, 0 }, 5);
	fake_io_set_banked(&mon.fake, CXD2880_IO_TGT_DMD, 0x04, 0x10,
			   (const u8[]){ 0, 0, 0, 0, 0 }, 5);
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EAGAIN);

	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_sampling_offset(
				   &mon.dmd, &ppm));
}

static void test_sampling_offset_sub(void)
{
	struct mon_pair pair;
	int ppm = 0;

	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset_sub(NULL, &ppm) ==
	       -EINVAL);
	mon_reset(&pair.main, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_sampling_offset_sub(&pair.main.dmd,
							    &ppm) == -EINVAL);
	mon_pair_reset(&pair, T2);
	MON_SWEEP_PAIR(pair, T2,
		       cxd2880_tnrdmd_dvbt2_mon_sampling_offset_sub(
			       &pair.main.dmd, &ppm));
}

static void test_qam(void)
{
	struct mon_fixture mon;
	enum cxd2880_dvbt2_plp_constell qam = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_qam(NULL, COMMON_SOFT, &qam) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_qam(&mon.dmd, COMMON_SOFT, &qam) ==
	       -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_qam(&mon.dmd, COMMON_SOFT, &qam) ==
	       -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_qam(
				   &mon.dmd, COMMON_SOFT, &qam));
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_qam(
				   &mon.dmd, DATA_PLP, &qam));
}

static void test_code_rate(void)
{
	struct mon_fixture mon;
	enum cxd2880_dvbt2_plp_code_rate code_rate = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_code_rate(NULL, COMMON_SOFT,
						  &code_rate) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_code_rate(&mon.dmd, COMMON_SOFT,
						  &code_rate) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_code_rate(&mon.dmd, COMMON_SOFT,
						  &code_rate) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_code_rate(
				   &mon.dmd, COMMON_SOFT, &code_rate));
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_code_rate(
				   &mon.dmd, DATA_PLP, &code_rate));
}

static void test_profile(void)
{
	struct mon_fixture mon;
	enum cxd2880_dvbt2_profile profile = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_profile(NULL, &profile) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_profile(&mon.dmd, &profile) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_profile(&mon.dmd, &profile) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_profile(&mon.dmd,
							    &profile));
}

static void test_ssi(void)
{
	struct mon_fixture mon;
	u8 ssi = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi(NULL, &ssi) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi(&mon.dmd, &ssi) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi(&mon.dmd, &ssi) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_ssi(&mon.dmd, &ssi));
}

static void test_ssi_sub(void)
{
	struct mon_fixture mon;
	u8 ssi = 0;

	mon_reset(&mon, T2);
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi_sub(NULL, &ssi) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi_sub(&mon.dmd, &ssi) == -EINVAL);
	mon_reset(&mon, T2);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt2_mon_ssi_sub(&mon.dmd, &ssi) == -EINVAL);
	MON_SWEEP(mon, T2, cxd2880_tnrdmd_dvbt2_mon_ssi_sub(&mon.dmd, &ssi));
}

int main(void)
{
	test_sync_stat();
	test_sync_stat_sub();
	test_carrier_offset();
	test_carrier_offset_sub();
	test_l1_pre();
	test_version();
	test_ofdm();
	test_data_plps();
	test_active_plp();
	test_data_plp_error();
	test_l1_change();
	test_l1_post();
	test_bbheader();
	test_in_bandb_ts_rate();
	test_spectrum_sense();
	test_snr();
	test_snr_diver();
	test_packet_error_number();
	test_sampling_offset();
	test_sampling_offset_sub();
	test_qam();
	test_code_rate();
	test_profile();
	test_ssi();
	test_ssi_sub();
	puts("DVB-T2 monitor tests passed.");
	return 0;
}
