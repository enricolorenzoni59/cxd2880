/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_chip_id.h
 * Formatting for the debugfs chip_id file.
 */

#ifndef CXD2880_DBG_CHIP_ID_H
#define CXD2880_DBG_CHIP_ID_H

#include <linux/string.h>
#include <linux/types.h>

#include "cxd2880_tnrdmd.h"

/* "raw=0xXX valid=V\n", without the trailing NUL. */
#define CXD2880_DBG_CHIP_ID_LINE 17

/* The chip revisions this driver supports. */
static inline int cxd2880_dbg_chip_id_valid(u8 raw)
{
	return raw == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X ||
	       raw == CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11;
}

/*
 * cxd2880_dbg_chip_id_format - render the chip_id line
 * @out: destination, at least CXD2880_DBG_CHIP_ID_LINE + 1 bytes
 * @size: size of @out
 * @raw: value read from SYS bank 0x00 register 0xfd
 *
 * Return: the number of bytes written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_chip_id_format(char *out, size_t size, u8 raw)
{
	static const char hex[] = "0123456789abcdef";
	int pos = 0;

	if (size < (size_t)CXD2880_DBG_CHIP_ID_LINE + 1)
		return -EINVAL;

	memcpy(out, "raw=0x", 6);
	pos = 6;
	out[pos++] = hex[raw >> 4];
	out[pos++] = hex[raw & 0x0f];
	memcpy(out + pos, " valid=", 7);
	pos += 7;
	out[pos++] = cxd2880_dbg_chip_id_valid(raw) ? '1' : '0';
	out[pos++] = '\n';
	out[pos] = '\0';

	return pos;
}

#endif /* CXD2880_DBG_CHIP_ID_H */
