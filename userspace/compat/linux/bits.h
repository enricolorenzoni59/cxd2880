/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>

/* The tested driver uses GENMASK only for bit positions 0 through 31. */
#define GENMASK(high, low) ((UINT32_MAX << (low)) & (UINT32_MAX >> (31 - (high))))

#ifndef BIT
#define BIT(nr) (1UL << (nr))
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#endif
