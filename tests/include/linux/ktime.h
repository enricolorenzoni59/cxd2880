/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Test clock in milliseconds: ktime_get() returns the value the test sets,
 * so the integration layer's timeout loop runs without waiting.
 */
#ifndef CXD2880_TEST_LINUX_KTIME_H
#define CXD2880_TEST_LINUX_KTIME_H

#include <linux/types.h>

typedef s64 ktime_t;

extern s64 cxd2880_test_ktime_ms;

static inline ktime_t ktime_get(void) { return cxd2880_test_ktime_ms; }
static inline ktime_t ktime_sub(ktime_t a, ktime_t b) { return a - b; }
static inline s64 ktime_to_ms(ktime_t t) { return t; }

#endif /* CXD2880_TEST_LINUX_KTIME_H */
