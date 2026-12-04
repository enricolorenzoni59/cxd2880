// SPDX-License-Identifier: GPL-2.0
/* DVB-T2 data-PLP walk; see cxd2880_plp.h. */

#include <errno.h>
#include <string.h>

#include "cxd2880_plp.h"

int cxd2880_plp_walk(const uint16_t *plps, size_t n,
		     const struct cxd2880_plp_ops *ops, void *ctx,
		     int skip_unlocked, struct cxd2880_plp_walk *out)
{
	struct cxd2880_plp_walk walk;
	size_t i;

	memset(&walk, 0, sizeof(walk));
	walk.plps = n;
	if (out)
		*out = walk;
	if (!ops || (!plps && n))
		return -EINVAL;

	for (i = 0; i < n; i++) {
		int ts_lock = 0;
		int ret;

		ret = ops->probe(ctx, plps[i], &ts_lock);
		if (ret == -ECANCELED) {
			if (out)
				*out = walk;
			return ret;
		}
		if (ret < 0) {
			walk.failed++;
			continue;
		}
		walk.probed++;
		if (ts_lock)
			walk.locked++;
		if (!ts_lock && skip_unlocked) {
			walk.skipped_unlocked++;
			continue;
		}
		if (!ops->report) {
			if (out)
				*out = walk;
			return -EINVAL;
		}
		walk.reported++;
		if (ops->report(ctx, plps[i], ts_lock)) {
			walk.stopped = 1;
			break;
		}
	}

	if (out)
		*out = walk;
	return 0;
}
