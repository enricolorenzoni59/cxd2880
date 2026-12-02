/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CXD2880_COMPAT_LINUX_ERRNO_H
#define CXD2880_COMPAT_LINUX_ERRNO_H

/*
 * On Linux the kernel errno header is the system one. Including it through
 * include_next matters: glibc's <errno.h> pulls <linux/errno.h> in and expects
 * the real constants, so a stand-in that only includes <errno.h> would leave
 * EINVAL and friends undefined.
 */
#if defined(__linux__)
#include_next <linux/errno.h>
#else
#include <errno.h>
#endif

#endif
