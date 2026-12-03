/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_err.h - bit and block error counters.
 *
 * The kernel frontend driver reads four groups of error counters from the
 * demodulator: pre-Viterbi bits, post-Viterbi bits and transport-stream
 * blocks. This module ports the register sequences and the DVB-T measurement
 * period calculation from cxd2880_top.c. The counters are read one period at
 * a time; there is no accumulation in userspace.
 */

#ifndef CXD2880_ERR_H
#define CXD2880_ERR_H

#include <stdint.h>

struct cxd2880_dev;
struct cxd2880_dvbt_tpsinfo;

/*
 * One measurement period worth of counters. A *_valid flag is set only when
 * the matching pair was read successfully.
 */
struct cxd2880_err_counters {
	uint32_t pre_bit_errors;
	uint32_t pre_bit_total;
	int pre_bit_valid;
	uint32_t post_bit_errors;
	uint32_t post_bit_total;
	int post_bit_valid;
	uint32_t block_errors;
	uint32_t block_total;
	int block_valid;
};

/*
 * Measurement periods in milliseconds and the register values that select
 * them. @vber_period is the DVB-T VBER field (0..7), @bern_period the DVB-T
 * BERN field (0..31), @per_mes the DVB-T PER field (0..15).
 */
struct cxd2880_ber_periods {
	unsigned int pre_ms;
	unsigned int post_ms;
	unsigned int block_ms;
	int vber_period;
	int bern_period;
	int per_mes;
};

/*
 * cxd2880_dvbt_ber_periods - DVB-T period arithmetic from the TPS.
 * @tps: TPS information from the current multiplex.
 * @bw_mhz: channel bandwidth in MHz (1, 5, 6, 7 or 8).
 * @low_priority: non-zero selects the LP stream in a hierarchical mux.
 * @out: receives the periods.
 *
 * Return: 0 when the tables could answer, -EINVAL when the TPS values are
 * out of range or the rates came out zero. Callers then use the conservative
 * defaults.
 */
int cxd2880_dvbt_ber_periods(const struct cxd2880_dvbt_tpsinfo *tps,
			     unsigned int bw_mhz, int low_priority,
			     struct cxd2880_ber_periods *out);

/*
 * cxd2880_ber_periods_default - the fallback used when the tables do not
 * apply. Mirrors the kernel's use_default_periods/error_ber_setting paths.
 */
void cxd2880_ber_periods_default(struct cxd2880_ber_periods *out);

/*
 * cxd2880_err_setup - apply the measurement-period registers after a tune.
 *
 * Best effort: an unavailable TPS or an unsupported system leaves the
 * conservative defaults in place. Returns 0 unless the argument is invalid.
 */
int cxd2880_err_setup(struct cxd2880_dev *dev);

/*
 * cxd2880_err_read - read one period of counters for the tuned system.
 *
 * Fields that are not ready (-EAGAIN) or not applicable stay invalid; the
 * call still returns 0 so a stats snapshot is never lost to one missing
 * monitor.
 */
int cxd2880_err_read(struct cxd2880_dev *dev,
		     struct cxd2880_err_counters *out);

#endif /* CXD2880_ERR_H */
