/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_tune_state.h
 * What the status paths answer while a tune holds spi_mutex.
 *
 * A tune keeps spi_mutex for about a second (the AGC settling sleep between
 * tune1 and tune2 is CXD2880_TNRDMD_WAIT_AGC_STABLE * 10 ms). Status reads
 * that waited for it stalled their caller for the same time, and Tvheadend
 * reads status under its global lock. cxd2880_set_frontend records the tune
 * here before it takes the mutex; a status path that finds a tune running
 * answers "no lock" from this snapshot instead of waiting.
 */

#ifndef CXD2880_TUNE_STATE_H
#define CXD2880_TUNE_STATE_H

#include <linux/types.h>

#include "cxd2880_dbg_status.h"
#include "cxd2880_dtv.h"
#include "cxd2880_tnrdmd.h"

/*
 * struct cxd2880_tune_snap - the tune in progress, or the last one
 * @tuning: set from before set_frontend takes spi_mutex until it drops it
 * @state: demodulator state when the tune started
 * @sys: demodulator system being tuned (enum cxd2880_dtv_sys)
 * @freq_khz: centre frequency being tuned
 * @bw_mhz: bandwidth being tuned (enum cxd2880_dtv_bandwidth)
 *
 * The driver keeps it behind a seqlock: set_frontend is the only writer, and
 * readers copy it whole, so they never see half of one tune and half of the
 * next.
 */
struct cxd2880_tune_snap {
	bool tuning;
	int state;
	int sys;
	u32 freq_khz;
	int bw_mhz;
};

static inline void cxd2880_tune_begin(struct cxd2880_tune_snap *snap,
				      int state, int sys, u32 freq_khz,
				      int bw_mhz)
{
	snap->state = state;
	snap->sys = sys;
	snap->freq_khz = freq_khz;
	snap->bw_mhz = bw_mhz;
	snap->tuning = true;
}

static inline void cxd2880_tune_end(struct cxd2880_tune_snap *snap)
{
	snap->tuning = false;
}

static inline bool cxd2880_tune_busy(const struct cxd2880_tune_snap *snap)
{
	return snap->tuning;
}

/*
 * cxd2880_dbg_tuning_format - debugfs status text while a tune runs
 * @out: buffer
 * @size: size of @out
 * @snap: the tune in progress
 *
 * The first four keys are those of a normal snapshot, in the same order, so
 * a parser that expects "state", "sys" and "freq_khz" first keeps working;
 * "tuning=1" says why the monitors are missing.
 *
 * Return: the length written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_tuning_format(char *out, size_t size,
					    const struct cxd2880_tune_snap *snap)
{
	const char * const keys[] = {
		"state", "sys", "freq_khz", "bw_mhz", "tuning",
	};
	const long vals[] = {
		snap->state, snap->sys, snap->freq_khz, snap->bw_mhz, 1,
	};
	size_t i;
	int pos = 0;
	int n;

	for (i = 0; i < ARRAY_SIZE(keys); i++) {
		n = cxd2880_dbg_kv_format(out + pos, size - pos, keys[i], 0,
					  vals[i]);
		if (n < 0)
			return n;
		pos += n;
	}

	return pos;
}

#endif /* CXD2880_TUNE_STATE_H */
