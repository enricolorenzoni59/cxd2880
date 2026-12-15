// SPDX-License-Identifier: GPL-2.0
/*
 * Real-time scheduling helper shared by the CLI and the DVB shim.
 *
 * The tuner TS buffer holds about 1100 packets, ~68 ms at 24.7 Mbit/s, so a
 * normal-priority reader loses data when the system stalls. The helper asks
 * for SCHED_FIFO on the calling thread; without privilege it fails cleanly and
 * the caller keeps running at normal priority.
 */

#include <errno.h>
#include <stdio.h>

#include "cxd2880_rt.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

int main(void)
{
	int ret;

	/* Unset, empty or junk is rejected so the caller keeps its default. */
	CHECK(cxd2880_rt_priority_parse(NULL) == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("") == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("  ") == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("abc") == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("10x") == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("-1") == -EINVAL);
	CHECK(cxd2880_rt_priority_parse("100") == -EINVAL);

	/* Zero or the off/none words disable the priority request. */
	CHECK(cxd2880_rt_priority_parse("0") == 0);
	CHECK(cxd2880_rt_priority_parse("off") == 0);
	CHECK(cxd2880_rt_priority_parse("none") == 0);
	CHECK(cxd2880_rt_priority_parse("OFF") == 0);

	/* 1..99 is a valid SCHED_FIFO priority; surrounding spaces are fine. */
	CHECK(cxd2880_rt_priority_parse("1") == 1);
	CHECK(cxd2880_rt_priority_parse("10") == 10);
	CHECK(cxd2880_rt_priority_parse(" 99 \n") == 99);

	/* Invalid priorities never reach the scheduler call. */
	CHECK(cxd2880_rt_self(0) == -EINVAL);
	CHECK(cxd2880_rt_self(-1) == -EINVAL);
	CHECK(cxd2880_rt_self(100) == -EINVAL);

	/*
	 * A valid request either succeeds or fails with the kernel's refusal
	 * (EPERM without CAP_SYS_NICE) or is unsupported on this platform.
	 */
	ret = cxd2880_rt_self(10);
	CHECK(ret == 0 || ret == -EPERM || ret == -EACCES ||
	      ret == -ENOTSUP);

	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok: rt\n");
	return 0;
}
