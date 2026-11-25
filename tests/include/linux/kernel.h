/* SPDX-License-Identifier: GPL-2.0-only */
/* Only ARRAY_SIZE is needed by the driver headers under test. */
#ifndef _LINUX_KERNEL_H
#define _LINUX_KERNEL_H

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

#endif /* _LINUX_KERNEL_H */
