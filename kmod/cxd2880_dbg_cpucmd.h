/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_cpucmd.h
 * Command parsing and result rendering for the debugfs cpucmd file.
 */

#ifndef CXD2880_DBG_CPUPCMD_H
#define CXD2880_DBG_CPUPCMD_H

#include <linux/kstrtox.h>
#include <linux/string.h>
#include <linux/types.h>

#include "cxd2880_dbg_cmd.h"
#include "cxd2880_dbg_status.h"

/* Bytes of the internal CPU mailbox read back after a command. */
#define CXD2880_DBG_CPUCMD_RESULT_SIZE 32

/* The RF level monitor waits about 2 ms; keep its value as the default. */
#define CXD2880_DBG_CPUCMD_WAIT_US 3000
#define CXD2880_DBG_CPUCMD_WAIT_MAX_US 100000

struct cxd2880_dbg_cpucmd_cmd {
	u8 b5b;
	u8 b5c;
	unsigned int wait_us;
};

/* The mailbox bytes of the last command, with its result. */
struct cxd2880_dbg_cpucmd_state {
	u8 res[CXD2880_DBG_CPUCMD_RESULT_SIZE];
	int ret;
};

/*
 * cxd2880_dbg_cpucmd_publish - publish the result of a command
 * @state: cached result, read back by the file
 * @ret: result of the mailbox read
 * @res: the bytes read; ignored when @ret is set
 * @ppos: file position of the open descriptor
 *
 * A descriptor that already read the previous reply sits at its end, so the
 * new one is invisible until the offset is rewound: every published result
 * restarts at the beginning.
 *
 * Return: @ret.
 */
static inline int cxd2880_dbg_cpucmd_publish(struct cxd2880_dbg_cpucmd_state *state,
					     int ret, const u8 *res,
					     loff_t *ppos)
{
	state->ret = ret;
	if (!ret && res)
		memcpy(state->res, res, sizeof(state->res));
	*ppos = 0;

	return ret;
}

/*
 * cxd2880_dbg_cpucmd_parse - parse one write() to the cpucmd file
 * @cmd: NUL-terminated command; whitespace is overwritten while parsing
 * @out: receives the command bytes and the wait
 *
 * Format: "<b5b> <b5c> [wait_us]", with the wait optional.
 *
 * Return: 0, or -EINVAL when the command is malformed.
 */
static inline int cxd2880_dbg_cpucmd_parse(char *cmd,
					   struct cxd2880_dbg_cpucmd_cmd *out)
{
	char *args = cmd, *token;

	token = cxd2880_dbg_arg(&args);
	if (!token || kstrtou8(token, 0, &out->b5b))
		return -EINVAL;
	token = cxd2880_dbg_arg(&args);
	if (!token || kstrtou8(token, 0, &out->b5c))
		return -EINVAL;

	out->wait_us = CXD2880_DBG_CPUCMD_WAIT_US;
	token = cxd2880_dbg_arg(&args);
	if (token) {
		if (kstrtouint(token, 0, &out->wait_us) ||
		    out->wait_us > CXD2880_DBG_CPUCMD_WAIT_MAX_US ||
		    cxd2880_dbg_arg(&args))
			return -EINVAL;
	}

	return 0;
}

/*
 * cxd2880_dbg_cpucmd_format - render the mailbox read back
 * @out: destination
 * @size: size of @out
 * @ret: result of the mailbox read; a non zero value prints "err=<ret>"
 * @res: the bytes read from the mailbox
 *
 * The success form is 32 space separated hex bytes and a newline.
 *
 * Return: the number of bytes written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_cpucmd_format(char *out, size_t size, int ret,
					    const u8 *res)
{
	static const char hex[] = "0123456789abcdef";
	unsigned int i;
	int pos;

	if (ret) {
		pos = cxd2880_dbg_put(out, size, 0, "err=");
		if (pos < 0)
			return pos;
		pos = cxd2880_dbg_put_long(out, size, pos, ret);
		if (pos < 0)
			return pos;

		return cxd2880_dbg_put(out, size, pos, "\n");
	}

	pos = 0;
	for (i = 0; i < CXD2880_DBG_CPUCMD_RESULT_SIZE; i++) {
		char byte[4];

		byte[0] = hex[res[i] >> 4];
		byte[1] = hex[res[i] & 0x0f];
		byte[2] = i + 1 == CXD2880_DBG_CPUCMD_RESULT_SIZE ? '\n' : ' ';
		byte[3] = '\0';
		pos = cxd2880_dbg_put(out, size, pos, byte);
		if (pos < 0)
			return pos;
	}

	return pos;
}

#endif /* CXD2880_DBG_CPUPCMD_H */
