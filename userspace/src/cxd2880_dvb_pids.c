// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_dvb_pids.c - hardware PID filter for the DVB shim.
 */

#include <string.h>

#include "cxd2880_dvb_pids.h"

/* Sorted distinct PIDs of @pids into @out; returns their count, or
 * CXD2880_TS_PID_SLOTS + 1 when they do not fit. */
static size_t
distinct_pids(const uint16_t *pids, size_t count, uint16_t *out)
{
	size_t n = 0, i, j;

	for (i = 0; i < count; i++) {
		uint16_t pid = pids[i];

		for (j = 0; j < n && out[j] < pid; j++)
			;
		if (j < n && out[j] == pid)
			continue;
		if (n == CXD2880_TS_PID_SLOTS)
			return CXD2880_TS_PID_SLOTS + 1;
		memmove(out + j + 1, out + j, (n - j) * sizeof(out[0]));
		out[j] = pid;
		n++;
	}
	return n;
}

int
cxd_dvb_hw_pids_apply(struct cxd2880_dev *dev, struct cxd_dvb_hw_pids *hw,
		      int all, const uint16_t *pids, size_t count)
{
	uint16_t want[CXD2880_TS_PID_SLOTS];
	size_t n = 0;
	int ret;

	if (!all && count)
		n = distinct_pids(pids, count, want);
	if (all || n == 0 || n > CXD2880_TS_PID_SLOTS) {
		if (hw->valid && hw->all)
			return 0;
		ret = cxd2880_clear_pid_filter(dev);
		if (ret) {
			hw->valid = 0;
			return ret;
		}
		hw->valid = 1;
		hw->all = 1;
		hw->count = 0;
		return 0;
	}

	if (hw->valid && !hw->all && hw->count == n &&
	    !memcmp(hw->pids, want, n * sizeof(want[0])))
		return 0;
	ret = cxd2880_set_pid_filter(dev, want, n, 0);
	if (ret) {
		hw->valid = 0;
		return ret;
	}
	hw->valid = 1;
	hw->all = 0;
	hw->count = n;
	memcpy(hw->pids, want, n * sizeof(want[0]));
	return 0;
}

void
cxd_dvb_hw_pids_set_pass_all(struct cxd_dvb_hw_pids *hw)
{
	hw->valid = 1;
	hw->all = 1;
	hw->count = 0;
}

void
cxd_dvb_hw_pids_invalidate(struct cxd_dvb_hw_pids *hw)
{
	hw->valid = 0;
}
