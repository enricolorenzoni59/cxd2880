// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>

#include "cxd2880_ber_period.h"

static void test_dvbt_range(void)
{
	unsigned int guard, constellation, hierarchy, rate;

	/* Every combination the DVB-T tables can answer. */
	for (guard = 0; guard <= CXD2880_DVBT_GUARD_1_4; guard++)
		for (constellation = 0;
		     constellation <= CXD2880_DVBT_CONSTELLATION_64QAM;
		     constellation++)
			for (hierarchy = 0; hierarchy <= CXD2880_DVBT_HIERARCHY_4;
			     hierarchy++)
				for (rate = 0;
				     rate <= CXD2880_DVBT_CODERATE_7_8;
				     rate++)
					assert(cxd2880_ber_dvbt_in_range(guard,
									 constellation,
									 hierarchy,
									 rate,
									 rate));

	/* One step past each table is rejected, on either rate. */
	assert(!cxd2880_ber_dvbt_in_range(CXD2880_DVBT_GUARD_1_4 + 1, 0, 0, 0, 0));
	assert(!cxd2880_ber_dvbt_in_range(0,
					  CXD2880_DVBT_CONSTELLATION_64QAM + 1,
					  0, 0, 0));
	assert(!cxd2880_ber_dvbt_in_range(0, 0, CXD2880_DVBT_HIERARCHY_4 + 1, 0,
					  0));
	assert(!cxd2880_ber_dvbt_in_range(0, 0, 0,
					  CXD2880_DVBT_CODERATE_7_8 + 1, 0));
	assert(!cxd2880_ber_dvbt_in_range(0, 0, 0, 0,
					  CXD2880_DVBT_CODERATE_7_8 + 1));

	/* The reserved code rates are not rates at all. */
	assert(!cxd2880_ber_dvbt_in_range(0, 0, 0,
					  CXD2880_DVBT_CODERATE_RESERVED_5, 0));
}

static void test_dvbt2_range(void)
{
	unsigned int mode, guard;

	for (mode = 0; mode < CXD2880_BER_DVBT2_MODE_COUNT; mode++)
		for (guard = 0; guard < CXD2880_BER_DVBT2_GUARD_COUNT; guard++)
			assert(cxd2880_ber_dvbt2_in_range(mode, guard));

	assert(!cxd2880_ber_dvbt2_in_range(CXD2880_BER_DVBT2_MODE_COUNT, 0));
	assert(!cxd2880_ber_dvbt2_in_range(0, CXD2880_BER_DVBT2_GUARD_COUNT));
}

static void test_rates(void)
{
	assert(cxd2880_ber_rates_valid(1, 1, 1));
	assert(!cxd2880_ber_rates_valid(0, 1, 1));
	assert(!cxd2880_ber_rates_valid(1, 0, 1));
	assert(!cxd2880_ber_rates_valid(1, 1, 0));
	assert(!cxd2880_ber_rates_valid(0, 0, 0));
}

int main(void)
{
	test_dvbt_range();
	test_dvbt2_range();
	test_rates();
	puts("BER period guard tests passed.");
	return 0;
}
