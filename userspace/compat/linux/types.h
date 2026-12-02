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

/* The kernel UAPI spells the fixed-width types with two underscores. */
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef uint64_t __u64;
typedef int8_t __s8;
typedef int16_t __s16;
typedef int32_t __s32;
typedef int64_t __s64;

/* Little-endian field types: the host is little endian as well. */
#ifndef __linux__
typedef long long loff_t;
#endif
typedef u16 __le16;
typedef u32 __le32;
#define cpu_to_le16(x) ((__le16)(x))
#define cpu_to_le32(x) ((__le32)(x))
