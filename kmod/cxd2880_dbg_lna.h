/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_lna.h
 * Command parsing for the debugfs lna_thrs file.
 */

#ifndef CXD2880_DBG_LNA_H
#define CXD2880_DBG_LNA_H

#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>

#include "cxd2880_dbg_cmd.h"
#include "cxd2880_tnrdmd.h"

/* rf_init1() defaults for stationary use. */
#define CXD2880_DBG_LNA_DEFAULT_OFF_ON 0x06
#define CXD2880_DBG_LNA_DEFAULT_ON_OFF 0x07

struct cxd2880_dbg_lna_values {
	unsigned int off_on;
	unsigned int on_off;
};

/*
 * The override lives in the driver private data, not in the tuner: every
 * cxd2880_tnrdmd_create() zeroes the tuner and clears lna_thrs_tbl_air.
 */
struct cxd2880_dbg_lna_state {
	struct cxd2880_tnrdmd_lna_thrs_tbl_air tbl;
	int enabled;
};

/*
 * cxd2880_dbg_lna_parse - parse one write() to the lna_thrs file
 * @cmd: NUL-terminated command; whitespace is overwritten while parsing
 * @values: receives the threshold pair
 * @is_default: set to 1 for "default", with the SDK pair in @values
 *
 * Formats: "default" or "<off_on> <on_off>", both 0-255.
 *
 * Return: 0, or -EINVAL when the command is malformed.
 */
static inline int cxd2880_dbg_lna_parse(char *cmd,
					struct cxd2880_dbg_lna_values *values,
					int *is_default)
{
	char *args = cmd, *token;
	u8 off_on, on_off;

	token = cxd2880_dbg_arg(&args);
	if (!token)
		return -EINVAL;

	if (!strcmp(token, "default")) {
		if (cxd2880_dbg_arg(&args))
			return -EINVAL;
		*is_default = 1;
		values->off_on = CXD2880_DBG_LNA_DEFAULT_OFF_ON;
		values->on_off = CXD2880_DBG_LNA_DEFAULT_ON_OFF;
		return 0;
	}

	if (kstrtou8(token, 0, &off_on))
		return -EINVAL;
	token = cxd2880_dbg_arg(&args);
	if (!token || kstrtou8(token, 0, &on_off) || cxd2880_dbg_arg(&args))
		return -EINVAL;

	*is_default = 0;
	values->off_on = off_on;
	values->on_off = on_off;

	return 0;
}

/*
 * cxd2880_dbg_lna_apply - store one pair for the whole air table
 * @state: override state, kept across tuner re-creation
 * @values: the pair; the SDK pair when @is_default is set
 * @is_default: clear the override instead of enabling it
 */
static inline void cxd2880_dbg_lna_apply(struct cxd2880_dbg_lna_state *state,
					 const struct cxd2880_dbg_lna_values *values,
					 int is_default)
{
	unsigned int i;

	state->enabled = !is_default;
	for (i = 0; i < ARRAY_SIZE(state->tbl.thrs); i++) {
		state->tbl.thrs[i].off_on = (u8)values->off_on;
		state->tbl.thrs[i].on_off = (u8)values->on_off;
	}
}

/*
 * cxd2880_dbg_lna_bind - install the override on a tuner instance
 * @state: override state
 * @tnr_dmd: tuner to program
 *
 * cxd2880_tnrdmd_create() zeroes the tuner and sets lna_thrs_tbl_air to NULL,
 * so call this after every create: an override written before the first tune
 * would otherwise be dropped by the first frontend initialisation.
 */
static inline void cxd2880_dbg_lna_bind(struct cxd2880_dbg_lna_state *state,
					struct cxd2880_tnrdmd *tnr_dmd)
{
	tnr_dmd->lna_thrs_tbl_air = state->enabled ? &state->tbl : NULL;
}

#endif /* CXD2880_DBG_LNA_H */
