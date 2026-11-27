/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_tsraw.h
 * Command parsing and capture accounting for the debugfs tsraw file.
 */

#ifndef CXD2880_DBG_TSRAW_H
#define CXD2880_DBG_TSRAW_H

#include <linux/kstrtox.h>
#include <linux/types.h>

#include "cxd2880_dbg_cmd.h"

/* Largest capture the file accepts, in bytes. */
#define CXD2880_DBG_TSRAW_MAX (4 * 1024 * 1024)

/*
 * cxd2880_dbg_tsraw_parse - parse the number of bytes to capture
 * @cmd: NUL-terminated command; whitespace is overwritten while parsing
 * @want: receives the byte count
 *
 * The accepted range is 1..CXD2880_DBG_TSRAW_MAX, in the usual bases.
 *
 * Return: 0, or -EINVAL when the command is malformed.
 */
static inline int cxd2880_dbg_tsraw_parse(char *cmd, u32 *want)
{
	char *args = cmd, *token;
	unsigned int n;

	token = cxd2880_dbg_arg(&args);
	if (!token || kstrtouint(token, 0, &n) || !n ||
	    n > CXD2880_DBG_TSRAW_MAX || cxd2880_dbg_arg(&args))
		return -EINVAL;

	*want = n;

	return 0;
}

/*
 * cxd2880_dbg_tsraw_take - bytes of this block that belong to the capture
 * @want: bytes the capture asked for, 0 while disarmed
 * @have: bytes already captured
 * @block: bytes about to be handed to the demux
 *
 * Return: how many bytes of @block to copy, from @block's start.
 */
static inline u32 cxd2880_dbg_tsraw_take(u32 want, u32 have, u32 block)
{
	u32 left;

	if (!want || have >= want)
		return 0;
	left = want - have;

	return block < left ? block : left;
}

#endif /* CXD2880_DBG_TSRAW_H */
