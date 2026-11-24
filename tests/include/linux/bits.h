/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>

/* The tested driver uses GENMASK only for bit positions 0 through 31. */
#define GENMASK(high, low) ((UINT32_MAX << (low)) & (UINT32_MAX >> (31 - (high))))
