/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_ber_period.h
 * Bounds of the BER period tables and their conservative fallback.
 */

#ifndef CXD2880_BER_PERIOD_H
#define CXD2880_BER_PERIOD_H

#include <linux/types.h>

#include "cxd2880_dvbt.h"
#include "cxd2880_dvbt2.h"

/* Polled when the signal does not provide a usable rate. */
#define CXD2880_BER_PERIOD_DEFAULT_MS 1000
#define CXD2880_BER_PERIOD_DEFAULT_PER_MES 8

/* The DVB-T2 tables have one entry per FFT mode and guard interval. */
#define CXD2880_BER_DVBT2_MODE_COUNT 6
#define CXD2880_BER_DVBT2_GUARD_COUNT 7

/*
 * cxd2880_ber_dvbt_in_range - can the DVB-T tables answer these values?
 * @guard: guard interval from the TPS
 * @constellation: constellation from the TPS
 * @hierarchy: hierarchy from the TPS
 * @rate_hp: high priority code rate from the TPS
 * @rate_lp: low priority code rate from the TPS
 *
 * A reserved value decoded from a noisy signal would index past the tables.
 */
static inline bool cxd2880_ber_dvbt_in_range(unsigned int guard,
					     unsigned int constellation,
					     unsigned int hierarchy,
					     unsigned int rate_hp,
					     unsigned int rate_lp)
{
	return guard <= CXD2880_DVBT_GUARD_1_4 &&
	       constellation <= CXD2880_DVBT_CONSTELLATION_64QAM &&
	       hierarchy <= CXD2880_DVBT_HIERARCHY_4 &&
	       rate_hp <= CXD2880_DVBT_CODERATE_7_8 &&
	       rate_lp <= CXD2880_DVBT_CODERATE_7_8;
}

/*
 * cxd2880_ber_dvbt2_in_range - can the DVB-T2 tables answer these values?
 * @fft_mode: FFT mode from the L1 pre signalling
 * @guard: guard interval from the L1 pre signalling
 */
static inline bool cxd2880_ber_dvbt2_in_range(unsigned int fft_mode,
					      unsigned int guard)
{
	return fft_mode < CXD2880_BER_DVBT2_MODE_COUNT &&
	       guard < CXD2880_BER_DVBT2_GUARD_COUNT;
}

/*
 * cxd2880_ber_rates_valid - did the period arithmetic produce usable rates?
 * @pre_ber: pre-Viterbi rate
 * @post_ber: post-Viterbi rate
 * @ucblock: block error rate
 *
 * A zero here is a division that the signal made meaningless, and the
 * interval computation would divide by it.
 */
static inline bool cxd2880_ber_rates_valid(u32 pre_ber, u32 post_ber,
					   u32 ucblock)
{
	return pre_ber && post_ber && ucblock;
}

#endif /* CXD2880_BER_PERIOD_H */
