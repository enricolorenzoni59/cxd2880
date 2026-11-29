/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_log.h
 * Level of the messages that run once per tune, lock or status read.
 */

#ifndef CXD2880_LOG_H
#define CXD2880_LOG_H

/*
 * cxd2880_op_log - log a per-operation message
 * @on: the tune_log module parameter
 * @dev: device the message belongs to
 * @fmt: printf format, then its arguments
 *
 * Tvheadend tunes continuously while it scans, so these messages are
 * dev_dbg by default and stay out of the ring buffer. Raspberry Pi OS
 * builds its kernel without CONFIG_DYNAMIC_DEBUG, which compiles dev_dbg
 * out: setting tune_log prints the same text at info level instead.
 */
#define cxd2880_op_log(on, dev, fmt, ...)				\
	do {								\
		if (on)							\
			dev_info(dev, fmt, ##__VA_ARGS__);		\
		else							\
			dev_dbg(dev, fmt, ##__VA_ARGS__);		\
	} while (0)

#endif /* CXD2880_LOG_H */
