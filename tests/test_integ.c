// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_integ.h"

/* Controllable clock, in milliseconds, so the timeout loop runs instantly. */
s64 cxd2880_test_ktime_ms;

static int init1_result;
static int check_result;
static int check_complete_on;
static int check_advance_ms;
static int init2_result;
static int init1_calls;
static int check_calls;
static int init2_calls;

int cxd2880_tnrdmd_init1(struct cxd2880_tnrdmd *tnr_dmd)
{
	(void)tnr_dmd;
	init1_calls++;
	return init1_result;
}

int cxd2880_tnrdmd_check_internal_cpu_status(struct cxd2880_tnrdmd *tnr_dmd,
					     u8 *cpu_task_completed)
{
	(void)tnr_dmd;
	check_calls++;
	cxd2880_test_ktime_ms += check_advance_ms;
	*cpu_task_completed = check_calls >= check_complete_on;
	return check_result;
}

int cxd2880_tnrdmd_init2(struct cxd2880_tnrdmd *tnr_dmd)
{
	(void)tnr_dmd;
	init2_calls++;
	return init2_result;
}

static void reset_stubs(void)
{
	init1_result = 0;
	check_result = 0;
	check_complete_on = 1;
	check_advance_ms = 0;
	init2_result = 0;
	init1_calls = 0;
	check_calls = 0;
	init2_calls = 0;
	cxd2880_test_ktime_ms = 0;
}

static void test_init(void)
{
	struct cxd2880_tnrdmd tnr_dmd;

	memset(&tnr_dmd, 0, sizeof(tnr_dmd));

	reset_stubs();
	assert(cxd2880_integ_init(NULL) == -EINVAL);

	reset_stubs();
	init1_result = -EIO;
	assert(cxd2880_integ_init(&tnr_dmd) == -EIO);
	assert(init1_calls == 1);
	assert(check_calls == 0);

	reset_stubs();
	check_result = -EIO;
	assert(cxd2880_integ_init(&tnr_dmd) == -EIO);
	assert(check_calls == 1);
	assert(init2_calls == 0);

	reset_stubs();
	init2_result = -EIO;
	assert(cxd2880_integ_init(&tnr_dmd) == -EIO);
	assert(init2_calls == 1);

	/* Completes on the first poll. */
	reset_stubs();
	assert(cxd2880_integ_init(&tnr_dmd) == 0);
	assert(check_calls == 1);
	assert(init2_calls == 1);

	/* Polls twice without reaching the timeout. */
	reset_stubs();
	check_complete_on = 2;
	assert(cxd2880_integ_init(&tnr_dmd) == 0);
	assert(check_calls == 2);
	assert(init2_calls == 1);

	/* Never completes: the clock passes the timeout. */
	reset_stubs();
	check_complete_on = 1000;
	check_advance_ms = 600;
	assert(cxd2880_integ_init(&tnr_dmd) == -ETIMEDOUT);
	assert(check_calls == 1);
	assert(init2_calls == 0);
}

static void test_cancel(void)
{
	struct cxd2880_tnrdmd tnr_dmd;

	memset(&tnr_dmd, 0, sizeof(tnr_dmd));

	assert(cxd2880_integ_cancel(NULL) == -EINVAL);
	assert(cxd2880_integ_cancel(&tnr_dmd) == 0);
	assert(cxd2880_integ_check_cancellation(NULL) == -EINVAL);
	assert(cxd2880_integ_check_cancellation(&tnr_dmd) == -ECANCELED);

	tnr_dmd.cancel.counter = 0;
	assert(cxd2880_integ_check_cancellation(&tnr_dmd) == 0);
}

int main(void)
{
	test_init();
	test_cancel();
	puts("Integration layer tests passed.");
	return 0;
}
