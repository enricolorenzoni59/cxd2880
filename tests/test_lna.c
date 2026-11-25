// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_lna.h"

static int parse(const char *command, struct cxd2880_dbg_lna_values *values,
		 int *is_default)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%s", command);
	memset(values, 0, sizeof(*values));
	*is_default = 0;

	return cxd2880_dbg_lna_parse(buf, values, is_default);
}

static void check_custom(const char *command, unsigned int off_on,
			 unsigned int on_off)
{
	struct cxd2880_dbg_lna_values values;
	int is_default;

	assert(parse(command, &values, &is_default) == 0);
	assert(!is_default);
	assert(values.off_on == off_on);
	assert(values.on_off == on_off);
}

static void check_default(const char *command)
{
	struct cxd2880_dbg_lna_values values;
	int is_default;

	assert(parse(command, &values, &is_default) == 0);
	assert(is_default);
	assert(values.off_on == CXD2880_DBG_LNA_DEFAULT_OFF_ON);
	assert(values.on_off == CXD2880_DBG_LNA_DEFAULT_ON_OFF);
}

static void check_invalid(const char *command)
{
	struct cxd2880_dbg_lna_values values;
	int is_default;

	assert(parse(command, &values, &is_default) == -EINVAL);
}

static void test_state(void)
{
	struct cxd2880_dbg_lna_state state = { 0 };
	const struct cxd2880_dbg_lna_values custom = { 8, 9 };
	const struct cxd2880_dbg_lna_values defaults = {
		CXD2880_DBG_LNA_DEFAULT_OFF_ON,
		CXD2880_DBG_LNA_DEFAULT_ON_OFF,
	};
	struct cxd2880_tnrdmd dmd;
	unsigned int i;
	unsigned int entries = ARRAY_SIZE(state.tbl.thrs);

	/* Without an override a create leaves the SDK table in place. */
	memset(&dmd, 0, sizeof(dmd));
	cxd2880_dbg_lna_bind(&state, &dmd);
	assert(!dmd.lna_thrs_tbl_air);

	cxd2880_dbg_lna_apply(&state, &custom, 0);
	assert(state.enabled);
	assert(entries == 24);
	for (i = 0; i < entries; i++) {
		assert(state.tbl.thrs[i].off_on == 8);
		assert(state.tbl.thrs[i].on_off == 9);
	}

	/*
	 * cxd2880_tnrdmd_create() zeroes the tuner, so an override written
	 * before the first tune survives only if it is bound again after it.
	 */
	memset(&dmd, 0, sizeof(dmd));
	cxd2880_dbg_lna_bind(&state, &dmd);
	assert(dmd.lna_thrs_tbl_air == &state.tbl);

	/* "default" clears the override and a later create must not restore it. */
	cxd2880_dbg_lna_apply(&state, &defaults, 1);
	assert(!state.enabled);
	assert(state.tbl.thrs[0].off_on == CXD2880_DBG_LNA_DEFAULT_OFF_ON);
	assert(state.tbl.thrs[0].on_off == CXD2880_DBG_LNA_DEFAULT_ON_OFF);
	memset(&dmd, 0, sizeof(dmd));
	cxd2880_dbg_lna_bind(&state, &dmd);
	assert(!dmd.lna_thrs_tbl_air);
}

int main(void)
{
	check_default("default");
	check_default("default\n");
	check_default("  default \t\r\n");

	check_custom("6 7", 6, 7);
	check_custom("0x06 0x07", 6, 7);
	check_custom("010 011", 8, 9);
	check_custom("255 255", 255, 255);
	check_custom("0 0", 0, 0);
	check_custom("6\t7\r\n", 6, 7);

	check_invalid("");
	check_invalid("   ");
	check_invalid("default 6");
	check_invalid("6");
	check_invalid("6 7 8");
	check_invalid("256 7");
	check_invalid("6 256");
	check_invalid("-1 7");
	check_invalid("6 x");
	check_invalid("0x100 7");
	check_invalid("DEFAULT");

	test_state();

	puts("lna_thrs parsing tests passed.");
	return 0;
}
