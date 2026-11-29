/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_fe_status.h
 * Frontend status decisions that need no device, so tests/ can cover them.
 */

#ifndef CXD2880_FE_STATUS_H
#define CXD2880_FE_STATUS_H

#include <linux/types.h>
#include <linux/dvb/frontend.h>

#include "cxd2880_dtv.h"

/* Sync state of a demodulator that has acquired the OFDM signal. */
#define CXD2880_FE_SYNC_ACQUIRED 6

/*
 * cxd2880_fe_dtv_sys - demodulator system for a DVB delivery system
 * @delivery_system: DTV_DELIVERY_SYSTEM from the property cache
 *
 * Return: the matching system, or CXD2880_DTV_SYS_UNKNOWN for one the
 * demodulator does not run.
 */
static inline enum cxd2880_dtv_sys cxd2880_fe_dtv_sys(u32 delivery_system)
{
	switch (delivery_system) {
	case SYS_DVBT:
		return CXD2880_DTV_SYS_DVBT;
	case SYS_DVBT2:
		return CXD2880_DTV_SYS_DVBT2;
	default:
		return CXD2880_DTV_SYS_UNKNOWN;
	}
}

/*
 * cxd2880_fe_tune_pending - does the requested system still wait for a tune?
 * @delivery_system: DTV_DELIVERY_SYSTEM from the property cache
 * @tuned: the system the demodulator was last tuned to
 *
 * FE_SET_PROPERTY writes DTV_DELIVERY_SYSTEM into the cache at once, and
 * Tvheadend sends it in its own call, before the one that carries DTV_TUNE.
 * A status poll of the frontend thread between the two asks for a system
 * the demodulator is not running: the sync monitor of that system refuses
 * the read. Until the tune happens the answer is "no lock", not an error.
 *
 * A delivery system the driver does not support is not pending: the caller
 * reports it as invalid.
 */
static inline bool cxd2880_fe_tune_pending(u32 delivery_system,
					   enum cxd2880_dtv_sys tuned)
{
	enum cxd2880_dtv_sys requested = cxd2880_fe_dtv_sys(delivery_system);

	return requested != CXD2880_DTV_SYS_UNKNOWN && requested != tuned;
}

/*
 * cxd2880_fe_status - fe_status bits for a sync state read
 * @sync: sync state from the DVB-T or DVB-T2 sync monitor
 * @lock: TS lock from the same read
 */
static inline enum fe_status cxd2880_fe_status(u8 sync, u8 lock)
{
	enum fe_status status = FE_NONE;

	if (sync == CXD2880_FE_SYNC_ACQUIRED)
		status = FE_HAS_SIGNAL | FE_HAS_CARRIER;
	if (lock)
		status |= FE_HAS_VITERBI | FE_HAS_SYNC | FE_HAS_LOCK;

	return status;
}

#endif /* CXD2880_FE_STATUS_H */
