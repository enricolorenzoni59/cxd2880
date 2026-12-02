/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * On Linux the full DVB frontend UAPI is the system one. The tuner core only
 * includes this header for the enum values, but the userspace DVB frontend in
 * this tree needs the real structs and ioctl numbers.
 */
#ifndef CXD2880_COMPAT_LINUX_DVB_FRONTEND_H
#define CXD2880_COMPAT_LINUX_DVB_FRONTEND_H

#if defined(__linux__)
#include_next <linux/dvb/frontend.h>
#else

enum fe_status {
	FE_NONE = 0x00,
	FE_HAS_SIGNAL = 0x01,
	FE_HAS_CARRIER = 0x02,
	FE_HAS_VITERBI = 0x04,
	FE_HAS_SYNC = 0x08,
	FE_HAS_LOCK = 0x10,
	FE_TIMEDOUT = 0x20,
	FE_REINIT = 0x40,
};

enum fe_delivery_system {
	SYS_UNDEFINED = 0,
	SYS_DVBC_ANNEX_A = 1,
	SYS_DVBT = 3,
	SYS_DVBT2 = 16,
};

#endif
#endif
