/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_stats.h - internal statistics helpers.
 *
 * cxd2880_get_stats() is declared in the public header. The formatters are
 * internal to the library and the CLI, and are pure functions so they can be
 * unit-tested without a tuner.
 */

#ifndef CXD2880_STATS_H
#define CXD2880_STATS_H

#include <stddef.h>

#include "cxd2880.h"

/*
 * cxd2880_stats_format_json - render @stats as one compact JSON object.
 * @buf: destination, always NUL-terminated on success.
 * @len: size of @buf.
 *
 * Return: 0 on success, -EINVAL on a bad argument, -ENOSPC when @buf is too
 * small.
 */
int cxd2880_stats_format_json(const struct cxd2880_stats *stats,
			      char *buf, size_t len);

/*
 * cxd2880_stats_format_table - render @stats as human-readable key/value
 * lines, one field per line, newline terminated.
 *
 * Return: 0 on success, -EINVAL on a bad argument, -ENOSPC when @buf is too
 * small.
 */
int cxd2880_stats_format_table(const struct cxd2880_stats *stats,
			       char *buf, size_t len);

/*
 * Format the dedicated DVB-T / DVB-T2 info structs. These are pure functions:
 * the CLI can print a snapshot the library already read, and a host test can
 * exercise every field without a tuner.
 */
int cxd2880_dvbt_info_format_json(const struct cxd2880_dvbt_info *info,
				  char *buf, size_t len);
int cxd2880_dvbt_info_format_table(const struct cxd2880_dvbt_info *info,
				   char *buf, size_t len);
int cxd2880_dvbt2_info_format_json(const struct cxd2880_dvbt2_info *info,
				   char *buf, size_t len);
int cxd2880_dvbt2_info_format_table(const struct cxd2880_dvbt2_info *info,
				    char *buf, size_t len);

/*
 * Format a fast status snapshot (see cxd2880_read_status_fast()). The full
 * status command keeps using the cxd2880_stats formatters.
 */
int cxd2880_status_format_json(const struct cxd2880_status *status,
			       char *buf, size_t len);
int cxd2880_status_format_table(const struct cxd2880_status *status,
				char *buf, size_t len);

#endif /* CXD2880_STATS_H */
