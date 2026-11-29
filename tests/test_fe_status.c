// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>

#include "cxd2880_fe_status.h"

static void test_dtv_sys(void)
{
	assert(cxd2880_fe_dtv_sys(SYS_DVBT) == CXD2880_DTV_SYS_DVBT);
	assert(cxd2880_fe_dtv_sys(SYS_DVBT2) == CXD2880_DTV_SYS_DVBT2);
	/* Anything else is not a system this demodulator runs. */
	assert(cxd2880_fe_dtv_sys(SYS_UNDEFINED) == CXD2880_DTV_SYS_UNKNOWN);
	assert(cxd2880_fe_dtv_sys(SYS_DVBC_ANNEX_A) == CXD2880_DTV_SYS_UNKNOWN);
}

static void test_tune_pending(void)
{
	/* Polled while tuned to the system the cache asks for: read it. */
	assert(!cxd2880_fe_tune_pending(SYS_DVBT, CXD2880_DTV_SYS_DVBT));
	assert(!cxd2880_fe_tune_pending(SYS_DVBT2, CXD2880_DTV_SYS_DVBT2));

	/*
	 * rpi244, 19 times in 13 h: DTV_DELIVERY_SYSTEM already switched in
	 * the property cache, the DTV_TUNE that retunes the demodulator still
	 * to come. The sync monitor would refuse the read with -EINVAL; the
	 * honest answer is "no lock yet".
	 */
	assert(cxd2880_fe_tune_pending(SYS_DVBT2, CXD2880_DTV_SYS_DVBT));
	assert(cxd2880_fe_tune_pending(SYS_DVBT, CXD2880_DTV_SYS_DVBT2));
	assert(cxd2880_fe_tune_pending(SYS_DVBT, CXD2880_DTV_SYS_UNKNOWN));

	/* A system the driver does not support stays an error for the caller. */
	assert(!cxd2880_fe_tune_pending(SYS_DVBC_ANNEX_A, CXD2880_DTV_SYS_DVBT));
	assert(!cxd2880_fe_tune_pending(SYS_UNDEFINED, CXD2880_DTV_SYS_DVBT2));
}

static void test_status_bits(void)
{
	unsigned int sync;

	/* Nothing acquired, and every partial sync state below 6. */
	for (sync = 0; sync < 6; sync++)
		assert(cxd2880_fe_status(sync, 0) == FE_NONE);

	assert(cxd2880_fe_status(6, 0) == (FE_HAS_SIGNAL | FE_HAS_CARRIER));
	assert(cxd2880_fe_status(6, 1) ==
	       (FE_HAS_SIGNAL | FE_HAS_CARRIER | FE_HAS_VITERBI |
		FE_HAS_SYNC | FE_HAS_LOCK));
	/* A TS lock without sync state 6 is reported as it is read. */
	assert(cxd2880_fe_status(3, 1) ==
	       (FE_HAS_VITERBI | FE_HAS_SYNC | FE_HAS_LOCK));
}

int main(void)
{
	test_dtv_sys();
	test_tune_pending();
	test_status_bits();

	puts("Frontend status tests passed.");
	return 0;
}
