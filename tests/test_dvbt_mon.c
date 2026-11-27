// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "mon_fixture.h"

/* The real freeze helper lives in cxd2880_tnrdmd.c, which is not linked here. */
int slvt_freeze_reg(struct cxd2880_tnrdmd *tnr_dmd)
{
	(void)tnr_dmd;
	return 0;
}

#define DVBT CXD2880_DTV_SYS_DVBT

static void test_sync_stat(void)
{
	struct mon_fixture mon;
	u8 sync = 0;
	u8 ts_lock = 0;
	u8 unlock = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(NULL, &sync, &ts_lock,
						 &unlock) == -EINVAL);

	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						 &unlock) == -EINVAL);

	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						 &unlock) == -EINVAL);

	mon_reset(&mon, DVBT);
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0x10,
		    (const u8[]){ 0x06 }, 1);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						 &unlock) == 0);
	assert(sync == 6);
	assert(ts_lock == 0);
	assert(unlock == 0);

	mon_reset(&mon, DVBT);
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0x10,
		    (const u8[]){ 0x36 }, 1);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						 &unlock) == 0);
	assert(ts_lock == 1);
	assert(unlock == 1);

	mon_reset(&mon, DVBT);
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0x10,
		    (const u8[]){ 0x07 }, 1);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat(&mon.dmd, &sync, &ts_lock,
						 &unlock) == -EAGAIN);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_sync_stat(
				  &mon.dmd, &sync, &ts_lock, &unlock));
}

static void test_sync_stat_sub(void)
{
	struct mon_pair pair;
	u8 sync = 0;
	u8 unlock = 0;

	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat_sub(NULL, &sync, &unlock) ==
	       -EINVAL);

	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat_sub(&pair.main.dmd, &sync,
						     &unlock) == -EINVAL);

	mon_pair_reset(&pair, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sync_stat_sub(&pair.main.dmd, &sync,
						     &unlock) == 0);

	MON_SWEEP_PAIR(pair, DVBT, cxd2880_tnrdmd_dvbt_mon_sync_stat_sub(
					  &pair.main.dmd, &sync, &unlock));
}

static void test_mode_guard(void)
{
	struct mon_fixture mon;
	enum cxd2880_dvbt_mode mode = 0;
	enum cxd2880_dvbt_guard guard = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_mode_guard(NULL, &mode, &guard) ==
	       -EINVAL);

	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_mode_guard(&mon.dmd, &mode, &guard) ==
	       -EINVAL);

	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_mode_guard(&mon.dmd, &mode, &guard) ==
	       -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_mode_guard(
				  &mon.dmd, &mode, &guard));
}

static void test_carrier_offset(void)
{
	struct mon_fixture mon;
	int offset = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset(NULL, &offset) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset(&mon.dmd, &offset) ==
	       -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset(&mon.dmd, &offset) ==
	       -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_carrier_offset(
				  &mon.dmd, &offset));
}

/*
 * A negative raw offset has to stay negative through the scaling: the
 * bandwidth is an enum, so the multiplication promotes the signed value to
 * unsigned and wraps without the cast.
 */
static void test_carrier_offset_sign(void)
{
	struct mon_fixture mon;
	int offset = 0;

	mon_reset(&mon, DVBT);
	/* ctl_val 0x1ff00000 is -1048576 in 29-bit two's complement. */
	fake_io_set(&mon.fake, CXD2880_IO_TGT_DMD, 0x1d,
		    (const u8[]){ 0x1f, 0xf0, 0x00, 0x00 }, 4);
	mon.dmd.bandwidth = CXD2880_DTV_BW_8_MHZ;
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset(&mon.dmd, &offset) == 0);
	/* -1 * (-1048576 * 8 / 235) */
	assert(offset == 35696);
}

static void test_carrier_offset_sub(void)
{
	struct mon_pair pair;
	int offset = 0;

	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset_sub(NULL, &offset) ==
	       -EINVAL);
	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_carrier_offset_sub(&pair.main.dmd,
							  &offset) == -EINVAL);

	mon_pair_reset(&pair, DVBT);
	MON_SWEEP_PAIR(pair, DVBT,
		       cxd2880_tnrdmd_dvbt_mon_carrier_offset_sub(
			       &pair.main.dmd, &offset));
}

static void test_tps_info(void)
{
	struct mon_fixture mon;
	struct cxd2880_dvbt_tpsinfo info;

	memset(&info, 0, sizeof(info));
	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_tps_info(NULL, &info) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_tps_info(&mon.dmd, &info) == -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_tps_info(&mon.dmd, &info) == -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_tps_info(&mon.dmd,
							     &info));
}

static void test_packet_error_number(void)
{
	struct mon_fixture mon;
	u32 pen = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_packet_error_number(NULL, &pen) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_packet_error_number(&mon.dmd, &pen) ==
	       -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_packet_error_number(&mon.dmd, &pen) ==
	       -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_packet_error_number(
				  &mon.dmd, &pen));
}

static void test_spectrum_sense(void)
{
	struct mon_fixture mon;
	enum cxd2880_tnrdmd_spectrum_sense sense = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_spectrum_sense(NULL, &sense) ==
	       -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_spectrum_sense(&mon.dmd, &sense) ==
	       -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_spectrum_sense(&mon.dmd, &sense) ==
	       -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_spectrum_sense(
				  &mon.dmd, &sense));
}

static void test_snr(void)
{
	struct mon_fixture mon;
	int snr = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_snr(NULL, &snr) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_snr(&mon.dmd, &snr) == -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_snr(&mon.dmd, &snr) == -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_snr(&mon.dmd, &snr));
}

static void test_snr_diver(void)
{
	struct mon_pair pair;
	int snr = 0;
	int snr_main = 0;
	int snr_sub = 0;

	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_snr_diver(NULL, &snr, &snr_main,
						 &snr_sub) == -EINVAL);
	mon_reset(&pair.main, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_snr_diver(&pair.main.dmd, &snr,
						 &snr_main, &snr_sub) ==
	       -EINVAL);
	mon_reset(&pair.main, DVBT);
	pair.main.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_snr_diver(&pair.main.dmd, &snr,
						 &snr_main, &snr_sub) ==
	       -EINVAL);

	mon_pair_reset(&pair, DVBT);
	MON_SWEEP_PAIR(pair, DVBT, cxd2880_tnrdmd_dvbt_mon_snr_diver(
					  &pair.main.dmd, &snr, &snr_main,
					  &snr_sub));
}

static void test_sampling_offset(void)
{
	struct mon_fixture mon;
	int ppm = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset(NULL, &ppm) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EINVAL);

	/* A zero nominal rate must not divide by zero. */
	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset(&mon.dmd, &ppm) ==
	       -EAGAIN);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_sampling_offset(
				  &mon.dmd, &ppm));
}

static void test_sampling_offset_sub(void)
{
	struct mon_pair pair;
	int ppm = 0;

	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset_sub(NULL, &ppm) ==
	       -EINVAL);
	mon_reset(&pair.main, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_sampling_offset_sub(&pair.main.dmd,
							   &ppm) == -EINVAL);

	mon_pair_reset(&pair, DVBT);
	MON_SWEEP_PAIR(pair, DVBT,
		       cxd2880_tnrdmd_dvbt_mon_sampling_offset_sub(
			       &pair.main.dmd, &ppm));
}

static void test_ssi(void)
{
	struct mon_fixture mon;
	u8 ssi = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_ssi(NULL, &ssi) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_ssi(&mon.dmd, &ssi) == -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_ssi(&mon.dmd, &ssi) == -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_ssi(&mon.dmd, &ssi));
}

static void test_ssi_sub(void)
{
	struct mon_fixture mon;
	u8 ssi = 0;

	mon_reset(&mon, DVBT);
	assert(cxd2880_tnrdmd_dvbt_mon_ssi_sub(NULL, &ssi) == -EINVAL);
	mon_reset(&mon, CXD2880_DTV_SYS_DVBT2);
	assert(cxd2880_tnrdmd_dvbt_mon_ssi_sub(&mon.dmd, &ssi) == -EINVAL);
	mon_reset(&mon, DVBT);
	mon.dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_dvbt_mon_ssi_sub(&mon.dmd, &ssi) == -EINVAL);

	MON_SWEEP(mon, DVBT, cxd2880_tnrdmd_dvbt_mon_ssi_sub(&mon.dmd, &ssi));
}

int main(void)
{
	test_sync_stat();
	test_sync_stat_sub();
	test_mode_guard();
	test_carrier_offset();
	test_carrier_offset_sign();
	test_carrier_offset_sub();
	test_tps_info();
	test_packet_error_number();
	test_spectrum_sense();
	test_snr();
	test_snr_diver();
	test_sampling_offset();
	test_sampling_offset_sub();
	test_ssi();
	test_ssi_sub();
	puts("DVB-T monitor tests passed.");
	return 0;
}
