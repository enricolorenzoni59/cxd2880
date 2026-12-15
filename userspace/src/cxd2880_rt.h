/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_rt.h - real-time scheduling for the userspace TS reader threads.
 *
 * The chip's TS buffer is small (~1100 packets, about 68 ms at 24.7 Mbit/s).
 * A reader at normal priority loses packets when the system stalls for that
 * long; SCHED_FIFO keeps the reader on the CPU and draining the buffer.
 * Gaining that priority needs CAP_SYS_NICE (or RLIMIT_RTPRIO); without it
 * the call fails and the caller keeps its current policy.
 */
#ifndef CXD2880_RT_H
#define CXD2880_RT_H

/*
 * Parse a real-time priority setting: "0", "off" or "none" disable it; a
 * decimal 1..99 is a SCHED_FIFO priority. Returns the priority, or -EINVAL
 * for NULL, empty, non-numeric, trailing junk or an out-of-range value.
 * Leading and trailing white space is accepted.
 */
int cxd2880_rt_priority_parse(const char *text);

/*
 * Ask for SCHED_FIFO at @priority on the calling thread.
 *
 * Returns 0 on success, -EINVAL outside 1..99, the negative errno from
 * sched_setscheduler(), or -ENOTSUP on platforms without SCHED_FIFO.
 */
int cxd2880_rt_self(int priority);

#endif /* CXD2880_RT_H */
