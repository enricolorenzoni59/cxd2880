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
#define CXD2880_PSI_SERVICE_NAME_SIZE 64
#define CXD2880_PSI_EVENT_NAME_SIZE 128
#define CXD2880_PSI_EVENT_TEXT_SIZE 256
/* Upper bound on services and EIT events kept from one identification. */
#define CXD2880_PSI_MAX_SERVICES 32
#define CXD2880_PSI_MAX_EVENTS 32

/*
 * One service from the SDT, with the present/following short event from the
 * EIT when the mux carries one. Names are stored as the raw DVB text bytes
 * (usually ISO-6937 or UTF-8); no character set conversion is performed.
 */
struct cxd2880_psi_service {
	uint16_t service_id;
	int service_type;
	char provider[CXD2880_PSI_NAME_SIZE];
	char name[CXD2880_PSI_SERVICE_NAME_SIZE];
	int has_event;
	char event_name[CXD2880_PSI_EVENT_NAME_SIZE];
	char event_text[CXD2880_PSI_EVENT_TEXT_SIZE];
};

struct cxd2880_psi_result {
	int onid;		/* -1 when unknown */
	int tsid;		/* -1 when unknown */
	int network_id;		/* -1 when unknown */
	int nit_pid;
	int have_pat;
	int have_sdt;
	int have_nit;
	int have_eit;
	size_t n_services;	/* entries used in services[] */
	struct cxd2880_psi_service services[CXD2880_PSI_MAX_SERVICES];
	char provider[CXD2880_PSI_NAME_SIZE];
	char network[CXD2880_PSI_NAME_SIZE];
};

struct cxd2880_psi_eit_event {
	uint16_t service_id;
	uint16_t tsid;		/* transport stream the event belongs to */
	uint16_t onid;		/* its original network */
	int has_event;
	char name[CXD2880_PSI_EVENT_NAME_SIZE];
	char text[CXD2880_PSI_EVENT_TEXT_SIZE];
};

struct cxd2880_psi {
	uint8_t buf[4][CXD2880_PSI_BUF_SIZE];
	size_t len[4];
	int nit_pid;
	int onid;
	int tsid;
	int network_id;
	int have_pat;
	int have_sdt;
	int have_nit;
	int have_eit;
	size_t n_services;
	struct cxd2880_psi_service services[CXD2880_PSI_MAX_SERVICES];
	size_t n_events;
	struct cxd2880_psi_eit_event events[CXD2880_PSI_MAX_EVENTS];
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

/*
 * True when every service from the parsed SDT has had an EIT section for the
 * same transport stream and original network. An empty section counts: the
 * caller only needs to know that the service was heard from.
 */
int cxd2880_psi_eit_complete(const struct cxd2880_psi *psi);

#endif /* CXD2880_PSI_H */
