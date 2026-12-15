/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dvb_loss.h - where the DVB shim can lose TS packets, counted.
 *
 * A packet goes from the tuner's TS buffer over SPI to the shim's TS thread,
 * then through the dvr pipe to the reader (Tvheadend). Two of those hops can
 * lose packets without an error anywhere:
 *
 *   - the tuner's buffer overflows when the TS thread does not read it in
 *     time (cxd2880_get_ts_overflow_events(); max_backlog shows how close
 *     it got);
 *   - the dvr pipe is full because the reader stopped reading, and after
 *     a few milliseconds in total (CXD_DVB_PIPE_WAITS) of waiting the TS
 *     thread drops the rest of the block rather than stall the SPI reads
 *     long enough to overflow the tuner's own ~68 ms buffer.
 *
 * struct cxd_dvb_loss counts the drops and keeps the maxima that explain
 * them: how full the pipe got, how long a pipe write took, how long the TS
 * thread waited for the adapter's SPI lock, and how long a monitor read held
 * that lock. The maxima cover the time since the previous report.
 */
#ifndef CXD2880_DVB_LOSS_H
#define CXD2880_DVB_LOSS_H

#include <stddef.h>
#include <stdint.h>

struct cxd2880_ts_stats;

/*
 * Maximum cumulative 1 ms waits while the dvr pipe is full, across a whole
 * write rather than per successful partial write. Must stay well below the
 * tuner TS FIFO (~1100 packets, ~68 ms at 24.7 Mbit/s): while the TS thread
 * waits here it is not draining the chip.
 */
#define CXD_DVB_PIPE_WAITS	5

struct cxd_dvb_loss {
	uint64_t dvr_drops;		/* blocks dropped, pipe full (total) */
	uint64_t dvr_drop_bytes;	/* bytes in them (total) */
	uint32_t dvr_fill_max;		/* bytes queued in the pipe */
	uint32_t dvr_write_max_us;	/* one pipe write, waits included */
	uint32_t ts_lock_wait_max_us;	/* TS thread waiting for io_lock */
	uint32_t mon_hold_max_us;	/* monitor read holding io_lock */
};

/* Monotonic clock in microseconds. */
uint64_t cxd_dvb_now_us(void);

/* Raise *@field to @value, saturating at UINT32_MAX; safe from any thread. */
void cxd_dvb_loss_max(uint32_t *field, uint64_t value);

/*
 * Write one block to the non-blocking dvr pipe @fd in packet-aligned chunks
 * of at most 21 packets (3948 bytes, below PIPE_BUF), so a partial write can
 * never leave a partial TS packet in the pipe. While the pipe is full it
 * waits 1 ms at a time up to CXD_DVB_PIPE_WAITS ms in total across the whole
 * block, then drops the remaining whole packets and counts them in @l. The
 * write end stays valid for the whole stream, so it also gives the pipe's
 * fill level after the write; the read end does not (a consumer can duplicate
 * it and close the original).
 *
 * Returns 0, also after a drop, or -1 with errno for any other write error
 * (EPIPE once the reader has closed).
 */
int cxd_dvb_pipe_write(int fd, const uint8_t *buf, size_t len,
		       struct cxd_dvb_loss *l);

/*
 * Format the loss counters as "key=value" lines: the tuner's TS buffer
 * counters from @ts and the overflow-event count from
 * cxd2880_get_ts_overflow_events() (both omitted when @ts is NULL, for an
 * adapter that is not open), @pipe_size (omitted when negative) and @l.
 * Resets the maxima in @l.
 *
 * Returns the text length, -EINVAL or -ENOSPC.
 */
int cxd_dvb_loss_text(struct cxd_dvb_loss *l,
		      const struct cxd2880_ts_stats *ts, uint32_t overflow_events,
		      int pipe_size, char *buf, size_t len);

#endif /* CXD2880_DVB_LOSS_H */
