/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CXD2880_CLI_PARSE_H
#define CXD2880_CLI_PARSE_H

#include <stddef.h>
#include <stdint.h>

#include "cxd2880.h"

/* Parse "608M", "608MHz", "608000000" into Hz. Return 0 or -EINVAL. */
int cxd2880_parse_freq(const char *text, uint32_t *hz);

/* Parse "8M", "8MHz", "8000000" into Hz. Return 0 or -EINVAL. */
int cxd2880_parse_bw(const char *text, uint32_t *hz);

/*
 * Parse a channel list such as "21-24,30,36-38" into centre frequencies.
 * @band is "uhf" or "vhf3". Return 0 and set @count, or a negative errno.
 */
int cxd2880_parse_channels(const char *text, const char *band,
			   uint32_t *out, size_t max, size_t *count);

/*
 * Parse a log level name or number: none, error, warn, info, debug, or
 * 0..4. Return 0 and set @level, or -EINVAL.
 */
int cxd2880_parse_log_level(const char *text, enum cxd2880_log_level *level);

/*
 * Parse an LNA threshold pair. Both values are required and range 0..255;
 * @off_on is the off-to-on threshold and @on_off the on-to-off one.
 * Return 0, or -EINVAL.
 */
int cxd2880_parse_lna_pair(const char *off_on, const char *on_off,
			   unsigned int *off, unsigned int *on);

#endif
