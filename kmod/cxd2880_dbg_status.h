/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dbg_status.h
 * key=value formatting for the debugfs status file.
 */

#ifndef CXD2880_DBG_STATUS_H
#define CXD2880_DBG_STATUS_H

#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>

#include "cxd2880_dvbt2.h"

#define CXD2880_DBG_MIN_INTERVAL_MS 200

/* Append @text at @pos; returns the new position or -EINVAL when it fits not. */
static inline int cxd2880_dbg_put(char *out, size_t size, int pos,
				  const char *text)
{
	size_t len = strlen(text);

	if (pos < 0 || (size_t)pos + len >= size)
		return -EINVAL;
	memcpy(out + pos, text, len + 1);

	return pos + (int)len;
}

static inline int cxd2880_dbg_put_long(char *out, size_t size, int pos,
				       long val)
{
	char tmp[21];
	unsigned long mag;
	int n = 0;

	if (val < 0) {
		pos = cxd2880_dbg_put(out, size, pos, "-");
		mag = -(unsigned long)val;
	} else {
		mag = (unsigned long)val;
	}
	if (pos < 0)
		return pos;

	do {
		tmp[n++] = (char)('0' + mag % 10);
		mag /= 10;
	} while (mag);

	while (n) {
		char digit[2];

		digit[0] = tmp[--n];
		digit[1] = '\0';
		pos = cxd2880_dbg_put(out, size, pos, digit);
		if (pos < 0)
			return pos;
	}

	return pos;
}

/*
 * cxd2880_dbg_kv_format - render one "key=value" line
 * @out: destination
 * @size: size of @out
 * @key: key name
 * @ret: result of the monitor call; a non zero value prints "na"
 * @val: value to print, ignored when @ret is set
 *
 * Return: the number of bytes written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_kv_format(char *out, size_t size,
					const char *key, int ret, long val)
{
	int pos = cxd2880_dbg_put(out, size, 0, key);

	if (pos < 0)
		return pos;
	if (ret)
		return cxd2880_dbg_put(out, size, pos, "=na\n");

	pos = cxd2880_dbg_put(out, size, pos, "=");
	if (pos < 0)
		return pos;
	pos = cxd2880_dbg_put_long(out, size, pos, val);
	if (pos < 0)
		return pos;

	return cxd2880_dbg_put(out, size, pos, "\n");
}

/*
 * cxd2880_dbg_status_claim - reserve the next status snapshot slot
 * @now_ms: monotonic time in milliseconds
 * @last_ms: slot taken by the previous snapshot; updated when this call wins
 * @interval_ms: minimum distance between two snapshots
 *
 * The caller must hold the device lock around this call: the check and the
 * update have to be one step, or concurrent readers all see the same expired
 * slot and take back-to-back snapshots.
 *
 * Return: 0 when the caller may read now, otherwise the milliseconds to wait.
 */
static inline s64 cxd2880_dbg_status_claim(s64 now_ms, s64 *last_ms,
					   s64 interval_ms)
{
	s64 wait_ms = interval_ms - (now_ms - *last_ms);

	if (wait_ms > 0)
		return wait_ms;
	*last_ms = now_ms;

	return 0;
}

/* One "key=value" line of a status block. */
struct cxd2880_dbg_field {
	const char *key;
	int ret;
	long val;
};

/*
 * cxd2880_dbg_fields_format - render a block of "key=value" lines
 * @out: destination
 * @size: size of @out
 * @fields: lines to render
 * @count: number of lines
 *
 * Return: the number of bytes written, or -EINVAL when @out is too small.
 */
static inline int cxd2880_dbg_fields_format(char *out, size_t size,
					    const struct cxd2880_dbg_field *fields,
					    unsigned int count)
{
	unsigned int i;
	int pos = 0;

	for (i = 0; i < count; i++) {
		int n = cxd2880_dbg_kv_format(out + pos, size - (size_t)pos,
					      fields[i].key, fields[i].ret,
					      fields[i].val);

		if (n < 0)
			return n;
		pos += n;
	}

	return pos;
}

/*
 * The blocks whose reads take the tuner lock or many registers: the fast
 * snapshot leaves them out and keeps the cheap counters.
 */
enum cxd2880_dbg_status_block {
	CXD2880_DBG_STATUS_MUX,
	CXD2880_DBG_STATUS_QUALITY,
	CXD2880_DBG_STATUS_SSI,
};

static inline bool
cxd2880_dbg_status_block_locked(enum cxd2880_dbg_status_block block)
{
	static const bool locked[] = {
		[CXD2880_DBG_STATUS_MUX] = true,
		[CXD2880_DBG_STATUS_QUALITY] = true,
		[CXD2880_DBG_STATUS_SSI] = true,
	};

	return locked[block];
}

/*
 * cxd2880_dbg_status_wanted - is this block part of the snapshot?
 * @block: block being emitted
 * @fast: the caller asked for the fast snapshot
 */
static inline bool cxd2880_dbg_status_wanted(enum cxd2880_dbg_status_block block,
					     bool fast)
{
	return !fast || !cxd2880_dbg_status_block_locked(block);
}

/* The four readings DVB-T and DVB-T2 report with the same names. */
struct cxd2880_dbg_status_common {
	int carrier_ret;
	long carrier_hz;
	int sampling_ret;
	long sampling_ppm;
	int snr_ret;
	long snr_mdb;
	int pen_ret;
	long packet_errors;
};

/*
 * cxd2880_dbg_status_fill_common - build the shared field lines
 * @fields: room for four entries
 * @common: results and values of the four monitor reads
 *
 * Return: the number of fields written.
 */
static inline unsigned int
cxd2880_dbg_status_fill_common(struct cxd2880_dbg_field *fields,
			       const struct cxd2880_dbg_status_common *common)
{
	fields[0] = (struct cxd2880_dbg_field){
		"carrier_offset_hz", common->carrier_ret, common->carrier_hz,
	};
	fields[1] = (struct cxd2880_dbg_field){
		"sampling_offset", common->sampling_ret, common->sampling_ppm,
	};
	fields[2] = (struct cxd2880_dbg_field){
		"snr_mdb", common->snr_ret, common->snr_mdb,
	};
	fields[3] = (struct cxd2880_dbg_field){
		"packet_errors", common->pen_ret, common->packet_errors,
	};

	return 4;
}

/*
 * cxd2880_dbg_ratio_format - render one error counter pair
 * @out: destination
 * @size: size of @out
 * @key: counter name, without the _err/_cnt suffix
 * @ret: result of the counter read; a non zero value prints "na" twice
 * @err: error count, ignored when @ret is set
 * @cnt: bit count, ignored when @ret is set
 *
 * Return: the number of bytes written, or -EINVAL when @key is too long or
 * @out is too small.
 */
static inline int cxd2880_dbg_ratio_format(char *out, size_t size,
					   const char *key, int ret,
					   u32 err, u32 cnt)
{
	char k_err[32], k_cnt[32];
	const struct cxd2880_dbg_field fields[] = {
		{ k_err, ret, err },
		{ k_cnt, ret, cnt },
	};
	size_t len = strlen(key);

	if (len + sizeof("_err") > sizeof(k_err))
		return -EINVAL;
	memcpy(k_err, key, len);
	memcpy(k_err + len, "_err", sizeof("_err"));
	memcpy(k_cnt, key, len);
	memcpy(k_cnt + len, "_cnt", sizeof("_cnt"));

	return cxd2880_dbg_fields_format(out, size, fields, ARRAY_SIZE(fields));
}

/*
 * cxd2880_dbg_status_ret - normalise the result of a monitor read
 * @ret: return value of a cxd2880_tnrdmd_*_mon_* call
 *
 * -EAGAIN means the demodulator has not locked yet: the fields it filled are
 * still the current reading, so they must be printed instead of "na".
 */
static inline int cxd2880_dbg_status_ret(int ret)
{
	return ret == -EAGAIN ? 0 : ret;
}

/*
 * Echo diagnostics from the demodulator monitors. The delay is a 14 bit two's
 * complement value in elementary periods (7/64 us at 8 MHz) from the reference
 * path to the strongest detected echo, so a negative delay is valid; the top
 * two bits of the register word are not part of it. Each delivery system has
 * its own "no echo" sentinel, and the raw level is the word as read: it grows
 * with the echo amplitude and also depends on the delay, so it has no unit.
 */
#define CXD2880_DBG_ECHO_MASK 0x3fffu

static inline bool cxd2880_dbg_echo_present(u16 word, u16 sentinel)
{
	return (word & CXD2880_DBG_ECHO_MASK) != sentinel;
}

static inline long cxd2880_dbg_echo_delay(u16 word)
{
	u16 val = word & CXD2880_DBG_ECHO_MASK;

	return (val & 0x2000u) ? (long)val - 0x4000L : (long)val;
}

struct cxd2880_dbg_echo_sample {
	u16 delay;
	u16 level;
	u16 spread;
	int delay_ret;
	int level_ret;
	int spread_ret;
};

static inline int
cxd2880_dbg_echo_format(char *out, size_t size,
			 const struct cxd2880_dbg_echo_sample *sample,
			 u16 sentinel, bool has_spread)
{
	bool present = cxd2880_dbg_echo_present(sample->delay, sentinel);
	const struct cxd2880_dbg_field fields[] = {
		{ "echo_present", sample->delay_ret, present },
		{ "echo_delay_samples", present ? sample->delay_ret : -ENODATA,
		  cxd2880_dbg_echo_delay(sample->delay) },
		{ "echo_level_raw", sample->level_ret, sample->level },
		{ "echo_delay_raw", sample->delay_ret, sample->delay },
		{ "echo_spread_samples", sample->spread_ret, sample->spread },
	};

	return cxd2880_dbg_fields_format(out, size, fields,
					ARRAY_SIZE(fields) - !has_spread);
}

static inline int
cxd2880_dbg_l1pre_ids_format(char *out, size_t size, int ret,
			     const struct cxd2880_dvbt2_l1pre *l1)
{
	const struct cxd2880_dbg_field fields[] = {
		{ "l1pre_cell_id", ret, l1->cell_id },
		{ "l1pre_network_id", ret, l1->network_id },
		{ "l1pre_sys_id", ret, l1->sys_id },
		{ "l1pre_tx_id_availability", ret, l1->tx_id_availability },
	};

	return cxd2880_dbg_fields_format(out, size, fields, ARRAY_SIZE(fields));
}

/* What a status snapshot does with the echo registers. */
enum cxd2880_dbg_echo_action {
	CXD2880_DBG_ECHO_OMIT = 0,	/* fast snapshot: no keys, no reads */
	CXD2880_DBG_ECHO_NA,		/* full snapshot, no lock: na, no reads */
	CXD2880_DBG_ECHO_READ,		/* full snapshot, locked: read the words */
};

static inline enum cxd2880_dbg_echo_action
cxd2880_dbg_echo_action(bool fast, bool locked)
{
	if (fast)
		return CXD2880_DBG_ECHO_OMIT;

	return locked ? CXD2880_DBG_ECHO_READ : CXD2880_DBG_ECHO_NA;
}

#endif /* CXD2880_DBG_STATUS_H */
