/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_dvb_pids.h - hardware PID filter for the DVB shim.
 *
 * The demodulator drops unwanted PIDs before the SPI transfer when its
 * 16-slot filter holds the PIDs the consumer asked for. That is what lets the
 * auxiliary SPI of a Raspberry Pi 4 (about 23 Mbit/s) carry a service or an
 * EPG grab from a 34.5 Mbit/s DVB-T2 multiplex. The full TS, or more PIDs
 * than slots, keeps the chip in pass-all and the shim filters on the host.
 */
#ifndef CXD2880_DVB_PIDS_H
#define CXD2880_DVB_PIDS_H

#include <stddef.h>
#include <stdint.h>

#include "cxd2880.h"

/* What the chip holds, as far as the shim knows. Zeroed means unknown. */
struct cxd_dvb_hw_pids {
	int valid;
	int all;
	size_t count;
	uint16_t pids[CXD2880_TS_PID_SLOTS];
};

/*
 * Bring the chip filter in line with the wanted union: pass-all when @all is
 * set, @pids is empty or holds more than CXD2880_TS_PID_SLOTS distinct PIDs,
 * else exactly those PIDs. Writes only on a change. Call it between reads,
 * under the lock that serialises the handle.
 *
 * Return: 0, or the negative errno of the failed write; the next call retries.
 */
int cxd_dvb_hw_pids_apply(struct cxd2880_dev *dev, struct cxd_dvb_hw_pids *hw,
			  int all, const uint16_t *pids, size_t count);

/* A tune left the chip in pass-all. */
void cxd_dvb_hw_pids_set_pass_all(struct cxd_dvb_hw_pids *hw);

/* The chip state is unknown, e.g. after the handle was reopened. */
void cxd_dvb_hw_pids_invalidate(struct cxd_dvb_hw_pids *hw);

#endif /* CXD2880_DVB_PIDS_H */
