/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CXD2880_COMPAT_LINUX_DELAY_H
#define CXD2880_COMPAT_LINUX_DELAY_H

#include <time.h>

static inline void cxd2880_compat_sleep_us(unsigned long us)
{
	struct timespec ts = {
		.tv_sec = (time_t)(us / 1000000UL),
		.tv_nsec = (long)((us % 1000000UL) * 1000UL),
	};

	nanosleep(&ts, NULL);
}

static inline void usleep_range(unsigned long min, unsigned long max)
{
	(void)max;
	cxd2880_compat_sleep_us(min);
}

static inline void msleep(unsigned int ms)
{
	cxd2880_compat_sleep_us((unsigned long)ms * 1000UL);
}

static inline void mdelay(unsigned long ms)
{
	cxd2880_compat_sleep_us(ms * 1000UL);
}

#endif
