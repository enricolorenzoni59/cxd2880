/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_tscfg.h - internal helpers for the TS output configuration.
 *
 * cxd2880_ts_config_get()/set() are declared in the public header. The
 * parsers and formatters below are pure and shared with the CLI, so they can
 * be unit-tested on a host without a tuner.
 */

#ifndef CXD2880_TSCFG_H
#define CXD2880_TSCFG_H

#include <stddef.h>
#include <stdint.h>

#include "cxd2880.h"

/*
 * Parse an unsigned integer in decimal, hex (0x...) or octal (0...) form and
 * check it against the inclusive [min, max] range.
 *
 * Return: 0, -EINVAL for malformed input, or -ERANGE when it is out of range.
 */
int cxd2880_tscfg_parse_u32(const char *text, uint32_t min, uint32_t max,
			    uint32_t *out);

/* Parse one 13-bit PID. Return 0, -EINVAL or -ERANGE. */
int cxd2880_tscfg_parse_pid(const char *text, uint16_t *pid);

/*
 * Parse a TS clock selection. Accepts "full"/"half" (case-insensitive), the
 * nominal rates 27000000 and 13500000, and the decimal/hex register values
 * 0 and 1. Return 0 or -EINVAL.
 */
int cxd2880_tscfg_parse_clock(const char *text,
			      enum cxd2880_ts_clock_mode *mode);

/*
 * cxd2880_tscfg_format_table - render @cfg as human-readable key/value lines.
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_tscfg_format_table(const struct cxd2880_ts_config *cfg,
			       char *buf, size_t len);

/*
 * cxd2880_tscfg_format_json - render @cfg as one compact JSON object.
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_tscfg_format_json(const struct cxd2880_ts_config *cfg,
			      char *buf, size_t len);

#endif /* CXD2880_TSCFG_H */
