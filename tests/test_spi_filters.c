// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>

#include "cxd2880_spi_filters.h"

int main(void)
{
	/* The demux must offer more filters than the chip has PID slots: a scan
	 * opens one filter per table PID and one per PMT, which is more than 32
	 * on a multiplex with many services. */
	assert(CXD2880_DEMUX_FILTERS > CXD2880_HW_PID_SLOTS);

	/* The whole-stream request is not a PID slot. */
	assert(!cxd2880_feed_needs_hw_slot(0x2000, 0));
	assert(!cxd2880_feed_needs_hw_slot(0x2000, 3));

	/* A single PID takes a slot only while the chip filters PIDs. */
	assert(cxd2880_feed_needs_hw_slot(0x0100, 0));
	assert(!cxd2880_feed_needs_hw_slot(0x0100, 1));

	/* Feeds that never got a slot keep the chip forwarding everything:
	 * switching back to the table would silently cut them off. */
	assert(!cxd2880_keep_all_pid(0, 0));
	assert(cxd2880_keep_all_pid(1, 0));
	assert(cxd2880_keep_all_pid(0, 1));
	assert(cxd2880_keep_all_pid(2, 3));

	puts("demux filter accounting tests passed.");
	return 0;
}
