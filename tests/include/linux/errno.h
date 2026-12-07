/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Linux errno values used by the instrumented sources and the fake SPI bus.
 *
 * The host header comes first: a test can include <errno.h> before this shim,
 * and every translation unit has to compare the same numbers. On Linux the
 * libc values match the kernel UAPI, so the fallbacks below only fill gaps on
 * other hosts.
 */
#include <errno.h>

#ifndef EIO
#define EIO 5
#endif
#ifndef EINVAL
#define EINVAL 22
#endif
#ifndef EAGAIN
#define EAGAIN 11
#endif
#ifndef ENOMEM
#define ENOMEM 12
#endif
#ifndef ENODEV
#define ENODEV 19
#endif
#ifndef ENOTTY
#define ENOTTY 25
#endif
#ifndef EBUSY
#define EBUSY 16
#endif
#ifndef ENODATA
#define ENODATA 61
#endif
#ifndef EOPNOTSUPP
#define EOPNOTSUPP 95
#endif
#ifndef ETIMEDOUT
#define ETIMEDOUT 110
#endif
#ifndef ECANCELED
#define ECANCELED 125
#endif
#ifndef ERANGE
#define ERANGE 34
#endif
