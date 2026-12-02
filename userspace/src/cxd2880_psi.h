/* SPDX-License-Identifier: GPL-2.0 */
/*
 * PSI section assembler and parser (PAT/SDT/NIT).
 *
 * Kept apart from libcxd2880.c so it can be fed synthetic sections in host
 * tests without a tuner.
 */

#ifndef CXD2880_PSI_H
#define CXD2880_PSI_H

#include <stddef.h>
#include <stdint.h>

#define CXD2880_PSI_PKT_SIZE 188
#define CXD2880_PSI_BUF_SIZE 4096
#define CXD2880_PSI_NAME_SIZE 64

struct cxd2880_psi_result {
	int onid;		/* -1 when unknown */
	int tsid;		/* -1 when unknown */
	int network_id;		/* -1 when unknown */
	int nit_pid;
	int have_pat;
	int have_sdt;
	int have_nit;
	char provider[CXD2880_PSI_NAME_SIZE];
	char network[CXD2880_PSI_NAME_SIZE];
};

struct cxd2880_psi {
	uint8_t buf[3][CXD2880_PSI_BUF_SIZE];
	size_t len[3];
	int nit_pid;
	int onid;
	int tsid;
	int network_id;
	int have_pat;
	int have_sdt;
	int have_nit;
	char provider[CXD2880_PSI_NAME_SIZE];
	char network[CXD2880_PSI_NAME_SIZE];
};

/* Reset the assembler and all parsed values. */
void cxd2880_psi_init(struct cxd2880_psi *psi);

/* Feed one 188-byte transport-stream packet. */
void cxd2880_psi_feed(struct cxd2880_psi *psi, const uint8_t *pkt);

/* Feed @len bytes holding whole 188-byte packets; return packets consumed. */
size_t cxd2880_psi_feed_ts(struct cxd2880_psi *psi, const uint8_t *data,
			   size_t len);

/* Copy the values parsed so far into @out. */
void cxd2880_psi_get(const struct cxd2880_psi *psi,
		     struct cxd2880_psi_result *out);

#endif /* CXD2880_PSI_H */
