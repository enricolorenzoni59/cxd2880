/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_scanout.h - scan result formatting shared by the CLI and its tests.
 *
 * These helpers are not part of the public library ABI. They render one scan
 * result, plus the service list collected by identification, as the JSON line
 * and CSV row the command-line tool writes.
 */

#ifndef CXD2880_SCANOUT_H
#define CXD2880_SCANOUT_H

#include <stddef.h>
#include <stdio.h>

#include "cxd2880.h"

/* Worst case: 32 services with full names, events and text, plus escaping. */
#define CXD2880_SCANOUT_LINE_SIZE 32768

void cxd2880_scanout_json(char *buf, size_t buflen,
			  const struct cxd2880_scan_result *result,
			  const struct cxd2880_scan_service *services,
			  size_t n_services);

void cxd2880_scanout_csv_header(FILE *fp);
void cxd2880_scanout_csv_row(FILE *fp,
			     const struct cxd2880_scan_result *result,
			     const struct cxd2880_scan_service *services,
			     size_t n_services);

/*
 * Human table helper: write "id:name" pairs joined by "; " and append the
 * present/following event in parentheses. An empty list writes "-".
 */
void cxd2880_scanout_service_summary(char *buf, size_t buflen,
				     const struct cxd2880_scan_service *services,
				     size_t n_services);

#endif /* CXD2880_SCANOUT_H */
