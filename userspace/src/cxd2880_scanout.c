// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_scanout.c - render a scan result as JSON or CSV.
 *
 * Kept apart from cxd2880_cli.c so the wire format can be unit tested without
 * a tuner.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_scanout.h"

struct outbuf {
	char *buf;
	size_t len;
	size_t off;
};

static void out_appendf(struct outbuf *o, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (o->off >= o->len)
		return;
	va_start(ap, fmt);
	n = vsnprintf(o->buf + o->off, o->len - o->off, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n >= o->len - o->off)
		o->off = o->len - 1;
	else
		o->off += (size_t)n;
}

static void out_escape(struct outbuf *o, const char *s)
{
	const unsigned char *p = (const unsigned char *)s;

	for (; *p; p++) {
		if (*p == '"' || *p == '\\')
			out_appendf(o, "\\%c", *p);
		else if (*p < 0x20)
			out_appendf(o, "\\u%04x", *p);
		else
			out_appendf(o, "%c", *p);
	}
}

static const char *scanout_system(enum cxd2880_std std)
{
	switch (std) {
	case CXD2880_DVBT:
		return "DVB-T";
	case CXD2880_DVBT2:
		return "DVB-T2";
	default:
		return "auto";
	}
}

static const char *scanout_profile(enum cxd2880_scan_profile p)
{
	switch (p) {
	case CXD2880_SCAN_PROFILE_ANY:
		return "any";
	case CXD2880_SCAN_PROFILE_LITE:
		return "lite";
	default:
		return "base";
	}
}

void cxd2880_scanout_json(char *buf, size_t buflen,
			  const struct cxd2880_scan_result *r,
			  const struct cxd2880_scan_service *services,
			  size_t n_services)
{
	struct outbuf o = { buf, buflen, 0 };
	const char *prof;
	size_t i;

	if (!buf || buflen == 0 || !r)
		return;
	prof = r->system == CXD2880_DVBT ? "-" :
	       scanout_profile(r->profile);
	out_appendf(&o,
		    "{\"frequency_hz\":%lu,\"bandwidth_hz\":%lu,"
		    "\"system\":\"%s\",\"profile\":\"%s\",\"plp\":%d,"
		    "\"sync\":%d,\"ts_lock\":%d,\"snr_mdb\":%d,"
		    "\"signal_pct\":%d,\"rf_level_mdbm\":%d,"
		    "\"rf_valid\":%d,\"carrier_offset_hz\":%ld,"
		    "\"cell_id\":%d,\"onid\":%d,\"tsid\":%d,"
		    "\"provider\":\"",
		    (unsigned long)r->frequency_hz,
		    (unsigned long)r->bandwidth_hz, scanout_system(r->system),
		    prof, r->plp, r->sync, r->ts_lock, r->snr_mdb,
		    r->signal_pct, r->rf_level_mdbm, r->rf_valid,
		    (long)r->carrier_offset_hz, r->cell_id, r->onid, r->tsid);
	out_escape(&o, r->provider);
	out_appendf(&o, "\",\"network\":\"");
	out_escape(&o, r->network);
	out_appendf(&o, "\",\"services\":[");
	if (!services)
		n_services = 0;
	for (i = 0; i < n_services; i++) {
		const struct cxd2880_scan_service *s = &services[i];

		if (i)
			out_appendf(&o, ",");
		out_appendf(&o, "{\"service_id\":%u,\"type\":%d,\"name\":\"",
			    (unsigned)s->service_id, s->service_type);
		out_escape(&o, s->name);
		out_appendf(&o, "\",\"provider\":\"");
		out_escape(&o, s->provider);
		out_appendf(&o, "\",\"has_event\":%d,\"event_name\":\"",
			    s->has_event ? 1 : 0);
		out_escape(&o, s->event_name);
		out_appendf(&o, "\",\"event_text\":\"");
		out_escape(&o, s->event_text);
		out_appendf(&o, "\"}");
	}
	out_appendf(&o, "]}");
}

static void csv_quote(FILE *fp, const char *s)
{
	const char *p;

	if (!strchr(s, ',') && !strchr(s, '"') && !strchr(s, '\n')) {
		fputs(s, fp);
		return;
	}
	fputc('"', fp);
	for (p = s; *p; p++) {
		if (*p == '"')
			fputc('"', fp);
		fputc(*p, fp);
	}
	fputc('"', fp);
}

void cxd2880_scanout_csv_header(FILE *fp)
{
	fputs("frequency_hz,bandwidth_hz,system,profile,"
	      "plp,sync,ts_lock,snr_mdb,signal_pct,"
	      "rf_level_mdbm,rf_valid,carrier_offset_hz,"
	      "cell_id,onid,tsid,provider,network,services\n", fp);
}

void cxd2880_scanout_csv_row(FILE *fp,
			     const struct cxd2880_scan_result *r,
			     const struct cxd2880_scan_service *services,
			     size_t n_services)
{
	const char *prof = r->system == CXD2880_DVBT ? "-" :
			   scanout_profile(r->profile);
	char summary[CXD2880_SCANOUT_LINE_SIZE];
	size_t i, off = 0;

	fprintf(fp, "%lu,%lu,%s,%s,%d,%d,%d,%d,%d,%d,%d,%ld,%d,%d,%d,",
		(unsigned long)r->frequency_hz,
		(unsigned long)r->bandwidth_hz, scanout_system(r->system),
		prof, r->plp, r->sync, r->ts_lock, r->snr_mdb,
		r->signal_pct, r->rf_level_mdbm, r->rf_valid,
		(long)r->carrier_offset_hz, r->cell_id, r->onid, r->tsid);
	csv_quote(fp, r->provider);
	fputc(',', fp);
	csv_quote(fp, r->network);
	fputc(',', fp);

	if (!services)
		n_services = 0;
	if (n_services == 0) {
		fputs("-\n", fp);
		return;
	}
	summary[0] = '\0';
	for (i = 0; i < n_services && off < sizeof(summary); i++) {
		int n;

		n = snprintf(summary + off, sizeof(summary) - off, "%s%u:%s",
			     i ? ";" : "", (unsigned)services[i].service_id,
			     services[i].name);
		if (n < 0)
			break;
		if ((size_t)n >= sizeof(summary) - off) {
			off = sizeof(summary) - 1;
			break;
		}
		off += (size_t)n;
	}
	csv_quote(fp, summary);
	fputc('\n', fp);
}

void cxd2880_scanout_service_summary(char *buf, size_t buflen,
				     const struct cxd2880_scan_service *services,
				     size_t n_services)
{
	size_t i, off = 0;

	if (!buf || buflen == 0)
		return;
	buf[0] = '\0';
	if (!services)
		n_services = 0;
	if (n_services == 0) {
		snprintf(buf, buflen, "-");
		return;
	}
	for (i = 0; i < n_services && off < buflen; i++) {
		int n;

		n = snprintf(buf + off, buflen - off, "%s%u:%s%s%s%s",
			     i ? "; " : "", (unsigned)services[i].service_id,
			     services[i].name,
			     services[i].has_event ? " (" : "",
			     services[i].has_event ? services[i].event_name : "",
			     services[i].has_event ? ")" : "");
		if (n < 0)
			break;
		if ((size_t)n >= buflen - off) {
			off = buflen - 1;
			break;
		}
		off += (size_t)n;
	}
}
