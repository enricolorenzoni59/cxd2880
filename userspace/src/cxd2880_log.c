// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_log.c - library diagnostic log level.
 *
 * The level is process wide and only gates messages the library itself writes
 * to stderr. It is deliberately independent of the kernel driver's debugfs
 * knobs. A level outside the enum is clamped to the nearest valid one so a
 * caller cannot silence the library by passing a huge number.
 */

#include <stdarg.h>
#include <stdio.h>

#include "cxd2880.h"
#include "cxd2880_log.h"

static enum cxd2880_log_level cxd2880_log_level = CXD2880_LOG_ERROR;

void cxd2880_set_log_level(enum cxd2880_log_level level)
{
	if (level < CXD2880_LOG_NONE)
		level = CXD2880_LOG_NONE;
	if (level > CXD2880_LOG_DEBUG)
		level = CXD2880_LOG_DEBUG;
	cxd2880_log_level = level;
}

enum cxd2880_log_level cxd2880_get_log_level(void)
{
	return cxd2880_log_level;
}

void cxd2880_log_write(enum cxd2880_log_level level, const char *fmt, ...)
{
	va_list ap;

	if (!fmt || level > cxd2880_log_level || level <= CXD2880_LOG_NONE)
		return;

	va_start(ap, fmt);
	fputs("cxd2880: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}
