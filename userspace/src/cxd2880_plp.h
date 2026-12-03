/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_plp.h - DVB-T2 data-PLP walk shared by the scan engine and tests.
 *
 * The scanner discovers the data-PLP ids from L1 post-signalling and then has
 * to retune every one of them to confirm it reaches TS lock. Keeping that loop
 * here, behind two small callbacks, lets the host tests exercise the empty
 * list, the skipped-PLP and the report-every-PLP cases without a tuner.
 */

#ifndef CXD2880_PLP_H
#define CXD2880_PLP_H

#include <stddef.h>
#include <stdint.h>

struct cxd2880_plp_ops {
	/*
	 * Retune to plp and wait for its status. Returns 0 on success with
	 * *ts_lock set from the TS-lock check, -ECANCELED to abort the walk,
	 * or another negative error to skip this PLP.
	 */
	int (*probe)(void *ctx, uint16_t plp, int *ts_lock);
	/*
	 * Report one probed PLP. Return non-zero to stop the walk.
	 */
	int (*report)(void *ctx, uint16_t plp, int ts_lock);
};

struct cxd2880_plp_walk {
	size_t plps;		/* ids considered */
	size_t probed;		/* retunes that succeeded */
	size_t locked;		/* successful retunes with a TS lock */
	size_t reported;	/* reports delivered */
	size_t failed;		/* retunes that returned an error */
	size_t skipped_unlocked;/* probed but without a TS lock */
	int stopped;		/* report asked to stop */
};

/*
 * Retune and report every PLP in the list. With skip_unlocked set a PLP that
 * probes successfully but does not reach TS lock is counted and skipped
 * instead of reported. Returns 0, -ECANCELED or another negative error.
 */
int cxd2880_plp_walk(const uint16_t *plps, size_t n,
		     const struct cxd2880_plp_ops *ops, void *ctx,
		     int skip_unlocked, struct cxd2880_plp_walk *out);

#endif /* CXD2880_PLP_H */
