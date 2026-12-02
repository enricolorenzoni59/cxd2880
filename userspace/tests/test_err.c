// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the DVB-T BER period arithmetic. */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dvbt.h"
#include "cxd2880_err.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static struct cxd2880_dvbt_tpsinfo tps(enum cxd2880_dvbt_hierarchy h,
				       enum cxd2880_dvbt_constellation c,
				       enum cxd2880_dvbt_guard g,
				       enum cxd2880_dvbt_coderate hp,
				       enum cxd2880_dvbt_coderate lp)
{
	struct cxd2880_dvbt_tpsinfo t;

	memset(&t, 0, sizeof(t));
	t.hierarchy = h;
	t.constellation = c;
	t.guard = g;
	t.rate_hp = hp;
	t.rate_lp = lp;
	return t;
}

static void check_non_hierarchy(void)
{
	struct cxd2880_dvbt_tpsinfo t =
		tps(CXD2880_DVBT_HIERARCHY_NON, CXD2880_DVBT_CONSTELLATION_64QAM,
		    CXD2880_DVBT_GUARD_1_32, CXD2880_DVBT_CODERATE_2_3,
		    CXD2880_DVBT_CODERATE_1_2);
	struct cxd2880_ber_periods p;
	int ret;

	ret = cxd2880_dvbt_ber_periods(&t, 8, 0, &p);
	CHECK(ret == 0);
	CHECK(p.pre_ms == 681);
	CHECK(p.post_ms == 511);
	CHECK(p.block_ms == 584);
	CHECK(p.vber_period == 2);
	CHECK(p.bern_period == 13);
	CHECK(p.per_mes == 13);
}

static void check_high_priority_short_period(void)
{
	struct cxd2880_dvbt_tpsinfo t =
		tps(CXD2880_DVBT_HIERARCHY_1, CXD2880_DVBT_CONSTELLATION_64QAM,
		    CXD2880_DVBT_GUARD_1_32, CXD2880_DVBT_CODERATE_2_3,
		    CXD2880_DVBT_CODERATE_1_2);
	struct cxd2880_ber_periods p;
	int ret;

	/* Below 8192 bit/s the kernel forces the conservative VBER period. */
	ret = cxd2880_dvbt_ber_periods(&t, 8, 0, &p);
	CHECK(ret == 0);
	CHECK(p.pre_ms == 32);
	CHECK(p.vber_period == 0);
	CHECK(p.post_ms == 766);
	CHECK(p.bern_period == 12);
	CHECK(p.block_ms == 875);
	CHECK(p.per_mes == 12);
}

static void check_rejects(void)
{
	struct cxd2880_dvbt_tpsinfo t =
		tps(CXD2880_DVBT_HIERARCHY_NON, CXD2880_DVBT_CONSTELLATION_64QAM,
		    CXD2880_DVBT_GUARD_1_32, CXD2880_DVBT_CODERATE_2_3,
		    CXD2880_DVBT_CODERATE_1_2);
	struct cxd2880_ber_periods p;

	CHECK(cxd2880_dvbt_ber_periods(NULL, 8, 0, &p) == -EINVAL);
	CHECK(cxd2880_dvbt_ber_periods(&t, 8, 0, NULL) == -EINVAL);
	CHECK(cxd2880_dvbt_ber_periods(&t, 0, 0, &p) == -EINVAL);
	CHECK(cxd2880_dvbt_ber_periods(&t, 8, 0, &p) == 0);

	t.constellation = CXD2880_DVBT_CONSTELLATION_RESERVED_3;
	CHECK(cxd2880_dvbt_ber_periods(&t, 8, 0, &p) == -EINVAL);
}

static void check_defaults(void)
{
	struct cxd2880_ber_periods p;

	memset(&p, 0, sizeof(p));
	cxd2880_ber_periods_default(&p);
	CHECK(p.pre_ms == 1000);
	CHECK(p.post_ms == 1000);
	CHECK(p.block_ms == 1000);
	CHECK(p.vber_period == 0);
	CHECK(p.bern_period == 0);
	CHECK(p.per_mes == 8);

	memset(&p, 0xff, sizeof(p));
	cxd2880_ber_periods_default(&p);
	CHECK(p.pre_ms == 1000);
	cxd2880_ber_periods_default(NULL);
}

int main(void)
{
	check_non_hierarchy();
	check_high_priority_short_period();
	check_rejects();
	check_defaults();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: err\n");
	return 0;
}
