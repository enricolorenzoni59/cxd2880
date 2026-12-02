/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/types.h>

/* Sign extend a @value of @index+1 bits, as the kernel does. */
static inline s32 sign_extend32(u32 value, int index)
{
	u8 shift = 31 - index;

	return (s32)(value << shift) >> shift;
}
