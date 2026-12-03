// SPDX-License-Identifier: GPL-2.0
/* Unit tests for the stats JSON and table formatters. */

#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_dvbt.h"
#include "cxd2880_dvbt2.h"
#include "cxd2880_stats.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int contains(const char *haystack, const char *needle)
{
	return strstr(haystack, needle) != NULL;
}

static void defaults(struct cxd2880_stats *s)
{
	memset(s, 0, sizeof(*s));
	s->sync = -1;
	s->snr_mdb = -1;
	s->dvbt_cell_id = -1;
	s->dvbt_mode = -1;
	s->dvbt_guard = -1;
	s->dvbt_constellation = -1;
	s->dvbt_hierarchy = -1;
	s->dvbt_code_rate_hp = -1;
	s->dvbt_code_rate_lp = -1;
	s->dvbt_tps_length_indicator = -1;
	s->dvbt_tps_fnum = -1;
	s->dvbt_spectrum_inv = -1;
	s->dvbt2_cell_id = -1;
	s->dvbt2_network_id = -1;
	s->dvbt2_profile = -1;
	s->dvbt2_version = -1;
	s->dvbt2_mode = -1;
	s->dvbt2_guard = -1;
	s->dvbt2_num_data_plps = -1;
	s->dvbt2_active_plp_id = -1;
	s->dvbt2_qam = -1;
	s->dvbt2_code_rate = -1;
	s->dvbt2_l1_change = -1;
	s->dvbt2_plp_error = -1;
	s->dvbt2_spectrum_inv = -1;
	s->dvbt2_l1_post_valid = 0;
	s->dvbt2_bbheader_valid = 0;
}

static void fill_dvbt2(struct cxd2880_stats *s)
{
	defaults(s);
	s->system = CXD2880_DVBT2;
	s->sync = 6;
	s->ts_lock = 1;
	s->snr_mdb = 18400;
	s->signal_pct = 98;
	s->rf_level_mdbm = -45000;
	s->rf_valid = 1;
	s->carrier_offset_hz = 125;
	s->sampling_offset_ppm = -3;
	s->sampling_offset_valid = 1;
	s->packet_errors = 0;
	s->packet_errors_valid = 1;
	s->pre_bit_errors = 12;
	s->pre_bit_total = 4000000;
	s->pre_bit_valid = 1;
	s->post_bit_errors = 3;
	s->post_bit_total = 2000000;
	s->post_bit_valid = 1;
	s->block_errors = 1;
	s->block_total = 1000;
	s->block_valid = 1;
	s->pre_ber_ppb = 3000;
	s->pre_ber_valid = 1;
	s->post_ber_ppb = 1500;
	s->post_ber_valid = 1;
	s->per_ppb = 1000000;
	s->per_valid = 1;
	s->dvbt2_cell_id = 1234;
	s->dvbt2_network_id = 5678;
	s->dvbt2_profile = CXD2880_DVBT2_PROFILE_BASE;
	s->dvbt2_version = CXD2880_DVBT2_V131;
	s->dvbt2_mode = CXD2880_DVBT2_M8K;
	s->dvbt2_guard = CXD2880_DVBT2_G1_32;
	s->dvbt2_num_data_plps = 3;
	s->dvbt2_active_plp_id = 1;
	s->dvbt2_qam = CXD2880_DVBT2_QAM256;
	s->dvbt2_code_rate = CXD2880_DVBT2_R2_3;
	s->dvbt2_inband_ts_rate_bps = 12000000;
	s->dvbt2_inband_ts_rate_valid = 1;
	s->dvbt2_l1_change = 0;
	s->dvbt2_plp_error = 1;
	s->dvbt2_spectrum_inv = 0;
	s->dvbt2_l1_post_valid = 1;
	s->dvbt2_l1_post_sub_slices = 2;
	s->dvbt2_l1_post_num_plps = 4;
	s->dvbt2_l1_post_num_aux = 1;
	s->dvbt2_l1_post_rf_idx = 0;
	s->dvbt2_l1_post_freq_hz = 602000000;
	s->dvbt2_l1_post_freq_valid = 1;
	s->dvbt2_l1_post_fef_type = 0;
	s->dvbt2_l1_post_fef_length = 0;
	s->dvbt2_l1_post_fef_intvl = 0;
	s->dvbt2_bbheader_valid = 1;
	s->dvbt2_bbheader_stream = CXD2880_DVBT2_STREAM_TRANSPORT;
	s->dvbt2_bbheader_single = 1;
	s->dvbt2_bbheader_ccm = 0;
	s->dvbt2_bbheader_issy_indicator = 0;
	s->dvbt2_bbheader_null_deletion = 1;
	s->dvbt2_bbheader_ext = 0;
	s->dvbt2_bbheader_isi = 0;
	s->dvbt2_bbheader_packet_length = 188;
	s->dvbt2_bbheader_data_field_length = 1504;
	s->dvbt2_bbheader_sync_byte = 0x47;
	s->dvbt2_bbheader_issy = 0;
	s->dvbt2_bbheader_plp_mode = CXD2880_DVBT2_PLP_MODE_NM;
}

static void fill_dvbt(struct cxd2880_stats *s)
{
	defaults(s);
	s->system = CXD2880_DVBT;
	s->sync = 6;
	s->ts_lock = 1;
	s->snr_mdb = 21000;
	s->signal_pct = 90;
	s->rf_valid = 0;
	s->carrier_offset_hz = -40;
	s->dvbt_cell_id = 77;
	s->dvbt_mode = CXD2880_DVBT_MODE_8K;
	s->dvbt_guard = CXD2880_DVBT_GUARD_1_16;
	s->dvbt_constellation = CXD2880_DVBT_CONSTELLATION_64QAM;
	s->dvbt_hierarchy = CXD2880_DVBT_HIERARCHY_NON;
	s->dvbt_code_rate_hp = CXD2880_DVBT_CODERATE_2_3;
	s->dvbt_code_rate_lp = CXD2880_DVBT_CODERATE_1_2;
	s->dvbt_tps_length_indicator = 12;
	s->dvbt_tps_fnum = 5;
	s->dvbt_spectrum_inv = 1;
}

static void check_dvbt2_json(void)
{
	struct cxd2880_stats s;
	char buf[4096];
	int ret;

	fill_dvbt2(&s);
	ret = cxd2880_stats_format_json(&s, buf, sizeof(buf));
	CHECK(ret == 0);
	CHECK(contains(buf, "\"system\":\"DVB-T2\""));
	CHECK(contains(buf, "\"sync\":6"));
	CHECK(contains(buf, "\"ts_lock\":1"));
	CHECK(contains(buf, "\"snr_mdb\":18400"));
	CHECK(contains(buf, "\"signal_pct\":98"));
	CHECK(contains(buf, "\"rf_level_mdbm\":-45000"));
	CHECK(contains(buf, "\"rf_valid\":1"));
	CHECK(contains(buf, "\"carrier_offset_hz\":125"));
	CHECK(contains(buf, "\"sampling_offset_ppm\":-3"));
	CHECK(contains(buf, "\"sampling_offset_valid\":1"));
	CHECK(contains(buf, "\"packet_errors\":0"));
	CHECK(contains(buf, "\"packet_errors_valid\":1"));
	CHECK(contains(buf, "\"errors\":{\"pre_bit_errors\":12"));
	CHECK(contains(buf, "\"pre_bit_total\":4000000"));
	CHECK(contains(buf, "\"post_bit_errors\":3"));
	CHECK(contains(buf, "\"post_bit_total\":2000000"));
	CHECK(contains(buf, "\"block_errors\":1"));
	CHECK(contains(buf, "\"block_total\":1000"));
	CHECK(contains(buf, "\"pre_ber_ppb\":3000"));
	CHECK(contains(buf, "\"post_ber_ppb\":1500"));
	CHECK(contains(buf, "\"per_ppb\":1000000"));
	CHECK(contains(buf, "\"dvbt2\":{\"cell_id\":1234"));
	CHECK(contains(buf, "\"network_id\":5678"));
	CHECK(contains(buf, "\"profile\":\"base\""));
	CHECK(contains(buf, "\"version\":\"1.3.1\""));
	CHECK(contains(buf, "\"mode\":\"8K\""));
	CHECK(contains(buf, "\"guard\":\"1/32\""));
	CHECK(contains(buf, "\"num_data_plps\":3"));
	CHECK(contains(buf, "\"active_plp_id\":1"));
	CHECK(contains(buf, "\"qam\":\"256-QAM\""));
	CHECK(contains(buf, "\"code_rate\":\"2/3\""));
	CHECK(contains(buf, "\"inband_ts_rate_bps\":12000000"));
	CHECK(contains(buf, "\"l1_change\":0"));
	CHECK(contains(buf, "\"plp_error\":1"));
	CHECK(contains(buf, "\"spectrum_inv\":\"normal\""));
	CHECK(contains(buf, "\"l1_post\":{\"valid\":1"));
	CHECK(contains(buf, "\"sub_slices\":2"));
	CHECK(contains(buf, "\"num_plps\":4"));
	CHECK(contains(buf, "\"freq_hz\":602000000"));
	CHECK(contains(buf, "\"bb_header\":{\"valid\":1"));
	CHECK(contains(buf, "\"stream_input\":\"transport\""));
	CHECK(contains(buf, "\"user_packet_length\":188"));
	CHECK(contains(buf, "\"data_field_length\":1504"));
	CHECK(contains(buf, "\"plp_mode\":\"normal\""));
	CHECK(!contains(buf, "\"dvbt\":{"));
	CHECK(buf[0] == '{');
	CHECK(buf[strlen(buf) - 1] == '\n');
}

static void check_dvbt2_table(void)
{
	struct cxd2880_stats s;
	char buf[4096];
	int ret;

	fill_dvbt2(&s);
	ret = cxd2880_stats_format_table(&s, buf, sizeof(buf));
	CHECK(ret == 0);
	CHECK(contains(buf, "System               DVB-T2"));
	CHECK(contains(buf, "SNR                  18.4 dB"));
	CHECK(contains(buf, "Signal               98 %"));
	CHECK(contains(buf, "RF level             -45.0 dBm"));
	CHECK(contains(buf, "Carrier offset       +125 Hz"));
	CHECK(contains(buf, "Sampling offset      -3 ppm"));
	CHECK(contains(buf, "Pre-bit errors       12 / 4000000"));
	CHECK(contains(buf, "Pre-bit BER          3.000e-06"));
	CHECK(contains(buf, "Post-bit errors      3 / 2000000"));
	CHECK(contains(buf, "Post-bit BER         1.500e-06"));
	CHECK(contains(buf, "Block errors         1 / 1000"));
	CHECK(contains(buf, "PER                  1.000e-03"));
	CHECK(contains(buf, "Cell ID              1234"));
	CHECK(contains(buf, "Network ID           5678"));
	CHECK(contains(buf, "Profile              base"));
	CHECK(contains(buf, "Version              1.3.1"));
	CHECK(contains(buf, "Mode                 8K"));
	CHECK(contains(buf, "Guard                1/32"));
	CHECK(contains(buf, "Data PLPs            3"));
	CHECK(contains(buf, "Active PLP           1"));
	CHECK(contains(buf, "QAM                  256-QAM"));
	CHECK(contains(buf, "Code rate            2/3"));
	CHECK(contains(buf, "In-band TS rate      12000000 bps"));
	CHECK(contains(buf, "L1 change            no"));
	CHECK(contains(buf, "PLP error            yes"));
	CHECK(contains(buf, "Spectrum             normal"));
	CHECK(contains(buf, "L1 post              4 PLP, 1 aux, 2 slices"));
	CHECK(contains(buf, "L1 post freq         602000000 Hz"));
	CHECK(contains(buf, "BB stream            transport"));
	CHECK(contains(buf, "BB packet length     188"));
	CHECK(contains(buf, "BB data length       1504"));
}

static void check_dvbt(void)
{
	struct cxd2880_stats s;
	char json[4096];
	char table[4096];
	int ret;

	fill_dvbt(&s);
	ret = cxd2880_stats_format_json(&s, json, sizeof(json));
	CHECK(ret == 0);
	CHECK(contains(json, "\"system\":\"DVB-T\""));
	CHECK(contains(json, "\"dvbt\":{\"cell_id\":77"));
	CHECK(contains(json, "\"mode\":\"8K\""));
	CHECK(contains(json, "\"guard\":\"1/16\""));
	CHECK(contains(json, "\"constellation\":\"64-QAM\""));
	CHECK(contains(json, "\"hierarchy\":\"none\""));
	CHECK(contains(json, "\"code_rate_hp\":\"2/3\""));
	CHECK(contains(json, "\"code_rate_lp\":\"1/2\""));
	CHECK(contains(json, "\"tps_length_indicator\":12"));
	CHECK(contains(json, "\"tps_fnum\":5"));
	CHECK(contains(json, "\"spectrum_inv\":\"inverted\""));
	CHECK(contains(json, "\"rf_level_mdbm\":null"));
	CHECK(!contains(json, "\"dvbt2\":{"));

	ret = cxd2880_stats_format_table(&s, table, sizeof(table));
	CHECK(ret == 0);
	CHECK(contains(table, "System               DVB-T\n"));
	CHECK(contains(table, "Constellation        64-QAM"));
	CHECK(contains(table, "Hierarchy            none"));
	CHECK(contains(table, "Code rate HP         2/3"));
	CHECK(contains(table, "Code rate LP         1/2"));
	CHECK(contains(table, "TPS length           12"));
	CHECK(contains(table, "TPS frame            5"));
	CHECK(contains(table, "Spectrum             inverted"));
	CHECK(contains(table, "RF level             n/a"));
}

static void check_unavailable(void)
{
	struct cxd2880_stats s;
	char json[4096];
	char table[4096];
	int ret;

	defaults(&s);
	s.system = CXD2880_DVBT2;
	ret = cxd2880_stats_format_json(&s, json, sizeof(json));
	CHECK(ret == 0);
	CHECK(contains(json, "\"snr_mdb\":null"));
	CHECK(contains(json, "\"sampling_offset_ppm\":null"));
	CHECK(contains(json, "\"packet_errors\":null"));
	CHECK(contains(json, "\"pre_bit_errors\":null"));
	CHECK(contains(json, "\"pre_bit_total\":null"));
	CHECK(contains(json, "\"post_bit_errors\":null"));
	CHECK(contains(json, "\"block_errors\":null"));
	CHECK(contains(json, "\"pre_ber_ppb\":null"));
	CHECK(contains(json, "\"post_ber_ppb\":null"));
	CHECK(contains(json, "\"per_ppb\":null"));
	CHECK(contains(json, "\"dvbt2\":{\"cell_id\":null"));
	CHECK(contains(json, "\"profile\":null"));
	CHECK(contains(json, "\"mode\":null"));

	ret = cxd2880_stats_format_table(&s, table, sizeof(table));
	CHECK(ret == 0);
	CHECK(contains(table, "SNR                  n/a"));
	CHECK(contains(table, "Sampling offset      n/a"));
	CHECK(contains(table, "Packet errors        n/a"));
	CHECK(contains(table, "Pre-bit errors       n/a"));
	CHECK(contains(table, "Pre-bit BER          n/a"));
	CHECK(contains(table, "Post-bit errors      n/a"));
	CHECK(contains(table, "Block errors         n/a"));
	CHECK(contains(table, "PER                  n/a"));
	CHECK(contains(table, "L1 change            n/a"));
	CHECK(contains(table, "PLP error            n/a"));
	CHECK(contains(table, "L1 post              n/a"));
	CHECK(contains(table, "BB stream            n/a"));
}

static void fill_dvbt_info(struct cxd2880_dvbt_info *i)
{
	memset(i, 0, sizeof(*i));
	i->cell_id = 8152;
	i->mode = CXD2880_DVBT_MODE_8K;
	i->guard = CXD2880_DVBT_GUARD_1_8;
	i->constellation = CXD2880_DVBT_CONSTELLATION_64QAM;
	i->hierarchy = CXD2880_DVBT_HIERARCHY_NON;
	i->code_rate_hp = CXD2880_DVBT_CODERATE_3_4;
	i->code_rate_lp = CXD2880_DVBT_CODERATE_1_2;
	i->tps_length_indicator = 12;
	i->tps_fnum = 5;
	i->spectrum_inv = 1;
	i->packet_errors = 7;
	i->packet_errors_valid = 1;
	i->snr_mdb = 19500;
	i->sampling_offset_ppm = -2;
	i->sampling_offset_valid = 1;
	i->signal_pct = 91;
}

static void fill_dvbt2_info(struct cxd2880_dvbt2_info *i)
{
	memset(i, 0, sizeof(*i));
	i->cell_id = 1234;
	i->network_id = 5678;
	i->profile = CXD2880_DVBT2_PROFILE_LITE;
	i->version = CXD2880_DVBT2_V121;
	i->mode = CXD2880_DVBT2_M16K;
	i->guard = CXD2880_DVBT2_G19_256;
	i->num_data_plps = 2;
	i->active_plp_id = 1;
	i->qam = CXD2880_DVBT2_QAM64;
	i->code_rate = CXD2880_DVBT2_R3_4;
	i->inband_ts_rate_bps = 18000000;
	i->inband_ts_rate_valid = 1;
	i->l1_change = 1;
	i->plp_error = 0;
	i->spectrum_inv = 0;
	i->packet_errors = 0;
	i->packet_errors_valid = 1;
	i->snr_mdb = 21000;
	i->sampling_offset_ppm = 4;
	i->sampling_offset_valid = 1;
	i->signal_pct = 96;
	i->l1_post.valid = 1;
	i->l1_post.sub_slices = 3;
	i->l1_post.num_plps = 5;
	i->l1_post.num_aux = 2;
	i->l1_post.rf_idx = 1;
	i->l1_post.freq_hz = 610000000;
	i->l1_post.freq_valid = 1;
	i->l1_post.fef_type = 0;
	i->l1_post.fef_length = 10;
	i->l1_post.fef_intvl = 2;
	i->bb_header.valid = 1;
	i->bb_header.stream_input = CXD2880_DVBT2_STREAM_TRANSPORT;
	i->bb_header.is_single_input_stream = 1;
	i->bb_header.is_constant_coding_modulation = 1;
	i->bb_header.issy_indicator = 0;
	i->bb_header.null_packet_deletion = 1;
	i->bb_header.ext = 0;
	i->bb_header.input_stream_identifier = 0;
	i->bb_header.user_packet_length = 188;
	i->bb_header.data_field_length = 1504;
	i->bb_header.sync_byte = 0x47;
	i->bb_header.issy = 0;
	i->bb_header.plp_mode = CXD2880_DVBT2_PLP_MODE_HEM;
}

static void check_dvbt_info(void)
{
	struct cxd2880_dvbt_info i;
	char json[2048];
	char table[2048];

	fill_dvbt_info(&i);
	CHECK(cxd2880_dvbt_info_format_json(&i, json, sizeof(json)) == 0);
	CHECK(contains(json, "\"cell_id\":8152"));
	CHECK(contains(json, "\"mode\":\"8K\""));
	CHECK(contains(json, "\"guard\":\"1/8\""));
	CHECK(contains(json, "\"constellation\":\"64-QAM\""));
	CHECK(contains(json, "\"code_rate_hp\":\"3/4\""));
	CHECK(contains(json, "\"spectrum_inv\":\"inverted\""));
	CHECK(contains(json, "\"packet_errors\":7"));
	CHECK(contains(json, "\"snr_mdb\":19500"));
	CHECK(contains(json, "\"sampling_offset_ppm\":-2"));
	CHECK(contains(json, "\"signal_pct\":91"));

	CHECK(cxd2880_dvbt_info_format_table(&i, table, sizeof(table)) == 0);
	CHECK(contains(table, "Cell ID              8152"));
	CHECK(contains(table, "Spectrum             inverted"));
	CHECK(contains(table, "Packet errors        7"));
	CHECK(contains(table, "SNR                  19.5 dB"));
	CHECK(contains(table, "Sampling offset      -2 ppm"));
	CHECK(contains(table, "Signal               91 %"));

	memset(&i, 0, sizeof(i));
	i.cell_id = -1;
	i.mode = -1;
	i.guard = -1;
	i.constellation = -1;
	i.hierarchy = -1;
	i.code_rate_hp = -1;
	i.code_rate_lp = -1;
	i.tps_length_indicator = -1;
	i.tps_fnum = -1;
	i.spectrum_inv = -1;
	i.snr_mdb = -1;
	CHECK(cxd2880_dvbt_info_format_json(&i, json, sizeof(json)) == 0);
	CHECK(contains(json, "\"spectrum_inv\":null"));
	CHECK(contains(json, "\"packet_errors\":null"));
	CHECK(contains(json, "\"snr_mdb\":null"));
	CHECK(contains(json, "\"sampling_offset_ppm\":null"));
	CHECK(cxd2880_dvbt_info_format_table(&i, table, sizeof(table)) == 0);
	CHECK(contains(table, "Spectrum             n/a"));
	CHECK(contains(table, "Packet errors        n/a"));
}

static void check_dvbt2_info(void)
{
	struct cxd2880_dvbt2_info i;
	char json[4096];
	char table[4096];

	fill_dvbt2_info(&i);
	CHECK(cxd2880_dvbt2_info_format_json(&i, json, sizeof(json)) == 0);
	CHECK(contains(json, "\"cell_id\":1234"));
	CHECK(contains(json, "\"profile\":\"lite\""));
	CHECK(contains(json, "\"version\":\"1.2.1\""));
	CHECK(contains(json, "\"mode\":\"16K\""));
	CHECK(contains(json, "\"guard\":\"19/256\""));
	CHECK(contains(json, "\"plp_error\":0"));
	CHECK(contains(json, "\"spectrum_inv\":\"normal\""));
	CHECK(contains(json, "\"l1_post\":{\"valid\":1"));
	CHECK(contains(json, "\"sub_slices\":3"));
	CHECK(contains(json, "\"num_plps\":5"));
	CHECK(contains(json, "\"num_aux\":2"));
	CHECK(contains(json, "\"freq_hz\":610000000"));
	CHECK(contains(json, "\"fef_length\":10"));
	CHECK(contains(json, "\"bb_header\":{\"valid\":1"));
	CHECK(contains(json, "\"stream_input\":\"transport\""));
	CHECK(contains(json, "\"constant_coding_modulation\":1"));
	CHECK(contains(json, "\"user_packet_length\":188"));
	CHECK(contains(json, "\"plp_mode\":\"high-efficiency\""));

	CHECK(cxd2880_dvbt2_info_format_table(&i, table, sizeof(table)) == 0);
	CHECK(contains(table, "Profile              lite"));
	CHECK(contains(table, "PLP error            no"));
	CHECK(contains(table, "L1 post              5 PLP, 2 aux, 3 slices"));
	CHECK(contains(table, "L1 post freq         610000000 Hz"));
	CHECK(contains(table, "BB stream            transport"));
	CHECK(contains(table, "BB packet length     188"));
	CHECK(contains(table, "BB data length       1504"));
}

static void check_fast_status(void)
{
	struct cxd2880_status st;
	char json[1024];
	char table[1024];

	memset(&st, 0, sizeof(st));
	st.frequency_hz = 602000000;
	st.bandwidth_hz = 8000000;
	st.standard = CXD2880_DVBT;
	st.sync = 6;
	st.ts_lock = 1;
	st.has_signal = 1;
	st.has_carrier = 1;
	st.has_lock = 1;
	st.snr_mdb = -1;

	CHECK(cxd2880_status_format_json(&st, json, sizeof(json)) == 0);
	CHECK(contains(json, "\"frequency_hz\":602000000"));
	CHECK(contains(json, "\"system\":\"DVB-T\""));
	CHECK(contains(json, "\"sync\":6"));
	CHECK(contains(json, "\"has_lock\":1"));
	CHECK(contains(json, "\"snr_mdb\":null"));

	CHECK(cxd2880_status_format_table(&st, table, sizeof(table)) == 0);
	CHECK(contains(table, "Frequency            602.000 MHz"));
	CHECK(contains(table, "System               DVB-T"));
	CHECK(contains(table, "TS lock              yes"));
	CHECK(contains(table, "Lock                 yes"));
	CHECK(contains(table, "SNR                  n/a"));

	CHECK(cxd2880_status_format_json(NULL, json, sizeof(json)) == -EINVAL);
	CHECK(cxd2880_status_format_json(&st, NULL, sizeof(json)) == -EINVAL);
	CHECK(cxd2880_status_format_table(&st, json, 4) < 0);
}

static void check_errors(void)
{
	struct cxd2880_stats s;
	char small[8];

	fill_dvbt2(&s);
	CHECK(cxd2880_stats_format_json(NULL, small, sizeof(small)) == -EINVAL);
	CHECK(cxd2880_stats_format_json(&s, NULL, sizeof(small)) == -EINVAL);
	CHECK(cxd2880_stats_format_table(NULL, small, sizeof(small)) == -EINVAL);
	CHECK(cxd2880_stats_format_table(&s, NULL, sizeof(small)) == -EINVAL);
	CHECK(cxd2880_stats_format_json(&s, small, sizeof(small)) == -ENOSPC);
	CHECK(cxd2880_stats_format_table(&s, small, sizeof(small)) == -ENOSPC);
}

int main(void)
{
	check_dvbt2_json();
	check_dvbt2_table();
	check_dvbt();
	check_unavailable();
	check_dvbt_info();
	check_dvbt2_info();
	check_fast_status();
	check_errors();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: stats\n");
	return 0;
}
