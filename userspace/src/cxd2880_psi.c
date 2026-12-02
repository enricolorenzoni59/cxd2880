// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_psi.c - assemble PSI sections from TS packets and pull the DVB
 * identifiers a blind scan reports: transport stream id, original network id
 * and the SDT/NIT names.
 */

#include <string.h>

#include "cxd2880_psi.h"

enum psi_stream {
	PSI_PAT = 0,
	PSI_NIT,
	PSI_SDT,
	PSI_STREAMS,
};

static void psi_copy(char *dst, size_t dstlen, const uint8_t *src,
		     size_t srclen)
{
	size_t n;

	if (dstlen == 0)
		return;
	n = srclen < dstlen - 1 ? srclen : dstlen - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void psi_parse_pat(struct cxd2880_psi *psi, const uint8_t *sec,
			  size_t len)
{
	size_t p;

	if (len < 12 || sec[0] != 0x00 || !(sec[5] & 1))
		return;
	psi->tsid = (sec[3] << 8) | sec[4];
	p = 8;
	while (p + 4 <= len - 4) {
		uint16_t program = (sec[p] << 8) | sec[p + 1];
		uint16_t pid = ((sec[p + 2] & 0x1f) << 8) | sec[p + 3];

		/* Program 0 carries the network PID (NIT). */
		if (program == 0 && pid != 0x1fff)
			psi->nit_pid = pid;
		p += 4;
	}
	psi->have_pat = 1;
}

static void psi_parse_nit(struct cxd2880_psi *psi, const uint8_t *sec,
			  size_t len)
{
	size_t dlen, end, p;

	if (len < 12 || sec[0] != 0x40 || !(sec[5] & 1))
		return;
	psi->network_id = (sec[3] << 8) | sec[4];
	dlen = ((sec[8] & 0x0f) << 8) | sec[9];
	end = 10 + dlen;
	if (end > len - 4)
		return;
	p = 10;
	while (p + 2 <= end) {
		uint8_t tag = sec[p];
		uint8_t l = sec[p + 1];

		p += 2;
		if (p + l > end)
			break;
		if (tag == 0x40 && l >= 1) {
			uint8_t n = sec[p];

			if (n <= l - 1)
				psi_copy(psi->network, sizeof(psi->network),
					 sec + p + 1, n);
		}
		p += l;
	}
	psi->have_nit = 1;
}

static void psi_parse_sdt(struct cxd2880_psi *psi, const uint8_t *sec,
			  size_t len)
{
	size_t p;

	if (len < 12 || sec[0] != 0x42 || !(sec[5] & 1))
		return;
	psi->tsid = (sec[3] << 8) | sec[4];
	psi->onid = (sec[8] << 8) | sec[9];
	p = 11;
	while (p + 5 <= len - 4) {
		size_t dlen = ((sec[p + 3] & 0x0f) << 8) | sec[p + 4];
		size_t dstart = p + 5;
		size_t dend = dstart + dlen;
		size_t q;

		if (dend > len - 4)
			break;
		q = dstart;
		while (q + 2 <= dend) {
			uint8_t tag = sec[q];
			uint8_t l = sec[q + 1];

			q += 2;
			if (q + l > dend)
				break;
			if (tag == 0x48 && l >= 2 && !psi->provider[0]) {
				uint8_t n = sec[q + 1];

				if (2 + n <= l)
					psi_copy(psi->provider,
						 sizeof(psi->provider),
						 sec + q + 2, n);
			}
			q += l;
		}
		p = dend;
	}
	psi->have_sdt = 1;
}

static void psi_parse_section(struct cxd2880_psi *psi, enum psi_stream which,
			      const uint8_t *sec, size_t len)
{
	switch (which) {
	case PSI_PAT:
		psi_parse_pat(psi, sec, len);
		break;
	case PSI_NIT:
		psi_parse_nit(psi, sec, len);
		break;
	case PSI_SDT:
		psi_parse_sdt(psi, sec, len);
		break;
	default:
		break;
	}
}

/* Consume every whole section currently in the buffer. */
static void psi_drain(struct cxd2880_psi *psi, enum psi_stream which)
{
	struct cxd2880_psi_buf {
		uint8_t *data;
		size_t *len;
	} b = {
		psi->buf[which],
		&psi->len[which],
	};

	for (;;) {
		size_t need;

		if (*b.len < 3) {
			/* A lone 0xff is stuffing; anything else is a short
			 * fragment waiting for the next packet. */
			if (*b.len == 1 && b.data[0] == 0xff)
				*b.len = 0;
			return;
		}
		if (b.data[0] == 0xff) {
			*b.len = 0;
			return;
		}
		need = 3 + (((b.data[1] & 0x0f) << 8) | b.data[2]);
		if (need > CXD2880_PSI_BUF_SIZE) {
			*b.len = 0;
			return;
		}
		if (*b.len < need)
			return;
		psi_parse_section(psi, which, b.data, need);
		memmove(b.data, b.data + need, *b.len - need);
		*b.len -= need;
	}
}

static void psi_append(struct cxd2880_psi *psi, enum psi_stream which,
		       const uint8_t *data, size_t len)
{
	size_t *blen = &psi->len[which];

	if (len > CXD2880_PSI_BUF_SIZE || *blen + len > CXD2880_PSI_BUF_SIZE) {
		*blen = 0;
		if (len > CXD2880_PSI_BUF_SIZE)
			return;
	}
	memcpy(psi->buf[which] + *blen, data, len);
	*blen += len;
	psi_drain(psi, which);
}

void cxd2880_psi_init(struct cxd2880_psi *psi)
{
	if (!psi)
		return;
	memset(psi, 0, sizeof(*psi));
	psi->nit_pid = 0x10;
	psi->onid = -1;
	psi->tsid = -1;
	psi->network_id = -1;
}

void cxd2880_psi_feed(struct cxd2880_psi *psi, const uint8_t *pkt)
{
	enum psi_stream which;
	const uint8_t *payload;
	size_t plen;
	int pid, afc, offset;

	if (!psi || !pkt || pkt[0] != 0x47)
		return;

	pid = ((pkt[1] & 0x1f) << 8) | pkt[2];
	if (pid == 0x00)
		which = PSI_PAT;
	else if (pid == psi->nit_pid)
		which = PSI_NIT;
	else if (pid == 0x11)
		which = PSI_SDT;
	else
		return;

	afc = (pkt[3] >> 4) & 0x03;
	offset = 4;
	if (afc & 0x02) {
		size_t alen = pkt[4];

		offset = 5 + alen;
	}
	if (!(afc & 0x01) || offset >= CXD2880_PSI_PKT_SIZE)
		return;
	payload = pkt + offset;
	plen = CXD2880_PSI_PKT_SIZE - offset;

	if (pkt[1] & 0x40) {
		size_t pointer = payload[0];
		size_t start;

		if (1 + pointer > plen)
			return;
		start = 1 + pointer;
		/* The bytes before the pointer finish the previous section. */
		if (pointer && psi->len[which])
			psi_append(psi, which, payload + 1, pointer);
		/* The pointer marks a section boundary: drop any residue. */
		psi->len[which] = 0;
		psi_append(psi, which, payload + start, plen - start);
	} else {
		if (psi->len[which] == 0)
			return;
		psi_append(psi, which, payload, plen);
	}
}

size_t cxd2880_psi_feed_ts(struct cxd2880_psi *psi, const uint8_t *data,
			   size_t len)
{
	size_t i;

	if (!psi || !data)
		return 0;
	for (i = 0; i + CXD2880_PSI_PKT_SIZE <= len; i += CXD2880_PSI_PKT_SIZE)
		cxd2880_psi_feed(psi, data + i);
	return i / CXD2880_PSI_PKT_SIZE;
}

void cxd2880_psi_get(const struct cxd2880_psi *psi,
		     struct cxd2880_psi_result *out)
{
	if (!psi || !out)
		return;
	memset(out, 0, sizeof(*out));
	out->onid = psi->onid;
	out->tsid = psi->tsid;
	out->network_id = psi->network_id;
	out->nit_pid = psi->nit_pid;
	out->have_pat = psi->have_pat;
	out->have_sdt = psi->have_sdt;
	out->have_nit = psi->have_nit;
	memcpy(out->provider, psi->provider, sizeof(out->provider));
	memcpy(out->network, psi->network, sizeof(out->network));
}
