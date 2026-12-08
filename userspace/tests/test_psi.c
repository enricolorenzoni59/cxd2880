// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the PSI section assembler/parser. */

#include <stdio.h>
#include <string.h>

#include "cxd2880_psi.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void make_packet(uint8_t *pkt, int pid, int pusi,
			const uint8_t *payload, size_t plen)
{
	size_t off = 4;

	memset(pkt, 0xff, CXD2880_PSI_PKT_SIZE);
	pkt[0] = 0x47;
	pkt[1] = (uint8_t)((pusi ? 0x40 : 0) | ((pid >> 8) & 0x1f));
	pkt[2] = (uint8_t)(pid & 0xff);
	pkt[3] = 0x10;			/* payload only, continuity 0 */
	if (pusi) {
		pkt[4] = 0;		/* pointer field */
		off = 5;
	}
	if (plen > CXD2880_PSI_PKT_SIZE - off)
		plen = CXD2880_PSI_PKT_SIZE - off;
	memcpy(pkt + off, payload, plen);
}

/* Feed a whole section, splitting it over as many TS packets as needed. */
static void feed_section(struct cxd2880_psi *psi, int pid,
			 const uint8_t *sec, size_t len)
{
	uint8_t pkt[188];
	size_t off = 0;
	int first = 1;

	while (off < len) {
		/* The first packet spends one payload byte on the pointer. */
		size_t chunk = first ? CXD2880_PSI_PKT_SIZE - 5 :
				       CXD2880_PSI_PKT_SIZE - 4;

		if (chunk > len - off)
			chunk = len - off;
		make_packet(pkt, pid, first, sec + off, chunk);
		cxd2880_psi_feed(psi, pkt);
		off += chunk;
		first = 0;
	}
}

static size_t build_pat(uint8_t *sec, int tsid, int nit_pid, int pmt_pid)
{
	size_t slen = 9 + 8;		/* 2 programs, CRC */

	sec[0] = 0x00;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	/* program 0 -> network PID */
	sec[8] = 0;
	sec[9] = 0;
	sec[10] = (uint8_t)(0xe0 | ((nit_pid >> 8) & 0x1f));
	sec[11] = (uint8_t)(nit_pid & 0xff);
	/* program 1 -> PMT */
	sec[12] = 0;
	sec[13] = 1;
	sec[14] = (uint8_t)(0xe0 | ((pmt_pid >> 8) & 0x1f));
	sec[15] = (uint8_t)(pmt_pid & 0xff);
	memset(sec + 16, 0, 4);		/* CRC is not validated */
	return 3 + slen;
}

static size_t build_sdt(uint8_t *sec, int tsid, int onid,
			const uint8_t *descs, size_t ndesc)
{
	size_t slen = 17 + ndesc;	/* services + CRC */

	sec[0] = 0x42;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(onid >> 8);
	sec[9] = (uint8_t)(onid & 0xff);
	sec[10] = 0xff;
	sec[11] = 0x00;
	sec[12] = 0x01;			/* service id 1 */
	sec[13] = 0xfc;
	sec[14] = (uint8_t)(0x80 | ((ndesc >> 8) & 0x0f));
	sec[15] = (uint8_t)(ndesc & 0xff);
	memcpy(sec + 16, descs, ndesc);
	memset(sec + 16 + ndesc, 0, 4);
	return 20 + ndesc;
}

static size_t build_big_pat(uint8_t *sec, int tsid, int nprograms)
{
	size_t slen = 9 + 4 * (size_t)nprograms;
	size_t p = 8;
	int i;

	sec[0] = 0x00;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	for (i = 1; i <= nprograms; i++) {
		int pmt = 0x0100 + i;

		sec[p++] = (uint8_t)(i >> 8);
		sec[p++] = (uint8_t)(i & 0xff);
		sec[p++] = (uint8_t)(0xe0 | ((pmt >> 8) & 0x1f));
		sec[p++] = (uint8_t)(pmt & 0xff);
	}
	memset(sec + p, 0, 4);
	return p + 4;
}

static size_t build_nit(uint8_t *sec, int network_id,
			const uint8_t *descs, size_t ndesc)
{
	size_t slen = 11 + ndesc;

	sec[0] = 0x40;
	sec[1] = (uint8_t)(0xf0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(network_id >> 8);
	sec[4] = (uint8_t)(network_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(0xf0 | ((ndesc >> 8) & 0x0f));
	sec[9] = (uint8_t)(ndesc & 0xff);
	memcpy(sec + 10, descs, ndesc);
	memset(sec + 10 + ndesc, 0, 4);
	return 14 + ndesc;
}

static size_t add_provider_desc(uint8_t *out, const char *name)
{
	size_t n = strlen(name);

	out[0] = 0x48;
	out[1] = (uint8_t)(2 + n);	/* service type + length + name */
	out[2] = 0x01;			/* service type: digital TV */
	out[3] = (uint8_t)n;		/* provider name length */
	memcpy(out + 4, name, n);
	return 4 + n;
}

static size_t add_service_desc(uint8_t *out, int type, const char *provider,
			       const char *name)
{
	size_t pn = strlen(provider);
	size_t nn = strlen(name);
	size_t p = 0;

	out[p++] = 0x48;
	out[p++] = (uint8_t)(3 + pn + nn);
	out[p++] = (uint8_t)type;
	out[p++] = (uint8_t)pn;
	memcpy(out + p, provider, pn);
	p += pn;
	out[p++] = (uint8_t)nn;
	memcpy(out + p, name, nn);
	p += nn;
	return p;
}

static size_t add_short_event_desc(uint8_t *out, const char *lang,
				   const char *name, const char *text)
{
	size_t nn = strlen(name);
	size_t tn = strlen(text);
	size_t p = 0;

	out[p++] = 0x4d;
	out[p++] = (uint8_t)(5 + nn + tn);	/* lang + 2 lengths + text */
	memcpy(out + p, lang, 3);
	p += 3;
	out[p++] = (uint8_t)nn;
	memcpy(out + p, name, nn);
	p += nn;
	out[p++] = (uint8_t)tn;
	memcpy(out + p, text, tn);
	p += tn;
	return p;
}

struct svc_spec {
	int id;
	uint8_t desc[256];
	size_t ndesc;
};

static size_t build_sdt_multi(uint8_t *sec, int tsid, int onid,
			      const struct svc_spec *svcs, size_t n)
{
	size_t body = 0, slen, p = 11;
	size_t i;

	for (i = 0; i < n; i++)
		body += 5 + svcs[i].ndesc;
	slen = 12 + body;

	sec[0] = 0x42;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)(tsid & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(onid >> 8);
	sec[9] = (uint8_t)(onid & 0xff);
	sec[10] = 0xff;
	for (i = 0; i < n; i++) {
		sec[p++] = (uint8_t)(svcs[i].id >> 8);
		sec[p++] = (uint8_t)(svcs[i].id & 0xff);
		sec[p++] = 0xfc;
		sec[p++] = (uint8_t)(0x80 | ((svcs[i].ndesc >> 8) & 0x0f));
		sec[p++] = (uint8_t)(svcs[i].ndesc & 0xff);
		memcpy(sec + p, svcs[i].desc, svcs[i].ndesc);
		p += svcs[i].ndesc;
	}
	memset(sec + p, 0, 4);		/* CRC is not validated */
	return p + 4;
}

static size_t build_eit(uint8_t *sec, int service_id, int table_id,
			int tsid, int onid, const uint8_t *descs, size_t ndesc)
{
	size_t body = 12 + ndesc;
	size_t slen = 15 + body;	/* header + event + CRC */
	size_t p = 14;

	sec[0] = (uint8_t)table_id;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(service_id >> 8);
	sec[4] = (uint8_t)(service_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(tsid >> 8);
	sec[9] = (uint8_t)(tsid & 0xff);
	sec[10] = (uint8_t)(onid >> 8);
	sec[11] = (uint8_t)(onid & 0xff);
	sec[12] = 0;
	sec[13] = (uint8_t)table_id;
	sec[p++] = 0;			/* event id */
	sec[p++] = 1;
	memset(sec + p, 0, 5);		/* start time */
	p += 5;
	memset(sec + p, 0, 3);		/* duration */
	p += 3;
	sec[p++] = 0x80 | ((ndesc >> 8) & 0x0f);
	sec[p++] = (uint8_t)(ndesc & 0xff);
	memcpy(sec + p, descs, ndesc);
	p += ndesc;
	memset(sec + p, 0, 4);		/* CRC is not validated */
	return p + 4;
}

/*
 * An EIT section with no event loop at all: section_length covers only the
 * header and the CRC. This is different from an event with no descriptors.
 */
static size_t build_eit_empty(uint8_t *sec, int service_id, int table_id,
			      int tsid, int onid)
{
	size_t slen = 15;		/* header + CRC, no events */
	size_t p = 14;

	sec[0] = (uint8_t)table_id;
	sec[1] = (uint8_t)(0xb0 | ((slen >> 8) & 0x0f));
	sec[2] = (uint8_t)(slen & 0xff);
	sec[3] = (uint8_t)(service_id >> 8);
	sec[4] = (uint8_t)(service_id & 0xff);
	sec[5] = 0xc1;
	sec[6] = 0;
	sec[7] = 0;
	sec[8] = (uint8_t)(tsid >> 8);
	sec[9] = (uint8_t)(tsid & 0xff);
	sec[10] = (uint8_t)(onid >> 8);
	sec[11] = (uint8_t)(onid & 0xff);
	sec[12] = 0;
	sec[13] = (uint8_t)table_id;
	memset(sec + p, 0, 4);		/* CRC is not validated */
	return p + 4;
}

static size_t add_network_desc(uint8_t *out, const char *name)
{
	size_t n = strlen(name);

	out[0] = 0x40;
	out[1] = (uint8_t)(1 + n);
	out[2] = (uint8_t)n;
	memcpy(out + 3, name, n);
	return 3 + n;
}

static void check_defaults(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;

	cxd2880_psi_init(&psi);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.nit_pid == 0x10);
	CHECK(r.onid == -1);
	CHECK(r.tsid == -1);
	CHECK(r.network_id == -1);
	CHECK(!r.have_pat && !r.have_sdt && !r.have_nit);
	CHECK(r.provider[0] == '\0');
	CHECK(r.network[0] == '\0');
}

static void check_pat(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[64], pkt[188];
	size_t len = build_pat(sec, 0x1234, 0x10, 0x0100);

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x00, 1, sec, len);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_pat);
	CHECK(r.tsid == 0x1234);
	CHECK(r.nit_pid == 0x10);
}

static void check_pat_nit_pid(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t pat[64], nit[64], desc[64], pkt[188];
	size_t plen = build_pat(pat, 0x0777, 0x0020, 0x0200);
	size_t dlen = 0;

	/* A non-network descriptor first, then the network name. */
	desc[dlen++] = 0x41;
	desc[dlen++] = 0x02;
	desc[dlen++] = 0x00;
	desc[dlen++] = 0x01;
	dlen += add_network_desc(desc + dlen, "TestNet");
	{
		size_t nlen = build_nit(nit, 0x00cafe, desc, dlen);

		cxd2880_psi_init(&psi);
		make_packet(pkt, 0x00, 1, pat, plen);
		cxd2880_psi_feed(&psi, pkt);
		cxd2880_psi_get(&psi, &r);
		CHECK(r.nit_pid == 0x0020);

		make_packet(pkt, 0x0020, 1, nit, nlen);
		cxd2880_psi_feed(&psi, pkt);
		cxd2880_psi_get(&psi, &r);
		CHECK(r.have_nit);
		CHECK(r.network_id == 0x00cafe);
		CHECK(strcmp(r.network, "TestNet") == 0);
	}
}

static void check_nit_default_pid(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t nit[64], desc[32], pkt[188];
	size_t dlen = add_network_desc(desc, "DefaultPid");
	size_t nlen = build_nit(nit, 0x0001, desc, dlen);

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x10, 1, nit, nlen);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_nit);
	CHECK(r.network_id == 0x0001);
	CHECK(strcmp(r.network, "DefaultPid") == 0);
}

static void check_sdt_descriptors(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[128], pkt[188], descs[64];
	size_t dlen = 0;

	/* A non-provider descriptor before the provider descriptor. */
	descs[dlen++] = 0x43;
	descs[dlen++] = 0x02;
	descs[dlen++] = 0x00;
	descs[dlen++] = 0x01;
	dlen += add_provider_desc(descs + dlen, "ProviderOne");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sec,
		    build_sdt(sec, 0x4321, 0x5678, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_sdt);
	CHECK(r.tsid == 0x4321);
	CHECK(r.onid == 0x5678);
	CHECK(strcmp(r.provider, "ProviderOne") == 0);
}

static void check_sdt_service_name(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[128], pkt[188], descs[96];
	size_t dlen;

	dlen = add_service_desc(descs, 0x01, "ProviderOne", "Channel One");
	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sec, build_sdt(sec, 0x4321, 0x5678,
						 descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_sdt);
	CHECK(r.n_services == 1);
	CHECK(r.services[0].service_id == 1);
	CHECK(r.services[0].service_type == 0x01);
	CHECK(strcmp(r.services[0].provider, "ProviderOne") == 0);
	CHECK(strcmp(r.services[0].name, "Channel One") == 0);
	/* The legacy single-provider field still mirrors the first service. */
	CHECK(strcmp(r.provider, "ProviderOne") == 0);
	CHECK(!r.services[0].has_event);
	CHECK(!r.have_eit);
}

static void check_sdt_multiple_services(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svcs[3];
	uint8_t sec[256], pkt[188];

	memset(svcs, 0, sizeof(svcs));
	svcs[0].id = 1;
	svcs[0].ndesc = add_service_desc(svcs[0].desc, 0x01, "Alpha",
					 "Alpha One");
	svcs[1].id = 2;
	svcs[1].ndesc = add_service_desc(svcs[1].desc, 0x02, "Beta",
					 "Beta Two");
	svcs[2].id = 3;
	svcs[2].ndesc = add_service_desc(svcs[2].desc, 0x01, "Gamma",
					 "Gamma Three");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sec,
		    build_sdt_multi(sec, 0x0101, 0x0202, svcs, 3));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.n_services == 3);
	CHECK(r.services[0].service_id == 1);
	CHECK(strcmp(r.services[0].name, "Alpha One") == 0);
	CHECK(r.services[1].service_id == 2);
	CHECK(r.services[1].service_type == 0x02);
	CHECK(strcmp(r.services[1].name, "Beta Two") == 0);
	CHECK(r.services[2].service_id == 3);
	CHECK(strcmp(r.services[2].name, "Gamma Three") == 0);
	CHECK(strcmp(r.services[1].provider, "Beta") == 0);
}

static void check_sdt_empty_provider(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svc;
	uint8_t sec[128], pkt[188];

	memset(&svc, 0, sizeof(svc));
	svc.id = 7;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "", "No Provider");
	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sec,
		    build_sdt_multi(sec, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.n_services == 1);
	CHECK(r.services[0].provider[0] == '\0');
	CHECK(strcmp(r.services[0].name, "No Provider") == 0);
	CHECK(r.provider[0] == '\0');
}

static void check_eit_short_event(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svc;
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(&svc, 0, sizeof(svc));
	svc.id = 5;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "Rai", "Rai 1");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);

	dlen = add_short_event_desc(descs, "ita", "Telegiornale",
				    "Edizione della sera");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 5, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_eit);
	CHECK(r.n_services == 1);
	CHECK(r.services[0].has_event);
	CHECK(strcmp(r.services[0].event_name, "Telegiornale") == 0);
	CHECK(strcmp(r.services[0].event_text, "Edizione della sera") == 0);
}

static void check_eit_before_sdt(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svc;
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(&svc, 0, sizeof(svc));
	svc.id = 9;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "", "Nine");

	cxd2880_psi_init(&psi);
	dlen = add_short_event_desc(descs, "eng", "Now", "On air");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 9, 0x4f, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_eit);
	CHECK(r.n_services == 1);
	CHECK(r.services[0].has_event);
	CHECK(strcmp(r.services[0].event_name, "Now") == 0);
}

/*
 * PID 0x12 also carries the EIT of the neighbouring multiplexes. An event
 * from another transport stream must not be attached to a local service that
 * happens to share its service id, and it must not stop a later local EIT
 * from replacing it.
 */
static void check_eit_other_mux_ignored(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svc;
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(&svc, 0, sizeof(svc));
	svc.id = 5;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "Rai", "Rai 1");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);

	dlen = add_short_event_desc(descs, "eng", "Other Mux", "Wrong");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 5, 0x4f, 0x1234, 0x5678, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_eit);
	CHECK(!r.services[0].has_event);

	dlen = add_short_event_desc(descs, "ita", "Telegiornale", "Locale");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 5, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.services[0].has_event);
	CHECK(strcmp(r.services[0].event_name, "Telegiornale") == 0);
}

/* The same check when the foreign EIT arrives before the local SDT. */
static void check_eit_other_mux_before_sdt(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svc;
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(&svc, 0, sizeof(svc));
	svc.id = 9;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "", "Nine");

	cxd2880_psi_init(&psi);
	dlen = add_short_event_desc(descs, "eng", "Other Mux", "Wrong");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 9, 0x4f, 0x1234, 0x5678, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_eit);
	CHECK(r.n_services == 1);
	CHECK(!r.services[0].has_event);
}

/*
 * Identification stops only when every service from the local SDT has had an
 * EIT section, or the grace period expires. Coverage is per transport, so a
 * section for another multiplex does not count.
 */
static void check_eit_coverage(void)
{
	struct cxd2880_psi psi;
	struct svc_spec svcs[2];
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(svcs, 0, sizeof(svcs));
	svcs[0].id = 1;
	svcs[0].ndesc = add_service_desc(svcs[0].desc, 0x01, "", "One");
	svcs[1].id = 2;
	svcs[1].ndesc = add_service_desc(svcs[1].desc, 0x01, "", "Two");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, svcs, 2));
	cxd2880_psi_feed(&psi, pkt);
	CHECK(!cxd2880_psi_eit_complete(&psi));

	dlen = add_short_event_desc(descs, "eng", "One", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 1, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	CHECK(!cxd2880_psi_eit_complete(&psi));

	/* A genuinely empty section still counts as coverage for service 2. */
	make_packet(pkt, 0x12, 1, eit,
		    build_eit_empty(eit, 2, 0x4e, 0x0101, 0x0202));
	cxd2880_psi_feed(&psi, pkt);
	CHECK(cxd2880_psi_eit_complete(&psi));
}

/*
 * Foreign EIT sections used to consume cache slots because the key now
 * includes the transport. Once the SDT fixes the local transport they must be
 * rejected, so a later local event can still be collected.
 */
static void check_eit_foreign_does_not_exhaust_cache(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svcs[2];
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;
	int i;

	memset(svcs, 0, sizeof(svcs));
	svcs[0].id = 1;
	svcs[0].ndesc = add_service_desc(svcs[0].desc, 0x01, "", "One");
	svcs[1].id = 2;
	svcs[1].ndesc = add_service_desc(svcs[1].desc, 0x01, "", "Two");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, svcs, 2));
	cxd2880_psi_feed(&psi, pkt);

	dlen = add_short_event_desc(descs, "eng", "Local One", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 1, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);

	/* 31 other transports reusing service id 1: the cache is 32 entries. */
	for (i = 0; i < 31; i++) {
		make_packet(pkt, 0x12, 1, eit,
			    build_eit(eit, 1, 0x4f,
				      0x2000 + i, 0x3000 + i, descs, dlen));
		cxd2880_psi_feed(&psi, pkt);
	}

	dlen = add_short_event_desc(descs, "eng", "Local Two", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 2, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.n_services == 2);
	CHECK(r.services[0].has_event);
	CHECK(strcmp(r.services[0].event_name, "Local One") == 0);
	CHECK(r.services[1].has_event);
	CHECK(strcmp(r.services[1].event_name, "Local Two") == 0);
}

/*
 * Foreign entries cached before the SDT must be evicted when the local
 * transport becomes known, or they would block the local events.
 */
static void check_eit_foreign_evicted_after_sdt(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svcs[2];
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;
	int i;

	memset(svcs, 0, sizeof(svcs));
	svcs[0].id = 1;
	svcs[0].ndesc = add_service_desc(svcs[0].desc, 0x01, "", "One");
	svcs[1].id = 2;
	svcs[1].ndesc = add_service_desc(svcs[1].desc, 0x01, "", "Two");

	cxd2880_psi_init(&psi);
	dlen = add_short_event_desc(descs, "eng", "Foreign", "");
	for (i = 0; i < CXD2880_PSI_MAX_EVENTS; i++) {
		make_packet(pkt, 0x12, 1, eit,
			    build_eit(eit, 1, 0x4f,
				      0x2000 + i, 0x3000 + i, descs, dlen));
		cxd2880_psi_feed(&psi, pkt);
	}

	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, svcs, 2));
	cxd2880_psi_feed(&psi, pkt);

	dlen = add_short_event_desc(descs, "eng", "Local One", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 1, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	dlen = add_short_event_desc(descs, "eng", "Local Two", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 2, 0x4e, 0x0101, 0x0202, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.n_services == 2);
	CHECK(r.services[0].has_event);
	CHECK(strcmp(r.services[0].event_name, "Local One") == 0);
	CHECK(r.services[1].has_event);
	CHECK(strcmp(r.services[1].event_name, "Local Two") == 0);
}

static void check_eit_coverage_other_mux(void)
{
	struct cxd2880_psi psi;
	struct svc_spec svc;
	uint8_t sdt[128], eit[256], pkt[188], descs[128];
	size_t dlen;

	memset(&svc, 0, sizeof(svc));
	svc.id = 1;
	svc.ndesc = add_service_desc(svc.desc, 0x01, "", "One");

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x11, 1, sdt,
		    build_sdt_multi(sdt, 0x0101, 0x0202, &svc, 1));
	cxd2880_psi_feed(&psi, pkt);

	dlen = add_short_event_desc(descs, "eng", "Other", "");
	make_packet(pkt, 0x12, 1, eit,
		    build_eit(eit, 1, 0x4e, 0x1234, 0x5678, descs, dlen));
	cxd2880_psi_feed(&psi, pkt);
	CHECK(!cxd2880_psi_eit_complete(&psi));
}

static void check_sdt_spanning_packets(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svcs[8];
	uint8_t sec[1024], pkt[188];
	char name[48];
	size_t len, split, i;

	memset(svcs, 0, sizeof(svcs));
	for (i = 0; i < 8; i++) {
		snprintf(name, sizeof(name), "Service %02zu longname", i);
		svcs[i].id = (int)(10 + i);
		svcs[i].ndesc = add_service_desc(svcs[i].desc, 0x01, "P",
						 name);
	}
	len = build_sdt_multi(sec, 0x0abc, 0x0def, svcs, 8);
	CHECK(len > CXD2880_PSI_PKT_SIZE - 5);
	CHECK(len <= 2 * (CXD2880_PSI_PKT_SIZE - 5));

	cxd2880_psi_init(&psi);
	split = CXD2880_PSI_PKT_SIZE - 5;
	make_packet(pkt, 0x11, 1, sec, split);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(!r.have_sdt);
	CHECK(r.n_services == 0);

	make_packet(pkt, 0x11, 0, sec + split, len - split);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_sdt);
	CHECK(r.n_services == 8);
	CHECK(r.services[7].service_id == 17);
	CHECK(strcmp(r.services[7].name, "Service 07 longname") == 0);
}

static void check_service_bound(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	struct svc_spec svcs[CXD2880_PSI_MAX_SERVICES + 4];
	uint8_t sec[CXD2880_PSI_BUF_SIZE];
	size_t i, len, count = CXD2880_PSI_MAX_SERVICES + 4;

	memset(svcs, 0, sizeof(svcs));
	for (i = 0; i < count; i++) {
		char name[24];

		snprintf(name, sizeof(name), "S%02zu", i);
		svcs[i].id = (int)(i + 1);
		svcs[i].ndesc = add_service_desc(svcs[i].desc, 0x01, "", name);
	}

	len = build_sdt_multi(sec, 0x0101, 0x0202, svcs, count);
	cxd2880_psi_init(&psi);
	feed_section(&psi, 0x11, sec, len);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.n_services == CXD2880_PSI_MAX_SERVICES);
}

static void check_multiple_sections_one_packet(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec1[64], sec2[64], pkt[188], payload[128];
	size_t l1 = build_pat(sec1, 0x1111, 0x10, 0x0100);
	size_t l2 = build_pat(sec2, 0x2222, 0x10, 0x0100);

	memcpy(payload, sec1, l1);
	memcpy(payload + l1, sec2, l2);

	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x00, 1, payload, l1 + l2);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_pat);
	CHECK(r.tsid == 0x2222);	/* the later section wins */
}

static void check_section_spanning_packets(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[512], pkt[188];
	size_t len = build_big_pat(sec, 0x09ab, 50);	/* > 183 bytes */
	size_t split = CXD2880_PSI_PKT_SIZE - 5;

	CHECK(len > split);
	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x00, 1, sec, split);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(!r.have_pat);

	make_packet(pkt, 0x00, 0, sec + split, len - split);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_pat);
	CHECK(r.tsid == 0x09ab);
}

static void check_truncated_section(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[512], pkt[188];
	size_t len = build_big_pat(sec, 0x1234, 100);

	CHECK(len > CXD2880_PSI_PKT_SIZE);
	cxd2880_psi_init(&psi);
	make_packet(pkt, 0x00, 1, sec, CXD2880_PSI_PKT_SIZE - 5);
	cxd2880_psi_feed(&psi, pkt);
	cxd2880_psi_get(&psi, &r);
	CHECK(!r.have_pat);
	CHECK(r.tsid == -1);
}

static void check_feed_buffer(void)
{
	struct cxd2880_psi psi;
	struct cxd2880_psi_result r;
	uint8_t sec[64], ts[188 * 2];
	size_t len = build_pat(sec, 0x3344, 0x10, 0x0100);

	cxd2880_psi_init(&psi);
	make_packet(ts, 0x00, 1, sec, len);
	make_packet(ts + 188, 0x11, 1, sec, len);	/* wrong table id */
	CHECK(cxd2880_psi_feed_ts(&psi, ts, sizeof(ts)) == 2);
	cxd2880_psi_get(&psi, &r);
	CHECK(r.have_pat);
	CHECK(r.tsid == 0x3344);
}

int main(void)
{
	check_defaults();
	check_pat();
	check_pat_nit_pid();
	check_nit_default_pid();
	check_sdt_descriptors();
	check_sdt_service_name();
	check_sdt_multiple_services();
	check_sdt_empty_provider();
	check_eit_short_event();
	check_eit_before_sdt();
	check_eit_other_mux_ignored();
	check_eit_other_mux_before_sdt();
	check_eit_coverage();
	check_eit_coverage_other_mux();
	check_eit_foreign_does_not_exhaust_cache();
	check_eit_foreign_evicted_after_sdt();
	check_sdt_spanning_packets();
	check_service_bound();
	check_multiple_sections_one_packet();
	check_section_spanning_packets();
	check_truncated_section();
	check_feed_buffer();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: psi\n");
	return 0;
}
