/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Monotonic milliseconds, the unit the integration layer uses for its
 * timeout. The kernel API is expressed in nanoseconds internally; the
 * difference does not matter because every caller converts with
 * ktime_to_ms().
 */
#ifndef CXD2880_COMPAT_LINUX_KTIME_H
#define CXD2880_COMPAT_LINUX_KTIME_H

#include <linux/types.h>
#include <time.h>

typedef s64 ktime_t;

static inline ktime_t ktime_get(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return (s64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static inline ktime_t ktime_sub(ktime_t a, ktime_t b)
{
	return a - b;
}

static inline s64 ktime_to_ms(ktime_t t)
{
	return t / 1000;
}

static inline s64 ktime_to_us(ktime_t t)
{
	return t;
}

#endif
