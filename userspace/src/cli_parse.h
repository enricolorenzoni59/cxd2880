/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CXD2880_CLI_PARSE_H
#define CXD2880_CLI_PARSE_H

#include <stdint.h>

/* Parse "608M", "608MHz", "608000000" into Hz. Return 0 or -EINVAL. */
int cxd2880_parse_freq(const char *text, uint32_t *hz);

/* Parse "8M", "8MHz", "8000000" into Hz. Return 0 or -EINVAL. */
int cxd2880_parse_bw(const char *text, uint32_t *hz);

#endif
