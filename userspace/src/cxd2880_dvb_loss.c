// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_dvb_loss.c - TS loss accounting for the DVB shim.
 * See cxd2880_dvb_loss.h for what is counted and why.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "cxd2880.h"
#include "cxd2880_dvb_loss.h"

uint64_t
cxd_dvb_now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void
cxd_dvb_loss_max(uint32_t *field, uint64_t value)
{
	uint32_t v = value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
	uint32_t cur = __atomic_load_n(field, __ATOMIC_RELAXED);

	while (v > cur &&
	       !__atomic_compare_exchange_n(field, &cur, v, 0,
					    __ATOMIC_RELAXED, __ATOMIC_RELAXED))
		;
}

/*
 * Keep each pipe write at or below PIPE_BUF (4096 on Linux) so a
 * non-blocking write is all-or-nothing: a partial write could stop inside a
 * TS packet and a later block would start mid-packet. 21 packets = 3948 B.
 */
#define CXD_DVB_PIPE_CHUNK	(21 * 188)

int
cxd_dvb_pipe_write(int fd, const uint8_t *buf, size_t len,
		   struct cxd_dvb_loss *l)
{
	uint64_t start = cxd_dvb_now_us();
	uint64_t deadline = start + (uint64_t)CXD_DVB_PIPE_WAITS * 1000u;
	size_t done = 0;
	int queued, ret = 0;

	while (done < len) {
		size_t chunk = len - done;

		if (chunk > CXD_DVB_PIPE_CHUNK)
			chunk = CXD_DVB_PIPE_CHUNK;
		for (;;) {
			ssize_t n = write(fd, buf + done, chunk);

			if (n < 0) {
				if (errno == EINTR)
					continue;
				if (errno == EAGAIN) {
					if (cxd_dvb_now_us() >= deadline) {
						/* drop the rest of the block,
						 * never stall SPI */
						__atomic_add_fetch(&l->dvr_drops,
								   1,
								   __ATOMIC_RELAXED);
						__atomic_add_fetch(&l->dvr_drop_bytes,
								   len - done,
								   __ATOMIC_RELAXED);
						done = len;
						break;
					}
					usleep(1000);
					continue;
				}
				ret = -1;
				break;
			}
			if (n == 0) {
				errno = EIO;
				ret = -1;
				break;
			}
			done += (size_t)n;
			if ((size_t)n < chunk)
				continue;
			break;
		}
		if (ret)
			break;
	}
	cxd_dvb_loss_max(&l->dvr_write_max_us, cxd_dvb_now_us() - start);
	if (ioctl(fd, FIONREAD, &queued) == 0 && queued > 0)
		cxd_dvb_loss_max(&l->dvr_fill_max, (uint64_t)queued);
	return ret;
}

static uint32_t
take_max(uint32_t *field)
{
	return __atomic_exchange_n(field, 0, __ATOMIC_RELAXED);
}

int
cxd_dvb_loss_text(struct cxd_dvb_loss *l, const struct cxd2880_ts_stats *ts,
		  uint32_t overflow_events, int pipe_size, char *buf, size_t len)
{
	size_t off = 0;
	int n;

	if (!l || !buf || len == 0)
		return -EINVAL;

#define PUT(...) do { \
	n = snprintf(buf + off, len - off, __VA_ARGS__); \
	if (n < 0 || (size_t)n >= len - off) \
		return -ENOSPC; \
	off += (size_t)n; \
} while (0)

	if (ts)
		PUT("pkts=%llu\nstarts=%u\ninfo_err=%u\nread_err=%u\n"
		    "overflow=%u\noverflow_events=%u\nunderflow=%u\n"
		    "max_backlog=%u\n",
		    (unsigned long long)ts->packets, ts->starts,
		    ts->info_errors, ts->read_errors, ts->overflow,
		    overflow_events, ts->underflow, ts->max_backlog);
	if (pipe_size >= 0)
		PUT("dvr_pipe_size=%d\n", pipe_size);
	PUT("dvr_drops=%llu\ndvr_drop_bytes=%llu\n",
	    (unsigned long long)__atomic_load_n(&l->dvr_drops, __ATOMIC_RELAXED),
	    (unsigned long long)__atomic_load_n(&l->dvr_drop_bytes,
						__ATOMIC_RELAXED));
	/* Check the room before taking the maxima, so -ENOSPC loses nothing. */
	n = snprintf(NULL, 0, "dvr_fill_max=%u\ndvr_write_max_us=%u\n"
		     "ts_lock_wait_max_us=%u\nmon_hold_max_us=%u\n",
		     UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX);
	if (n < 0 || (size_t)n >= len - off)
		return -ENOSPC;
	PUT("dvr_fill_max=%u\ndvr_write_max_us=%u\n"
	    "ts_lock_wait_max_us=%u\nmon_hold_max_us=%u\n",
	    take_max(&l->dvr_fill_max), take_max(&l->dvr_write_max_us),
	    take_max(&l->ts_lock_wait_max_us), take_max(&l->mon_hold_max_us));
#undef PUT
	return (int)off;
}
