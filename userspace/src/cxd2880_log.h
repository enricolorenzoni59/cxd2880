/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_log.h - internal diagnostic logging.
 *
 * The public cxd2880_set_log_level()/cxd2880_get_log_level() live in
 * cxd2880.h. Library code uses these helpers so a message is only formatted
 * when the current level allows it. The default is CXD2880_LOG_ERROR.
 */

#ifndef CXD2880_LOG_H
#define CXD2880_LOG_H

#include "cxd2880.h"

void cxd2880_log_write(enum cxd2880_log_level level, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

#define cxd2880_log(level, ...) do { \
	if ((level) <= cxd2880_get_log_level()) \
		cxd2880_log_write((level), __VA_ARGS__); \
} while (0)

#define cxd2880_log_error(...) cxd2880_log(CXD2880_LOG_ERROR, __VA_ARGS__)
#define cxd2880_log_warn(...) cxd2880_log(CXD2880_LOG_WARN, __VA_ARGS__)
#define cxd2880_log_info(...) cxd2880_log(CXD2880_LOG_INFO, __VA_ARGS__)
#define cxd2880_log_debug(...) cxd2880_log(CXD2880_LOG_DEBUG, __VA_ARGS__)

#endif /* CXD2880_LOG_H */
