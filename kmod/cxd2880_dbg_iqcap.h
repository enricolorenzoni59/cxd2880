/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_iqcap.h
 * Command parsing and sample decoding for the debugfs iqcap file.
 */

#ifndef CXD2880_DBG_IQCAP_H
#define CXD2880_DBG_IQCAP_H

#include <linux/bitops.h>
#include <linux/kstrtox.h>
#include <linux/types.h>

#include "cxd2880_dbg_cmd.h"

/* Largest capture the file accepts, in samples. */
#define CXD2880_DBG_IQCAP_MAX 262144

/* One sample: nanoseconds since the first one, then I and Q. */
struct cxd2880_dbg_iqcap_rec {
	__le32 t_ns;
	__le16 i;
	__le16 q;
};

/*
 * cxd2880_dbg_iqcap_s12 - decode a 12-bit two's complement sample
 * @hi: first byte; only its low nibble belongs to the sample
 * @lo: second byte
 */
static inline s16 cxd2880_dbg_iqcap_s12(u8 hi, u8 lo)
{
	return (s16)sign_extend32(((hi & 0x0f) << 8) | lo, 11);
}

/*
 * cxd2880_dbg_iqcap_decode - fill one record from a monitor read
 * @rec: destination record
 * @t_ns: nanoseconds since the first sample
 * @d: the four bytes read from the monitor
 */
static inline void cxd2880_dbg_iqcap_decode(struct cxd2880_dbg_iqcap_rec *rec,
					    u32 t_ns, const u8 *d)
{
	rec->t_ns = cpu_to_le32(t_ns);
	rec->i = cpu_to_le16(cxd2880_dbg_iqcap_s12(d[0], d[1]));
	rec->q = cpu_to_le16(cxd2880_dbg_iqcap_s12(d[2], d[3]));
}

/*
 * cxd2880_dbg_iqcap_parse - parse the number of samples to capture
 * @cmd: NUL-terminated command; whitespace is overwritten while parsing
 * @count: receives the sample count
 *
 * The accepted range is 1..CXD2880_DBG_IQCAP_MAX, in the usual bases.
 *
 * Return: 0, or -EINVAL when the command is malformed.
 */
static inline int cxd2880_dbg_iqcap_parse(char *cmd, unsigned int *count)
{
	char *args = cmd, *token;

	token = cxd2880_dbg_arg(&args);
	if (!token || kstrtouint(token, 0, count) || !*count ||
	    *count > CXD2880_DBG_IQCAP_MAX || cxd2880_dbg_arg(&args))
		return -EINVAL;

	return 0;
}

#endif /* CXD2880_DBG_IQCAP_H */
