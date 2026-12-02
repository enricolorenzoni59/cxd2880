/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_diag.h - internal helpers for the diagnostic commands.
 *
 * The device functions are declared in the public header. The parsers and
 * formatters below are pure and shared with the CLI, so they can be
 * unit-tested on a host without a tuner.
 */

#ifndef CXD2880_DIAG_H
#define CXD2880_DIAG_H

#include <stddef.h>
#include <stdint.h>

#include "cxd2880.h"

/* Every register bank holds 256 bytes. */
#define CXD2880_REG_BANK_SIZE 0x100

/* Bytes per line in a register dump. */
#define CXD2880_REG_LINE_SIZE 16

/* One register write carries at most this many bytes. */
#define CXD2880_REG_POKE_MAX 16

/* rf_init1() defaults for stationary use. */
#define CXD2880_LNA_DEFAULT_OFF_ON 0x06
#define CXD2880_LNA_DEFAULT_ON_OFF 0x07

/* Number of air-table LNA threshold entries. */
#define CXD2880_LNA_AIR_ENTRIES 24

/* Parse "sys" or "dmd" into a register target. Return 0 or -EINVAL. */
int cxd2880_diag_parse_target(const char *name, enum cxd2880_reg_target *out);

/*
 * cxd2880_diag_parse_hex - parse a hex byte string.
 * @text: bytes separated by whitespace, commas or colons, with an optional
 *        "0x" prefix per token. A token may hold one byte (one or two hex
 *        digits) or several (an even number of hex digits).
 * @out: receives the bytes.
 * @max: capacity of @out.
 * @count: receives the number of bytes.
 *
 * Return: 0, -EINVAL on a malformed string, or -E2BIG when @out is too small.
 */
int cxd2880_diag_parse_hex(const char *text, uint8_t *out, size_t max,
			   size_t *count);

/*
 * cxd2880_diag_reg_format - render a register dump.
 *
 * Sixteen bytes per line, two lowercase hex digits separated by a space and
 * a newline at the end of every line. @buf is always NUL-terminated on
 * success.
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_diag_reg_format(char *buf, size_t len, const uint8_t *data,
			    size_t count);

/*
 * cxd2880_diag_cpu_format - render one mailbox result as one text line.
 *
 * The bytes are space separated on a single line terminated by a newline.
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_diag_cpu_format(char *buf, size_t len, const uint8_t *result,
			    size_t count);

/*
 * cxd2880_diag_cpu_format_json - render one mailbox result as JSON.
 *
 * Form: {"command":"0x1234","result":"00 11 ..."}\n
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_diag_cpu_format_json(char *buf, size_t len, uint16_t command,
				 const uint8_t *result, size_t count);

#endif /* CXD2880_DIAG_H */
