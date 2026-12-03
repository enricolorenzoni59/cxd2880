/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CXD2880_TEST_LINUX_MATH64_H
#define CXD2880_TEST_LINUX_MATH64_H

#include <linux/types.h>

static inline s64 div_s64(s64 dividend, s32 divisor)
{
	return dividend / divisor;
}

#endif
