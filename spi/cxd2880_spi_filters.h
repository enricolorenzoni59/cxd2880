/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_spi_filters.h
 * Demux filter accounting that needs no device, so tests/ can cover it.
 */

#ifndef CXD2880_SPI_FILTERS_H
#define CXD2880_SPI_FILTERS_H

#include <linux/types.h>

/* Slots in the chip's PID table, used only while it filters PIDs. */
#define CXD2880_HW_PID_SLOTS 32

/*
 * Software demux filters. Scanning a multiplex opens one filter per table PID
 * and one per PMT, which goes past 32 on a multiplex with many services
 * (tvheadend failed with EMFILE on a 45-service one). The chip's PID table is
 * not involved while the adapter runs in all-PID mode.
 */
#define CXD2880_DEMUX_FILTERS 256

/*
 * cxd2880_feed_needs_hw_slot - does this feed consume a chip PID slot?
 * @pid: feed PID, 0x2000 meaning the whole transport stream
 * @all_pid_feed_count: feeds that already asked for the whole stream
 *
 * A whole-stream feed makes the chip forward every packet, so the other feeds
 * are filtered by the demux in software and need no slot in the PID table.
 */
static inline bool cxd2880_feed_needs_hw_slot(u16 pid, u32 all_pid_feed_count)
{
	return pid != 0x2000 && all_pid_feed_count == 0;
}

#endif
