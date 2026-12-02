/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_sysfs.h
 * The per-device snapshot the sysfs attributes answer from.
 *
 * The monitors behind these values talk to the chip over SPI, which takes a
 * lock a tune holds for about a second. A sysfs read must not queue there, so
 * it prints what the status paths last stored, and says "na" when that field
 * has not been read or the read failed.
 *
 * The attribute names are the user-space interface: once shipped they cannot
 * change. One value per file, newline terminated:
 *
 *   status_version       format version of this group (1)
 *   snapshot_seq         moves on every refresh and every tune transition
 *   tuning               1 while a tune holds the SPI lock
 *   state                demodulator state
 *   delivery_system      DVB API value: 3 DVB-T, 16 DVB-T2
 *   frequency_khz        centre frequency of the tune
 *   bandwidth_khz        bandwidth of the tune, kHz
 *   cpu_status           internal CPU status register
 *   sync_state           sync state monitor
 *   ts_lock              transport stream lock, 0 or 1
 *   unlock_detected      unlock reported by the monitor
 *   rf_level_mdbm        RF level, milli-dBm
 *   snr_mdb              signal to noise ratio, milli-dB
 *   carrier_offset_hz    carrier frequency offset, Hz
 *   sampling_offset      sampling frequency offset, ppm
 *   pre_bit_err          pre-Viterbi bit errors,   pre_bit_cnt its bits
 *   post_bit_err         post-Viterbi bit errors,  post_bit_cnt its bits
 *   block_err            errored blocks,           block_cnt its blocks
 *   packet_errors        transport stream packet errors
 *
 * A refresh is: cxd2880_sysfs_begin(), one cxd2880_sysfs_set() per field,
 * and the writer's lock around all of it. Readers copy the whole struct, so
 * snapshot_seq tells a consumer whether the values it read belong to one
 * refresh or straddle two. A tune moves it too: starting and ending one
 * changes what the files show, so a reader that brackets its reads with
 * snapshot_seq cannot accept "ts_lock=1" together with "tuning=1".
 */

#ifndef CXD2880_SYSFS_H
#define CXD2880_SYSFS_H

#include <linux/bits.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/types.h>

#include "cxd2880_dbg_status.h"
#include "cxd2880_dtv.h"

#define CXD2880_SYSFS_VERSION 1

enum cxd2880_sysfs_field {
	CXD2880_SYSFS_STATUS_VERSION,
	CXD2880_SYSFS_SNAPSHOT_SEQ,
	CXD2880_SYSFS_TUNING,
	CXD2880_SYSFS_STATE,
	CXD2880_SYSFS_DELIVERY_SYSTEM,
	CXD2880_SYSFS_FREQUENCY_KHZ,
	CXD2880_SYSFS_BANDWIDTH_KHZ,
	CXD2880_SYSFS_CPU_STATUS,
	CXD2880_SYSFS_SYNC_STATE,
	CXD2880_SYSFS_TS_LOCK,
	CXD2880_SYSFS_UNLOCK_DETECTED,
	CXD2880_SYSFS_RF_LEVEL_MDBM,
	CXD2880_SYSFS_SNR_MDB,
	CXD2880_SYSFS_CARRIER_OFFSET_HZ,
	CXD2880_SYSFS_SAMPLING_OFFSET,
	CXD2880_SYSFS_PRE_BIT_ERR,
	CXD2880_SYSFS_PRE_BIT_CNT,
	CXD2880_SYSFS_POST_BIT_ERR,
	CXD2880_SYSFS_POST_BIT_CNT,
	CXD2880_SYSFS_BLOCK_ERR,
	CXD2880_SYSFS_BLOCK_CNT,
	CXD2880_SYSFS_PACKET_ERRORS,
	CXD2880_SYSFS_COUNT,
};

/* The fields that come from a monitor and can be missing. */
#define CXD2880_SYSFS_MEASURED \
	(BIT(CXD2880_SYSFS_CPU_STATUS) | \
	 BIT(CXD2880_SYSFS_RF_LEVEL_MDBM) | \
	 BIT(CXD2880_SYSFS_SNR_MDB) | \
	 BIT(CXD2880_SYSFS_CARRIER_OFFSET_HZ) | \
	 BIT(CXD2880_SYSFS_SAMPLING_OFFSET) | \
	 BIT(CXD2880_SYSFS_PRE_BIT_ERR) | \
	 BIT(CXD2880_SYSFS_PRE_BIT_CNT) | \
	 BIT(CXD2880_SYSFS_POST_BIT_ERR) | \
	 BIT(CXD2880_SYSFS_POST_BIT_CNT) | \
	 BIT(CXD2880_SYSFS_BLOCK_ERR) | \
	 BIT(CXD2880_SYSFS_BLOCK_CNT) | \
	 BIT(CXD2880_SYSFS_PACKET_ERRORS))

struct cxd2880_sysfs_snap {
	u32 seq;		/* published changes, printed as snapshot_seq */
	bool tuning;		/* a tune is running: see cxd2880_sysfs_set_tuning */
	u32 present;		/* CXD2880_SYSFS_MEASURED bits that hold a value */
	s64 value[CXD2880_SYSFS_COUNT];
};

/*
 * cxd2880_sysfs_should_refresh - may this read refresh the snapshot?
 * @now_ms: monotonic time in milliseconds
 * @last_ms: slot taken by the last refresh; moved when this call wins
 *
 * The update has to reach the caller: with the slot copied by value the
 * limit never engages and every read refreshes. The caller must hold the
 * lock that also serialises @last_ms, as the debugfs files do.
 *
 * Return: true when the snapshot is due and the slot has been taken.
 */
static inline bool cxd2880_sysfs_should_refresh(s64 now_ms, s64 *last_ms)
{
	return cxd2880_dbg_status_claim(now_ms, last_ms,
				       CXD2880_DBG_MIN_INTERVAL_MS) == 0;
}

/*
 * cxd2880_sysfs_bandwidth_khz - the tuned bandwidth in kHz
 * @bw: bandwidth of the tune
 *
 * The driver's enum matches MHz except for 1.7 MHz, which is 1: an attribute
 * named bandwidth_mhz would print "1" for a 1.7 MHz mux. kHz has no such
 * value, and matches frequency_khz.
 *
 * Return: kHz, or 0 for an unknown bandwidth (the attribute reads "na").
 */
static inline s64 cxd2880_sysfs_bandwidth_khz(enum cxd2880_dtv_bandwidth bw)
{
	switch (bw) {
	case CXD2880_DTV_BW_1_7_MHZ:
		return 1700;
	case CXD2880_DTV_BW_5_MHZ:
		return 5000;
	case CXD2880_DTV_BW_6_MHZ:
		return 6000;
	case CXD2880_DTV_BW_7_MHZ:
		return 7000;
	case CXD2880_DTV_BW_8_MHZ:
		return 8000;
	default:
		return 0;
	}
}

/* Start a refresh: the previous values stop being visible. */
static inline void cxd2880_sysfs_begin(struct cxd2880_sysfs_snap *snap)
{
	snap->seq++;
	snap->tuning = false;
	snap->present = 0;
}

/*
 * cxd2880_sysfs_set - store one field
 * @snap: snapshot being refreshed
 * @field: field the value belongs to
 * @ret: result of the read; a non zero value means there is no value
 * @val: the value, ignored when @ret is set
 */
static inline void cxd2880_sysfs_set(struct cxd2880_sysfs_snap *snap,
				     enum cxd2880_sysfs_field field,
				     int ret, s64 val)
{
	if (ret) {
		snap->present &= ~(1u << field);
		return;
	}
	snap->value[field] = val;
	snap->present |= 1u << field;
}

/*
 * cxd2880_sysfs_set_tuning - a tune starts or ends
 * @snap: snapshot of the device
 * @tuning: true from before tune1 through completion of tune2
 *
 * While a tune runs the measurements belong to the mux that is being left:
 * they read "na" and the lock fields read 0, so a consumer cannot mistake the
 * previous lock for the new one. State, system and frequency stay: they say
 * what the frontend is doing.
 */
static inline void cxd2880_sysfs_set_tuning(struct cxd2880_sysfs_snap *snap,
					    bool tuning)
{
	/*
	 * Starting and ending a tune change what the files show, so this is a
	 * published change like a refresh: a reader bracketing its reads with
	 * snapshot_seq has to notice it.
	 */
	snap->seq++;
	snap->tuning = tuning;
	if (!tuning)
		return;

	snap->present &= ~((u32)CXD2880_SYSFS_MEASURED);
	snap->value[CXD2880_SYSFS_SYNC_STATE] = 0;
	snap->value[CXD2880_SYSFS_TS_LOCK] = 0;
	snap->value[CXD2880_SYSFS_UNLOCK_DETECTED] = 0;
	snap->present |= BIT(CXD2880_SYSFS_SYNC_STATE) |
			 BIT(CXD2880_SYSFS_TS_LOCK) |
			 BIT(CXD2880_SYSFS_UNLOCK_DETECTED);
}

/* The file name of a field, or NULL when @field is not one. */
static inline const char *cxd2880_sysfs_name(enum cxd2880_sysfs_field field)
{
	static const char *const names[CXD2880_SYSFS_COUNT] = {
		[CXD2880_SYSFS_STATUS_VERSION] = "status_version",
		[CXD2880_SYSFS_SNAPSHOT_SEQ] = "snapshot_seq",
		[CXD2880_SYSFS_TUNING] = "tuning",
		[CXD2880_SYSFS_STATE] = "state",
		[CXD2880_SYSFS_DELIVERY_SYSTEM] = "delivery_system",
		[CXD2880_SYSFS_FREQUENCY_KHZ] = "frequency_khz",
		[CXD2880_SYSFS_BANDWIDTH_KHZ] = "bandwidth_khz",
		[CXD2880_SYSFS_CPU_STATUS] = "cpu_status",
		[CXD2880_SYSFS_SYNC_STATE] = "sync_state",
		[CXD2880_SYSFS_TS_LOCK] = "ts_lock",
		[CXD2880_SYSFS_UNLOCK_DETECTED] = "unlock_detected",
		[CXD2880_SYSFS_RF_LEVEL_MDBM] = "rf_level_mdbm",
		[CXD2880_SYSFS_SNR_MDB] = "snr_mdb",
		[CXD2880_SYSFS_CARRIER_OFFSET_HZ] = "carrier_offset_hz",
		[CXD2880_SYSFS_SAMPLING_OFFSET] = "sampling_offset",
		[CXD2880_SYSFS_PRE_BIT_ERR] = "pre_bit_err",
		[CXD2880_SYSFS_PRE_BIT_CNT] = "pre_bit_cnt",
		[CXD2880_SYSFS_POST_BIT_ERR] = "post_bit_err",
		[CXD2880_SYSFS_POST_BIT_CNT] = "post_bit_cnt",
		[CXD2880_SYSFS_BLOCK_ERR] = "block_err",
		[CXD2880_SYSFS_BLOCK_CNT] = "block_cnt",
		[CXD2880_SYSFS_PACKET_ERRORS] = "packet_errors",
	};

	if ((unsigned int)field >= CXD2880_SYSFS_COUNT)
		return NULL;

	return names[field];
}

/*
 * cxd2880_sysfs_put_num - append a decimal value and a newline
 *
 * The counters are u32 and one day will pass LONG_MAX on a 32-bit kernel,
 * where printing through a long would show a negative number: the magnitude
 * is computed in unsigned 64-bit, and the smallest s64 is handled without
 * negating it.
 */
static inline int cxd2880_sysfs_put_num(char *out, size_t size, s64 val)
{
	char tmp[21];
	unsigned long long mag;
	int n = 0;
	int pos = 0;

	if (val < 0) {
		pos = cxd2880_dbg_put(out, size, pos, "-");
		if (pos < 0)
			return pos;
		mag = (unsigned long long)(-(val + 1)) + 1;
	} else {
		mag = (unsigned long long)val;
	}

	do {
		tmp[n++] = (char)('0' + (int)(mag % 10));
		mag /= 10;
	} while (mag);

	while (n > 0) {
		char digit[2];

		digit[0] = tmp[--n];
		digit[1] = '\0';
		pos = cxd2880_dbg_put(out, size, pos, digit);
		if (pos < 0)
			return pos;
	}

	return cxd2880_dbg_put(out, size, pos, "\n");
}

/*
 * cxd2880_sysfs_format - render one attribute
 * @out: destination, written as "value\n" or "na\n"
 * @size: size of @out, terminator included
 * @snap: the snapshot readers see
 * @field: attribute to render
 *
 * Return: the number of bytes written, or -EINVAL when @field is not one or
 * @out is too small.
 */
static inline int cxd2880_sysfs_format(char *out, size_t size,
				       const struct cxd2880_sysfs_snap *snap,
				       enum cxd2880_sysfs_field field)
{
	if ((unsigned int)field >= CXD2880_SYSFS_COUNT)
		return -EINVAL;

	switch (field) {
	case CXD2880_SYSFS_STATUS_VERSION:
		return cxd2880_sysfs_put_num(out, size, CXD2880_SYSFS_VERSION);
	case CXD2880_SYSFS_SNAPSHOT_SEQ:
		return cxd2880_sysfs_put_num(out, size, snap->seq);
	case CXD2880_SYSFS_TUNING:
		/* Not a stored value: it follows the tune, not the refresh. */
		return cxd2880_sysfs_put_num(out, size, snap->tuning);
	default:
		break;
	}

	if (!(snap->present & (1u << field)))
		return cxd2880_dbg_put(out, size, 0, "na\n");

	return cxd2880_sysfs_put_num(out, size, snap->value[field]);
}

#endif /* CXD2880_SYSFS_H */
