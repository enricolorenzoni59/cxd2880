// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_tune_state.h"

static void test_begin_end(void)
{
	struct cxd2880_tune_snap snap = { 0 };

	/* Attach zeroes the snapshot: no tune running. */
	assert(!cxd2880_tune_busy(&snap));

	/*
	 * set_frontend records what it is about to tune before it takes
	 * spi_mutex, so a status read can answer without waiting for it.
	 */
	cxd2880_tune_begin(&snap, CXD2880_TNRDMD_STATE_ACTIVE,
			   CXD2880_DTV_SYS_DVBT2, 546000, CXD2880_DTV_BW_8_MHZ);
	assert(cxd2880_tune_busy(&snap));
	assert(snap.state == CXD2880_TNRDMD_STATE_ACTIVE);
	assert(snap.sys == CXD2880_DTV_SYS_DVBT2);
	assert(snap.freq_khz == 546000);
	assert(snap.bw_mhz == CXD2880_DTV_BW_8_MHZ);

	/* The tune is over, on success or failure: reads go to the chip. */
	cxd2880_tune_end(&snap);
	assert(!cxd2880_tune_busy(&snap));
	/* The parameters stay, for whoever looks at them afterwards. */
	assert(snap.freq_khz == 546000);

	/* A second tune replaces them. */
	cxd2880_tune_begin(&snap, CXD2880_TNRDMD_STATE_ACTIVE,
			   CXD2880_DTV_SYS_DVBT, 177500, CXD2880_DTV_BW_7_MHZ);
	assert(cxd2880_tune_busy(&snap));
	assert(snap.sys == CXD2880_DTV_SYS_DVBT);
	assert(snap.freq_khz == 177500);
	assert(snap.bw_mhz == CXD2880_DTV_BW_7_MHZ);
}

static void test_tuning_format(void)
{
	struct cxd2880_tune_snap snap = { 0 };
	char out[128];
	int state, sys, len;
	unsigned int freq;

	cxd2880_tune_begin(&snap, CXD2880_TNRDMD_STATE_ACTIVE,
			   CXD2880_DTV_SYS_DVBT2, 546000, CXD2880_DTV_BW_8_MHZ);
	len = cxd2880_dbg_tuning_format(out, sizeof(out), &snap);
	assert(len == (int)strlen(out));
	assert(!strcmp(out,
		       "state=2\nsys=2\nfreq_khz=546000\nbw_mhz=8\ntuning=1\n"));

	/*
	 * Tvheadend (linuxdvb_cxd2880.c) needs either status_version first
	 * or these three lines, in this order; anything else is "unrecognised
	 * CXD2880 status format" and the monitors are cleared.
	 */
	assert(strncmp(out, "status_version=", 15));
	assert(sscanf(out, "state=%d\nsys=%d\nfreq_khz=%u", &state, &sys,
		      &freq) == 3);
	assert(state == 2 && sys == 2 && freq == 546000);

	/* DVB-T2 at 1.7 MHz: the bandwidth enum is 1, as in the full file. */
	cxd2880_tune_begin(&snap, CXD2880_TNRDMD_STATE_SLEEP,
			   CXD2880_DTV_SYS_DVBT2, 1000, CXD2880_DTV_BW_1_7_MHZ);
	cxd2880_dbg_tuning_format(out, sizeof(out), &snap);
	assert(!strcmp(out, "state=1\nsys=2\nfreq_khz=1000\nbw_mhz=1\ntuning=1\n"));

	/* A buffer too small is an error, never a truncated snapshot. */
	assert(cxd2880_dbg_tuning_format(out, 20, &snap) == -EINVAL);
	assert(cxd2880_dbg_tuning_format(out, 46, &snap) == -EINVAL);
	assert(cxd2880_dbg_tuning_format(out, 47, &snap) == 46);
}

int main(void)
{
	test_begin_end();
	test_tuning_format();

	puts("Tune state tests passed.");
	return 0;
}
