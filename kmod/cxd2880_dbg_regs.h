/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_regs.h
 * Command parsing and dump formatting for the debugfs register file.
 *
 * Nothing here talks to the device, so tests/ builds the same code for the
 * host and runs it under the userspace sanitizers. Host builds must provide
 * kstrtou8() and kstrtou16() with the kernel semantics; tests/kernel_shim.h
 * does that.
 */

#ifndef CXD2880_DBG_REGS_H
#define CXD2880_DBG_REGS_H

#ifdef CXD2880_DBG_REGS_HOST

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;

/* Keep the order in sync with enum cxd2880_io_tgt in cxd2880_io.h. */
enum cxd2880_io_tgt {
	CXD2880_IO_TGT_SYS,
	CXD2880_IO_TGT_DMD
};

#else

#include <linux/kstrtox.h>
#include <linux/types.h>

#include "cxd2880_io.h"

#endif

/* Every register bank holds 256 bytes. */
#define CXD2880_REG_BANK_SIZE 0x100

/* A single "w" command writes at most 16 bytes. */
#define CXD2880_REG_POKE_MAX 16

/* Bytes per line in a dump. */
#define CXD2880_REG_LINE_SIZE 16

/* Two hex digits and a separator per byte, without the trailing NUL. */
#define CXD2880_REG_DUMP_SIZE (CXD2880_REG_BANK_SIZE * 3)

struct cxd2880_dbg_regs_request {
	enum cxd2880_io_tgt tgt;
	u8 bank;
	u8 addr;
	u16 len;
};

struct cxd2880_dbg_regs_poke {
	u8 data[CXD2880_REG_POKE_MAX];
	unsigned int len;
};

/*
 * Split off the next non-empty token. @args is advanced past it; NULL means
 * the string is exhausted.
 */
static inline char *cxd2880_dbg_regs_arg(char **args)
{
	char *token;

	while ((token = strsep(args, " \t\r\n")))
		if (*token)
			return token;

	return NULL;
}

/*
 * cxd2880_dbg_regs_parse - parse one write() to the regs file
 * @cmd: NUL-terminated command; whitespace is overwritten while parsing
 * @req: receives target, bank and address, and the length for a read
 * @poke: receives the bytes of a register write
 * @is_poke: set when the command writes registers instead of selecting a dump
 *
 * Formats: "<sys|dmd> <bank> <addr> <len>" for a read and
 * "w <sys|dmd> <bank> <addr> <byte>..." for a write.
 *
 * Return: 0, or -EINVAL when the command is malformed.
 */
static inline int cxd2880_dbg_regs_parse(char *cmd,
					 struct cxd2880_dbg_regs_request *req,
					 struct cxd2880_dbg_regs_poke *poke,
					 bool *is_poke)
{
	char *args = cmd, *token;
	unsigned int n = 0;
	u8 bank, addr;

	token = cxd2880_dbg_regs_arg(&args);
	if (!token)
		return -EINVAL;
	*is_poke = !strcmp(token, "w");
	if (*is_poke)
		token = cxd2880_dbg_regs_arg(&args);
	if (!token)
		return -EINVAL;
	if (!strcmp(token, "sys"))
		req->tgt = CXD2880_IO_TGT_SYS;
	else if (!strcmp(token, "dmd"))
		req->tgt = CXD2880_IO_TGT_DMD;
	else
		return -EINVAL;

	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou8(token, 0, &bank))
		return -EINVAL;
	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou8(token, 0, &addr))
		return -EINVAL;
	req->bank = bank;
	req->addr = addr;

	if (*is_poke) {
		while ((token = cxd2880_dbg_regs_arg(&args))) {
			if (n == CXD2880_REG_POKE_MAX ||
			    kstrtou8(token, 0, &poke->data[n]))
				return -EINVAL;
			n++;
		}
		if (!n || n > (unsigned int)(CXD2880_REG_BANK_SIZE - addr))
			return -EINVAL;
		poke->len = n;
		return 0;
	}

	token = cxd2880_dbg_regs_arg(&args);
	if (!token || kstrtou16(token, 0, &req->len) ||
	    !req->len || req->len > CXD2880_REG_BANK_SIZE - addr ||
	    cxd2880_dbg_regs_arg(&args))
		return -EINVAL;

	return 0;
}

/*
 * cxd2880_dbg_regs_format - render a dump the way the regs file shows it
 * @out: destination, at least @size bytes
 * @size: size of @out
 * @data: registers to render
 * @len: number of registers, at most CXD2880_REG_BANK_SIZE
 *
 * Sixteen registers per line, two lowercase hex digits each, separated by
 * spaces and terminated by a newline.
 *
 * Return: the number of bytes written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_regs_format(char *out, size_t size,
					  const u8 *data, unsigned int len)
{
	static const char hex[] = "0123456789abcdef";
	unsigned int i, pos = 0;

	if (len > CXD2880_REG_BANK_SIZE)
		return -EINVAL;
	if (size < (size_t)len * 3 + 1)
		return -EINVAL;

	for (i = 0; i < len; i++) {
		bool last = i % CXD2880_REG_LINE_SIZE ==
				CXD2880_REG_LINE_SIZE - 1 || i + 1 == len;

		out[pos++] = hex[data[i] >> 4];
		out[pos++] = hex[data[i] & 0x0f];
		out[pos++] = last ? '\n' : ' ';
	}
	out[pos] = '\0';

	return pos;
}

#endif /* CXD2880_DBG_REGS_H */
