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
