// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the scan JSON/CSV formatter. */

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880_scanout.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void base_result(struct cxd2880_scan_result *r)
{
	memset(r, 0, sizeof(*r));
	r->frequency_hz = 602000000;
	r->bandwidth_hz = 8000000;
	r->system = CXD2880_DVBT;
	r->profile = CXD2880_SCAN_PROFILE_ANY;
	r->plp = -1;
	r->sync = 0;
	r->ts_lock = 1;
	r->snr_mdb = 23000;
	r->signal_pct = 90;
	r->rf_level_mdbm = -46000;
	r->rf_valid = 1;
	r->cell_id = 8152;
	r->onid = 8572;
	r->tsid = 163;
	snprintf(r->provider, sizeof(r->provider), "Rai");
	snprintf(r->network, sizeof(r->network), "Rai DTT");
}

static void check_json_services(void)
{
	struct cxd2880_scan_result r;
	struct cxd2880_scan_service svc[2];
	char line[CXD2880_SCANOUT_LINE_SIZE];

	base_result(&r);
	memset(svc, 0, sizeof(svc));
	svc[0].service_id = 1;
	svc[0].service_type = 0x01;
	snprintf(svc[0].name, sizeof(svc[0].name), "Rai 1");
	snprintf(svc[0].provider, sizeof(svc[0].provider), "Rai");
	svc[0].has_event = 1;
	snprintf(svc[0].event_name, sizeof(svc[0].event_name), "TG1");
	snprintf(svc[0].event_text, sizeof(svc[0].event_text),
		 "Edizione \"sera\"");
	svc[1].service_id = 2;
	svc[1].service_type = 0x02;
	snprintf(svc[1].name, sizeof(svc[1].name), "Rai 2");

	cxd2880_scanout_json(line, sizeof(line), &r, svc, 2);
	CHECK(strstr(line, "\"frequency_hz\":602000000") != NULL);
	CHECK(strstr(line, "\"onid\":8572") != NULL);
	CHECK(strstr(line, "\"provider\":\"Rai\"") != NULL);
	CHECK(strstr(line, "\"services\":[") != NULL);
	CHECK(strstr(line, "\"service_id\":1") != NULL);
	CHECK(strstr(line, "\"name\":\"Rai 1\"") != NULL);
	CHECK(strstr(line, "\"has_event\":1") != NULL);
	CHECK(strstr(line, "\"event_name\":\"TG1\"") != NULL);
	/* The quote inside the event text is escaped, not left raw. */
	CHECK(strstr(line, "Edizione \\\"sera\\\"") != NULL);
	CHECK(strstr(line, "\"service_id\":2") != NULL);
	CHECK(line[strlen(line) - 1] == '}');
}

static void check_json_empty(void)
{
	struct cxd2880_scan_result r;
	char line[CXD2880_SCANOUT_LINE_SIZE];

	base_result(&r);
	r.provider[0] = '\0';
	r.network[0] = '\0';
	cxd2880_scanout_json(line, sizeof(line), &r, NULL, 0);
	CHECK(strstr(line, "\"provider\":\"\"") != NULL);
	CHECK(strstr(line, "\"network\":\"\"") != NULL);
	CHECK(strstr(line, "\"services\":[]") != NULL);
}

static void check_csv(void)
{
	struct cxd2880_scan_result r;
	struct cxd2880_scan_service svc;
	char path[256], buf[1024];
	FILE *fp;
	size_t n;

	base_result(&r);
	snprintf(r.provider, sizeof(r.provider), "Rai, Sport");
	memset(&svc, 0, sizeof(svc));
	svc.service_id = 3;
	svc.service_type = 0x01;
	snprintf(svc.name, sizeof(svc.name), "Rai 3");
	snprintf(svc.provider, sizeof(svc.provider), "Rai");

	snprintf(path, sizeof(path), "/tmp/cxd2880-test-scanout-%d.csv",
		 (int)getpid());
	fp = fopen(path, "w");
	CHECK(fp != NULL);
	if (!fp)
		return;
	cxd2880_scanout_csv_header(fp);
	cxd2880_scanout_csv_row(fp, &r, &svc, 1);
	fclose(fp);

	fp = fopen(path, "r");
	CHECK(fp != NULL);
	if (!fp)
		return;
	n = fread(buf, 1, sizeof(buf) - 1, fp);
	buf[n] = '\0';
	fclose(fp);
	remove(path);

	CHECK(strstr(buf, "provider,network,services") != NULL);
	CHECK(strstr(buf, "\"Rai, Sport\"") != NULL);
	CHECK(strstr(buf, ",3:Rai 3\n") != NULL);
}

static void check_summary(void)
{
	struct cxd2880_scan_service svc[2];
	char buf[256];

	memset(svc, 0, sizeof(svc));
	svc[0].service_id = 1;
	snprintf(svc[0].name, sizeof(svc[0].name), "One");
	svc[1].service_id = 2;
	snprintf(svc[1].name, sizeof(svc[1].name), "Two");
	svc[1].has_event = 1;
	snprintf(svc[1].event_name, sizeof(svc[1].event_name), "News");

	cxd2880_scanout_service_summary(buf, sizeof(buf), svc, 2);
	CHECK(strcmp(buf, "1:One; 2:Two (News)") == 0);
	cxd2880_scanout_service_summary(buf, sizeof(buf), NULL, 0);
	CHECK(strcmp(buf, "-") == 0);
}

int main(void)
{
	check_json_services();
	check_json_empty();
	check_csv();
	check_summary();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: scan output\n");
	return 0;
}
