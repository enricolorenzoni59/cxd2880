/* SPDX-License-Identifier: GPL-2.0-only */
/* The upstream common header includes delay.h. These units use no delays. */
static inline void usleep_range(unsigned long min, unsigned long max)
{
	(void)min;
	(void)max;
}
static inline void msleep(unsigned int ms) { (void)ms; }
