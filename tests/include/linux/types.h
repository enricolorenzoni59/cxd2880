/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t s8;
typedef uint64_t u64;
typedef int64_t s64;
typedef signed short s16;
typedef int32_t s32;

/* Little-endian field types: the host is little endian as well. */
typedef long long loff_t;
typedef u16 __le16;
typedef u32 __le32;
#define cpu_to_le16(x) ((__le16)(x))
#define cpu_to_le32(x) ((__le32)(x))
