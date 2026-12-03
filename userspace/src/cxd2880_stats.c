// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_stats.c - kernel-parity monitor snapshot and its formatters.
 *
 * The query half walks the portable core monitor functions and is careful to
 * leave a field unavailable when the demodulator is not ready yet. The
 * formatters are pure functions so the CLI output can be tested on a host
 * without a tuner.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dvbt.h"
#include "cxd2880_dvbt2.h"
#include "cxd2880_err.h"
#include "cxd2880_stats.h"

#ifndef CXD2880_STATS_FORMAT_ONLY
#include "cxd2880_priv.h"
#include "cxd2880_tnrdmd_mon.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"
#endif

/* ------------------------------------------------------------------ */
/* Formatting helpers                                                  */
/* ------------------------------------------------------------------ */

struct sbuf {
	char *buf;
	size_t len;
	size_t pos;
	int truncated;
};

static void sb_init(struct sbuf *sb, char *buf, size_t len)
{
	sb->buf = buf;
	sb->len = len;
	sb->pos = 0;
	sb->truncated = 0;
	if (len)
		buf[0] = '\0';
}

static void sb_puts(struct sbuf *sb, const char *s)
{
	size_t n;

	if (sb->truncated || sb->len == 0)
		return;
	n = strlen(s);
	if (sb->pos + n >= sb->len) {
		sb->truncated = 1;
		return;
	}
	memcpy(sb->buf + sb->pos, s, n);
	sb->pos += n;
	sb->buf[sb->pos] = '\0';
}

static void sb_printf(struct sbuf *sb, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (sb->truncated || sb->len == 0)
		return;
	va_start(ap, fmt);
	n = vsnprintf(sb->buf + sb->pos, sb->len - sb->pos, fmt, ap);
	va_end(ap);
	if (n < 0) {
		sb->truncated = 1;
		return;
	}
	if ((size_t)n >= sb->len - sb->pos) {
		sb->truncated = 1;
		return;
	}
	sb->pos += (size_t)n;
}

static int sb_result(const struct sbuf *sb)
{
	return sb->truncated ? -ENOSPC : 0;
}

static const char *std_name(enum cxd2880_std std)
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

static const char *dvbt_mode_name(int v)
{
	switch (v) {
	case CXD2880_DVBT_MODE_2K:
		return "2K";
	case CXD2880_DVBT_MODE_8K:
		return "8K";
	default:
		return NULL;
	}
}

static const char *dvbt_guard_name(int v)
{
	switch (v) {
	case CXD2880_DVBT_GUARD_1_32:
		return "1/32";
	case CXD2880_DVBT_GUARD_1_16:
		return "1/16";
	case CXD2880_DVBT_GUARD_1_8:
		return "1/8";
	case CXD2880_DVBT_GUARD_1_4:
		return "1/4";
	default:
		return NULL;
	}
}

static const char *dvbt_constellation_name(int v)
{
	switch (v) {
	case CXD2880_DVBT_CONSTELLATION_QPSK:
		return "QPSK";
	case CXD2880_DVBT_CONSTELLATION_16QAM:
		return "16-QAM";
	case CXD2880_DVBT_CONSTELLATION_64QAM:
		return "64-QAM";
	default:
		return NULL;
	}
}

static const char *dvbt_hierarchy_name(int v)
{
	switch (v) {
	case CXD2880_DVBT_HIERARCHY_NON:
		return "none";
	case CXD2880_DVBT_HIERARCHY_1:
		return "1";
	case CXD2880_DVBT_HIERARCHY_2:
		return "2";
	case CXD2880_DVBT_HIERARCHY_4:
		return "4";
	default:
		return NULL;
	}
}

static const char *dvbt_coderate_name(int v)
{
	switch (v) {
	case CXD2880_DVBT_CODERATE_1_2:
		return "1/2";
	case CXD2880_DVBT_CODERATE_2_3:
		return "2/3";
	case CXD2880_DVBT_CODERATE_3_4:
		return "3/4";
	case CXD2880_DVBT_CODERATE_5_6:
		return "5/6";
	case CXD2880_DVBT_CODERATE_7_8:
		return "7/8";
	default:
		return NULL;
	}
}

static const char *dvbt2_mode_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_M2K:
		return "2K";
	case CXD2880_DVBT2_M8K:
		return "8K";
	case CXD2880_DVBT2_M4K:
		return "4K";
	case CXD2880_DVBT2_M1K:
		return "1K";
	case CXD2880_DVBT2_M16K:
		return "16K";
	case CXD2880_DVBT2_M32K:
		return "32K";
	default:
		return NULL;
	}
}

static const char *dvbt2_guard_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_G1_32:
		return "1/32";
	case CXD2880_DVBT2_G1_16:
		return "1/16";
	case CXD2880_DVBT2_G1_8:
		return "1/8";
	case CXD2880_DVBT2_G1_4:
		return "1/4";
	case CXD2880_DVBT2_G1_128:
		return "1/128";
	case CXD2880_DVBT2_G19_128:
		return "19/128";
	case CXD2880_DVBT2_G19_256:
		return "19/256";
	default:
		return NULL;
	}
}

static const char *dvbt2_profile_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_PROFILE_BASE:
		return "base";
	case CXD2880_DVBT2_PROFILE_LITE:
		return "lite";
	case CXD2880_DVBT2_PROFILE_ANY:
		return "any";
	default:
		return NULL;
	}
}

static const char *dvbt2_version_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_V111:
		return "1.1.1";
	case CXD2880_DVBT2_V121:
		return "1.2.1";
	case CXD2880_DVBT2_V131:
		return "1.3.1";
	default:
		return NULL;
	}
}

static const char *dvbt2_qam_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_QPSK:
		return "QPSK";
	case CXD2880_DVBT2_QAM16:
		return "16-QAM";
	case CXD2880_DVBT2_QAM64:
		return "64-QAM";
	case CXD2880_DVBT2_QAM256:
		return "256-QAM";
	default:
		return NULL;
	}
}

static const char *dvbt2_coderate_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_R1_2:
		return "1/2";
	case CXD2880_DVBT2_R3_5:
		return "3/5";
	case CXD2880_DVBT2_R2_3:
		return "2/3";
	case CXD2880_DVBT2_R3_4:
		return "3/4";
	case CXD2880_DVBT2_R4_5:
		return "4/5";
	case CXD2880_DVBT2_R5_6:
		return "5/6";
	case CXD2880_DVBT2_R1_3:
		return "1/3";
	case CXD2880_DVBT2_R2_5:
		return "2/5";
	default:
		return NULL;
	}
}

static const char *spectrum_name(int v)
{
	switch (v) {
	case 0:
		return "normal";
	case 1:
		return "inverted";
	default:
		return NULL;
	}
}

static const char *dvbt2_stream_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_STREAM_GENERIC_PACKETIZED:
		return "generic-packetized";
	case CXD2880_DVBT2_STREAM_GENERIC_CONTINUOUS:
		return "generic-continuous";
	case CXD2880_DVBT2_STREAM_GENERIC_ENCAPSULATED:
		return "generic-encapsulated";
	case CXD2880_DVBT2_STREAM_TRANSPORT:
		return "transport";
	default:
		return NULL;
	}
}

static const char *dvbt2_plp_mode_name(int v)
{
	switch (v) {
	case CXD2880_DVBT2_PLP_MODE_NOTSPECIFIED:
		return "not-specified";
	case CXD2880_DVBT2_PLP_MODE_NM:
		return "normal";
	case CXD2880_DVBT2_PLP_MODE_HEM:
		return "high-efficiency";
	default:
		return NULL;
	}
}

/* Emit an int or the JSON null literal for a -1 "unavailable" sentinel. */
static void json_opt_int(struct sbuf *sb, int v)
{
	if (v < 0)
		sb_puts(sb, "null");
	else
		sb_printf(sb, "%d", v);
}

/* Emit a quoted enum name or null. */
static void json_opt_name(struct sbuf *sb, const char *name)
{
	if (!name)
		sb_puts(sb, "null");
	else
		sb_printf(sb, "\"%s\"", name);
}

static void json_opt_u32(struct sbuf *sb, uint32_t v, int valid)
{
	if (valid)
		sb_printf(sb, "%lu", (unsigned long)v);
	else
		sb_puts(sb, "null");
}

int cxd2880_stats_format_json(const struct cxd2880_stats *stats,
			      char *buf, size_t len)
{
	struct sbuf sb;

	if (!stats || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	sb_printf(&sb, "{\"system\":\"%s\"", std_name(stats->system));
	sb_printf(&sb, ",\"sync\":%d", stats->sync);
	sb_printf(&sb, ",\"ts_lock\":%d", stats->ts_lock);
	sb_puts(&sb, ",\"snr_mdb\":");
	json_opt_int(&sb, stats->snr_mdb);
	sb_printf(&sb, ",\"signal_pct\":%d", stats->signal_pct);
	sb_puts(&sb, ",\"rf_level_mdbm\":");
	if (stats->rf_valid)
		sb_printf(&sb, "%d", stats->rf_level_mdbm);
	else
		sb_puts(&sb, "null");
	sb_printf(&sb, ",\"rf_valid\":%d", stats->rf_valid ? 1 : 0);
	sb_printf(&sb, ",\"carrier_offset_hz\":%ld",
		  (long)stats->carrier_offset_hz);
	sb_puts(&sb, ",\"sampling_offset_ppm\":");
	if (stats->sampling_offset_valid)
		sb_printf(&sb, "%d", stats->sampling_offset_ppm);
	else
		sb_puts(&sb, "null");
	sb_printf(&sb, ",\"sampling_offset_valid\":%d",
		  stats->sampling_offset_valid ? 1 : 0);
	sb_puts(&sb, ",\"packet_errors\":");
	json_opt_u32(&sb, stats->packet_errors, stats->packet_errors_valid);
	sb_printf(&sb, ",\"packet_errors_valid\":%d",
		  stats->packet_errors_valid ? 1 : 0);

	sb_puts(&sb, ",\"errors\":{\"pre_bit_errors\":");
	json_opt_u32(&sb, stats->pre_bit_errors, stats->pre_bit_valid);
	sb_puts(&sb, ",\"pre_bit_total\":");
	json_opt_u32(&sb, stats->pre_bit_total, stats->pre_bit_valid);
	sb_puts(&sb, ",\"post_bit_errors\":");
	json_opt_u32(&sb, stats->post_bit_errors, stats->post_bit_valid);
	sb_puts(&sb, ",\"post_bit_total\":");
	json_opt_u32(&sb, stats->post_bit_total, stats->post_bit_valid);
	sb_puts(&sb, ",\"block_errors\":");
	json_opt_u32(&sb, stats->block_errors, stats->block_valid);
	sb_puts(&sb, ",\"block_total\":");
	json_opt_u32(&sb, stats->block_total, stats->block_valid);
	sb_puts(&sb, ",\"pre_ber_ppb\":");
	json_opt_u32(&sb, stats->pre_ber_ppb, stats->pre_ber_valid);
	sb_puts(&sb, ",\"post_ber_ppb\":");
	json_opt_u32(&sb, stats->post_ber_ppb, stats->post_ber_valid);
	sb_puts(&sb, ",\"per_ppb\":");
	json_opt_u32(&sb, stats->per_ppb, stats->per_valid);
	sb_puts(&sb, "}");

	if (stats->system == CXD2880_DVBT) {
		sb_puts(&sb, ",\"dvbt\":{\"cell_id\":");
		json_opt_int(&sb, stats->dvbt_cell_id);
		sb_puts(&sb, ",\"mode\":");
		json_opt_name(&sb, dvbt_mode_name(stats->dvbt_mode));
		sb_puts(&sb, ",\"guard\":");
		json_opt_name(&sb, dvbt_guard_name(stats->dvbt_guard));
		sb_puts(&sb, ",\"constellation\":");
		json_opt_name(&sb,
			      dvbt_constellation_name(stats->dvbt_constellation));
		sb_puts(&sb, ",\"hierarchy\":");
		json_opt_name(&sb, dvbt_hierarchy_name(stats->dvbt_hierarchy));
		sb_puts(&sb, ",\"code_rate_hp\":");
		json_opt_name(&sb, dvbt_coderate_name(stats->dvbt_code_rate_hp));
		sb_puts(&sb, ",\"code_rate_lp\":");
		json_opt_name(&sb, dvbt_coderate_name(stats->dvbt_code_rate_lp));
		sb_puts(&sb, ",\"tps_length_indicator\":");
		json_opt_int(&sb, stats->dvbt_tps_length_indicator);
		sb_puts(&sb, ",\"tps_fnum\":");
		json_opt_int(&sb, stats->dvbt_tps_fnum);
		sb_puts(&sb, ",\"spectrum_inv\":");
		json_opt_name(&sb, spectrum_name(stats->dvbt_spectrum_inv));
		sb_puts(&sb, "}");
	} else if (stats->system == CXD2880_DVBT2) {
		sb_puts(&sb, ",\"dvbt2\":{\"cell_id\":");
		json_opt_int(&sb, stats->dvbt2_cell_id);
		sb_puts(&sb, ",\"network_id\":");
		json_opt_int(&sb, stats->dvbt2_network_id);
		sb_puts(&sb, ",\"profile\":");
		json_opt_name(&sb, dvbt2_profile_name(stats->dvbt2_profile));
		sb_puts(&sb, ",\"version\":");
		json_opt_name(&sb, dvbt2_version_name(stats->dvbt2_version));
		sb_puts(&sb, ",\"mode\":");
		json_opt_name(&sb, dvbt2_mode_name(stats->dvbt2_mode));
		sb_puts(&sb, ",\"guard\":");
		json_opt_name(&sb, dvbt2_guard_name(stats->dvbt2_guard));
		sb_puts(&sb, ",\"num_data_plps\":");
		json_opt_int(&sb, stats->dvbt2_num_data_plps);
		sb_puts(&sb, ",\"active_plp_id\":");
		json_opt_int(&sb, stats->dvbt2_active_plp_id);
		sb_puts(&sb, ",\"qam\":");
		json_opt_name(&sb, dvbt2_qam_name(stats->dvbt2_qam));
		sb_puts(&sb, ",\"code_rate\":");
		json_opt_name(&sb, dvbt2_coderate_name(stats->dvbt2_code_rate));
		sb_puts(&sb, ",\"inband_ts_rate_bps\":");
		json_opt_u32(&sb, stats->dvbt2_inband_ts_rate_bps,
			     stats->dvbt2_inband_ts_rate_valid);
		sb_puts(&sb, ",\"l1_change\":");
		json_opt_int(&sb, stats->dvbt2_l1_change);
		sb_puts(&sb, ",\"plp_error\":");
		json_opt_int(&sb, stats->dvbt2_plp_error);
		sb_puts(&sb, ",\"spectrum_inv\":");
		json_opt_name(&sb, spectrum_name(stats->dvbt2_spectrum_inv));
		sb_puts(&sb, ",\"l1_post\":{\"valid\":");
		sb_printf(&sb, "%d", stats->dvbt2_l1_post_valid ? 1 : 0);
		sb_puts(&sb, ",\"sub_slices\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_sub_slices : -1);
		sb_puts(&sb, ",\"num_plps\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_num_plps : -1);
		sb_puts(&sb, ",\"num_aux\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_num_aux : -1);
		sb_puts(&sb, ",\"rf_idx\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_rf_idx : -1);
		sb_puts(&sb, ",\"freq_hz\":");
		json_opt_u32(&sb, stats->dvbt2_l1_post_freq_hz,
			     stats->dvbt2_l1_post_valid &&
			     stats->dvbt2_l1_post_freq_valid);
		sb_puts(&sb, ",\"fef_type\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_fef_type : -1);
		sb_puts(&sb, ",\"fef_length\":");
		json_opt_u32(&sb, stats->dvbt2_l1_post_fef_length,
			     stats->dvbt2_l1_post_valid);
		sb_puts(&sb, ",\"fef_intvl\":");
		json_opt_int(&sb, stats->dvbt2_l1_post_valid ?
			     stats->dvbt2_l1_post_fef_intvl : -1);
		sb_puts(&sb, "},\"bb_header\":{\"valid\":");
		sb_printf(&sb, "%d", stats->dvbt2_bbheader_valid ? 1 : 0);
		sb_puts(&sb, ",\"stream_input\":");
		json_opt_name(&sb, stats->dvbt2_bbheader_valid ?
			      dvbt2_stream_name(stats->dvbt2_bbheader_stream) :
			      NULL);
		sb_puts(&sb, ",\"single_input_stream\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_single : -1);
		sb_puts(&sb, ",\"constant_coding_modulation\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_ccm : -1);
		sb_puts(&sb, ",\"issy_indicator\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_issy_indicator : -1);
		sb_puts(&sb, ",\"null_packet_deletion\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_null_deletion : -1);
		sb_puts(&sb, ",\"ext\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_ext : -1);
		sb_puts(&sb, ",\"isi\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_isi : -1);
		sb_puts(&sb, ",\"user_packet_length\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_packet_length : -1);
		sb_puts(&sb, ",\"data_field_length\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_data_field_length : -1);
		sb_puts(&sb, ",\"sync_byte\":");
		json_opt_int(&sb, stats->dvbt2_bbheader_valid ?
			     stats->dvbt2_bbheader_sync_byte : -1);
		sb_puts(&sb, ",\"issy\":");
		json_opt_u32(&sb, stats->dvbt2_bbheader_issy,
			     stats->dvbt2_bbheader_valid);
		sb_puts(&sb, ",\"plp_mode\":");
		json_opt_name(&sb, stats->dvbt2_bbheader_valid ?
			      dvbt2_plp_mode_name(stats->dvbt2_bbheader_plp_mode) :
			      NULL);
		sb_puts(&sb, "}");
		sb_puts(&sb, "}");
	}

	sb_puts(&sb, "}\n");
	return sb_result(&sb);
}

static void table_line(struct sbuf *sb, const char *key, const char *value)
{
	sb_printf(sb, "%-20s %s\n", key, value);
}

static void table_int(struct sbuf *sb, const char *key, int v)
{
	if (v < 0)
		table_line(sb, key, "n/a");
	else
		sb_printf(sb, "%-20s %d\n", key, v);
}

static void table_ratio(struct sbuf *sb, const char *key, uint32_t errors,
			uint32_t total, int valid)
{
	if (valid)
		sb_printf(sb, "%-20s %lu / %lu\n", key,
			  (unsigned long)errors, (unsigned long)total);
	else
		table_line(sb, key, "n/a");
}

static void table_ber(struct sbuf *sb, const char *key, uint32_t ppb,
		      int valid)
{
	char tmp[64];

	if (valid) {
		snprintf(tmp, sizeof(tmp), "%.3e", ppb / 1e9);
		table_line(sb, key, tmp);
	} else {
		table_line(sb, key, "n/a");
	}
}

static void table_name(struct sbuf *sb, const char *key, const char *name)
{
	table_line(sb, key, name ? name : "n/a");
}

int cxd2880_stats_format_table(const struct cxd2880_stats *stats,
			       char *buf, size_t len)
{
	struct sbuf sb;
	char tmp[64];

	if (!stats || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	table_line(&sb, "System", std_name(stats->system));
	table_int(&sb, "Sync", stats->sync);
	table_line(&sb, "TS lock", stats->ts_lock ? "yes" : "no");
	if (stats->snr_mdb >= 0) {
		snprintf(tmp, sizeof(tmp), "%.1f dB",
			 stats->snr_mdb / 1000.0);
		table_line(&sb, "SNR", tmp);
	} else {
		table_line(&sb, "SNR", "n/a");
	}
	snprintf(tmp, sizeof(tmp), "%d %%", stats->signal_pct);
	table_line(&sb, "Signal", tmp);
	if (stats->rf_valid) {
		snprintf(tmp, sizeof(tmp), "%.1f dBm",
			 stats->rf_level_mdbm / 1000.0);
		table_line(&sb, "RF level", tmp);
	} else {
		table_line(&sb, "RF level", "n/a");
	}
	snprintf(tmp, sizeof(tmp), "%+ld Hz", (long)stats->carrier_offset_hz);
	table_line(&sb, "Carrier offset", tmp);
	if (stats->sampling_offset_valid) {
		snprintf(tmp, sizeof(tmp), "%d ppm", stats->sampling_offset_ppm);
		table_line(&sb, "Sampling offset", tmp);
	} else {
		table_line(&sb, "Sampling offset", "n/a");
	}
	if (stats->packet_errors_valid) {
		snprintf(tmp, sizeof(tmp), "%lu",
			 (unsigned long)stats->packet_errors);
		table_line(&sb, "Packet errors", tmp);
	} else {
		table_line(&sb, "Packet errors", "n/a");
	}
	table_ratio(&sb, "Pre-bit errors", stats->pre_bit_errors,
		    stats->pre_bit_total, stats->pre_bit_valid);
	table_ber(&sb, "Pre-bit BER", stats->pre_ber_ppb,
		  stats->pre_ber_valid);
	table_ratio(&sb, "Post-bit errors", stats->post_bit_errors,
		    stats->post_bit_total, stats->post_bit_valid);
	table_ber(&sb, "Post-bit BER", stats->post_ber_ppb,
		  stats->post_ber_valid);
	table_ratio(&sb, "Block errors", stats->block_errors,
		    stats->block_total, stats->block_valid);
	table_ber(&sb, "PER", stats->per_ppb, stats->per_valid);

	if (stats->system == CXD2880_DVBT) {
		table_int(&sb, "Cell ID", stats->dvbt_cell_id);
		table_name(&sb, "Mode", dvbt_mode_name(stats->dvbt_mode));
		table_name(&sb, "Guard", dvbt_guard_name(stats->dvbt_guard));
		table_name(&sb, "Constellation",
			   dvbt_constellation_name(stats->dvbt_constellation));
		table_name(&sb, "Hierarchy",
			   dvbt_hierarchy_name(stats->dvbt_hierarchy));
		table_name(&sb, "Code rate HP",
			   dvbt_coderate_name(stats->dvbt_code_rate_hp));
		table_name(&sb, "Code rate LP",
			   dvbt_coderate_name(stats->dvbt_code_rate_lp));
		table_int(&sb, "TPS length", stats->dvbt_tps_length_indicator);
		table_int(&sb, "TPS frame", stats->dvbt_tps_fnum);
		table_name(&sb, "Spectrum", spectrum_name(stats->dvbt_spectrum_inv));
	} else if (stats->system == CXD2880_DVBT2) {
		table_int(&sb, "Cell ID", stats->dvbt2_cell_id);
		table_int(&sb, "Network ID", stats->dvbt2_network_id);
		table_name(&sb, "Profile",
			   dvbt2_profile_name(stats->dvbt2_profile));
		table_name(&sb, "Version",
			   dvbt2_version_name(stats->dvbt2_version));
		table_name(&sb, "Mode", dvbt2_mode_name(stats->dvbt2_mode));
		table_name(&sb, "Guard", dvbt2_guard_name(stats->dvbt2_guard));
		table_int(&sb, "Data PLPs", stats->dvbt2_num_data_plps);
		table_int(&sb, "Active PLP", stats->dvbt2_active_plp_id);
		table_name(&sb, "QAM", dvbt2_qam_name(stats->dvbt2_qam));
		table_name(&sb, "Code rate",
			   dvbt2_coderate_name(stats->dvbt2_code_rate));
		if (stats->dvbt2_inband_ts_rate_valid) {
			snprintf(tmp, sizeof(tmp), "%lu bps",
				 (unsigned long)stats->dvbt2_inband_ts_rate_bps);
			table_line(&sb, "In-band TS rate", tmp);
		} else {
			table_line(&sb, "In-band TS rate", "n/a");
		}
		if (stats->dvbt2_l1_change >= 0)
			table_line(&sb, "L1 change",
				   stats->dvbt2_l1_change ? "yes" : "no");
		else
			table_line(&sb, "L1 change", "n/a");
		if (stats->dvbt2_plp_error >= 0)
			table_line(&sb, "PLP error",
				   stats->dvbt2_plp_error ? "yes" : "no");
		else
			table_line(&sb, "PLP error", "n/a");
		table_name(&sb, "Spectrum",
			   spectrum_name(stats->dvbt2_spectrum_inv));
		if (stats->dvbt2_l1_post_valid) {
			sb_printf(&sb, "%-20s %d PLP, %d aux, %d slices\n",
				  "L1 post", stats->dvbt2_l1_post_num_plps,
				  stats->dvbt2_l1_post_num_aux,
				  stats->dvbt2_l1_post_sub_slices);
			if (stats->dvbt2_l1_post_freq_valid) {
				snprintf(tmp, sizeof(tmp), "%lu Hz",
					 (unsigned long)stats->dvbt2_l1_post_freq_hz);
				table_line(&sb, "L1 post freq", tmp);
			} else {
				table_line(&sb, "L1 post freq", "n/a");
			}
		} else {
			table_line(&sb, "L1 post", "n/a");
			table_line(&sb, "L1 post freq", "n/a");
		}
		if (stats->dvbt2_bbheader_valid) {
			table_name(&sb, "BB stream",
				   dvbt2_stream_name(stats->dvbt2_bbheader_stream));
			table_int(&sb, "BB packet length",
				  stats->dvbt2_bbheader_packet_length);
			table_int(&sb, "BB data length",
				  stats->dvbt2_bbheader_data_field_length);
		} else {
			table_line(&sb, "BB stream", "n/a");
			table_line(&sb, "BB packet length", "n/a");
			table_line(&sb, "BB data length", "n/a");
		}
	}

	return sb_result(&sb);
}

/* ------------------------------------------------------------------ */
/* Info and fast-status formatters                                     */
/* ------------------------------------------------------------------ */

int cxd2880_dvbt_info_format_json(const struct cxd2880_dvbt_info *info,
				  char *buf, size_t len)
{
	struct sbuf sb;

	if (!info || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	sb_puts(&sb, "{\"cell_id\":");
	json_opt_int(&sb, info->cell_id);
	sb_puts(&sb, ",\"mode\":");
	json_opt_name(&sb, dvbt_mode_name(info->mode));
	sb_puts(&sb, ",\"guard\":");
	json_opt_name(&sb, dvbt_guard_name(info->guard));
	sb_puts(&sb, ",\"constellation\":");
	json_opt_name(&sb, dvbt_constellation_name(info->constellation));
	sb_puts(&sb, ",\"hierarchy\":");
	json_opt_name(&sb, dvbt_hierarchy_name(info->hierarchy));
	sb_puts(&sb, ",\"code_rate_hp\":");
	json_opt_name(&sb, dvbt_coderate_name(info->code_rate_hp));
	sb_puts(&sb, ",\"code_rate_lp\":");
	json_opt_name(&sb, dvbt_coderate_name(info->code_rate_lp));
	sb_puts(&sb, ",\"tps_length_indicator\":");
	json_opt_int(&sb, info->tps_length_indicator);
	sb_puts(&sb, ",\"tps_fnum\":");
	json_opt_int(&sb, info->tps_fnum);
	sb_puts(&sb, ",\"spectrum_inv\":");
	json_opt_name(&sb, spectrum_name(info->spectrum_inv));
	sb_puts(&sb, ",\"packet_errors\":");
	json_opt_u32(&sb, info->packet_errors, info->packet_errors_valid);
	sb_puts(&sb, ",\"snr_mdb\":");
	json_opt_int(&sb, info->snr_mdb);
	sb_puts(&sb, ",\"sampling_offset_ppm\":");
	if (info->sampling_offset_valid)
		sb_printf(&sb, "%d", info->sampling_offset_ppm);
	else
		sb_puts(&sb, "null");
	sb_printf(&sb, ",\"signal_pct\":%d}\n", info->signal_pct);
	return sb_result(&sb);
}

int cxd2880_dvbt_info_format_table(const struct cxd2880_dvbt_info *info,
				   char *buf, size_t len)
{
	struct sbuf sb;
	char tmp[64];

	if (!info || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	table_int(&sb, "Cell ID", info->cell_id);
	table_name(&sb, "Mode", dvbt_mode_name(info->mode));
	table_name(&sb, "Guard", dvbt_guard_name(info->guard));
	table_name(&sb, "Constellation",
		   dvbt_constellation_name(info->constellation));
	table_name(&sb, "Hierarchy", dvbt_hierarchy_name(info->hierarchy));
	table_name(&sb, "Code rate HP",
		   dvbt_coderate_name(info->code_rate_hp));
	table_name(&sb, "Code rate LP",
		   dvbt_coderate_name(info->code_rate_lp));
	table_int(&sb, "TPS length", info->tps_length_indicator);
	table_int(&sb, "TPS frame", info->tps_fnum);
	table_name(&sb, "Spectrum", spectrum_name(info->spectrum_inv));
	if (info->packet_errors_valid) {
		snprintf(tmp, sizeof(tmp), "%lu",
			 (unsigned long)info->packet_errors);
		table_line(&sb, "Packet errors", tmp);
	} else {
		table_line(&sb, "Packet errors", "n/a");
	}
	if (info->snr_mdb >= 0) {
		snprintf(tmp, sizeof(tmp), "%.1f dB", info->snr_mdb / 1000.0);
		table_line(&sb, "SNR", tmp);
	} else {
		table_line(&sb, "SNR", "n/a");
	}
	if (info->sampling_offset_valid) {
		snprintf(tmp, sizeof(tmp), "%d ppm", info->sampling_offset_ppm);
		table_line(&sb, "Sampling offset", tmp);
	} else {
		table_line(&sb, "Sampling offset", "n/a");
	}
	snprintf(tmp, sizeof(tmp), "%d %%", info->signal_pct);
	table_line(&sb, "Signal", tmp);

	return sb_result(&sb);
}

int cxd2880_dvbt2_info_format_json(const struct cxd2880_dvbt2_info *info,
				   char *buf, size_t len)
{
	struct sbuf sb;

	if (!info || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	sb_puts(&sb, "{\"cell_id\":");
	json_opt_int(&sb, info->cell_id);
	sb_puts(&sb, ",\"network_id\":");
	json_opt_int(&sb, info->network_id);
	sb_puts(&sb, ",\"profile\":");
	json_opt_name(&sb, dvbt2_profile_name(info->profile));
	sb_puts(&sb, ",\"version\":");
	json_opt_name(&sb, dvbt2_version_name(info->version));
	sb_puts(&sb, ",\"mode\":");
	json_opt_name(&sb, dvbt2_mode_name(info->mode));
	sb_puts(&sb, ",\"guard\":");
	json_opt_name(&sb, dvbt2_guard_name(info->guard));
	sb_puts(&sb, ",\"num_data_plps\":");
	json_opt_int(&sb, info->num_data_plps);
	sb_puts(&sb, ",\"active_plp_id\":");
	json_opt_int(&sb, info->active_plp_id);
	sb_puts(&sb, ",\"qam\":");
	json_opt_name(&sb, dvbt2_qam_name(info->qam));
	sb_puts(&sb, ",\"code_rate\":");
	json_opt_name(&sb, dvbt2_coderate_name(info->code_rate));
	sb_puts(&sb, ",\"inband_ts_rate_bps\":");
	json_opt_u32(&sb, info->inband_ts_rate_bps,
		     info->inband_ts_rate_valid);
	sb_puts(&sb, ",\"l1_change\":");
	json_opt_int(&sb, info->l1_change);
	sb_puts(&sb, ",\"plp_error\":");
	json_opt_int(&sb, info->plp_error);
	sb_puts(&sb, ",\"spectrum_inv\":");
	json_opt_name(&sb, spectrum_name(info->spectrum_inv));
	sb_puts(&sb, ",\"packet_errors\":");
	json_opt_u32(&sb, info->packet_errors, info->packet_errors_valid);
	sb_puts(&sb, ",\"snr_mdb\":");
	json_opt_int(&sb, info->snr_mdb);
	sb_puts(&sb, ",\"sampling_offset_ppm\":");
	if (info->sampling_offset_valid)
		sb_printf(&sb, "%d", info->sampling_offset_ppm);
	else
		sb_puts(&sb, "null");
	sb_printf(&sb, ",\"signal_pct\":%d", info->signal_pct);
	sb_puts(&sb, ",\"l1_post\":{\"valid\":");
	sb_printf(&sb, "%d", info->l1_post.valid ? 1 : 0);
	sb_puts(&sb, ",\"sub_slices\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.sub_slices : -1);
	sb_puts(&sb, ",\"num_plps\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.num_plps : -1);
	sb_puts(&sb, ",\"num_aux\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.num_aux : -1);
	sb_puts(&sb, ",\"rf_idx\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.rf_idx : -1);
	sb_puts(&sb, ",\"freq_hz\":");
	json_opt_u32(&sb, info->l1_post.freq_hz,
		     info->l1_post.valid && info->l1_post.freq_valid);
	sb_puts(&sb, ",\"fef_type\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.fef_type : -1);
	sb_puts(&sb, ",\"fef_length\":");
	json_opt_u32(&sb, info->l1_post.fef_length, info->l1_post.valid);
	sb_puts(&sb, ",\"fef_intvl\":");
	json_opt_int(&sb, info->l1_post.valid ? info->l1_post.fef_intvl : -1);
	sb_puts(&sb, "},\"bb_header\":{\"valid\":");
	sb_printf(&sb, "%d", info->bb_header.valid ? 1 : 0);
	sb_puts(&sb, ",\"stream_input\":");
	json_opt_name(&sb, info->bb_header.valid ?
		      dvbt2_stream_name(info->bb_header.stream_input) : NULL);
	sb_puts(&sb, ",\"single_input_stream\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.is_single_input_stream : -1);
	sb_puts(&sb, ",\"constant_coding_modulation\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.is_constant_coding_modulation : -1);
	sb_puts(&sb, ",\"issy_indicator\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.issy_indicator : -1);
	sb_puts(&sb, ",\"null_packet_deletion\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.null_packet_deletion : -1);
	sb_puts(&sb, ",\"ext\":");
	json_opt_int(&sb, info->bb_header.valid ? info->bb_header.ext : -1);
	sb_puts(&sb, ",\"isi\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.input_stream_identifier : -1);
	sb_puts(&sb, ",\"user_packet_length\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.user_packet_length : -1);
	sb_puts(&sb, ",\"data_field_length\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.data_field_length : -1);
	sb_puts(&sb, ",\"sync_byte\":");
	json_opt_int(&sb, info->bb_header.valid ?
		     info->bb_header.sync_byte : -1);
	sb_puts(&sb, ",\"issy\":");
	json_opt_u32(&sb, info->bb_header.issy, info->bb_header.valid);
	sb_puts(&sb, ",\"plp_mode\":");
	json_opt_name(&sb, info->bb_header.valid ?
		      dvbt2_plp_mode_name(info->bb_header.plp_mode) : NULL);
	sb_puts(&sb, "}}\n");
	return sb_result(&sb);
}

int cxd2880_dvbt2_info_format_table(const struct cxd2880_dvbt2_info *info,
				    char *buf, size_t len)
{
	struct sbuf sb;
	char tmp[64];

	if (!info || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	table_int(&sb, "Cell ID", info->cell_id);
	table_int(&sb, "Network ID", info->network_id);
	table_name(&sb, "Profile", dvbt2_profile_name(info->profile));
	table_name(&sb, "Version", dvbt2_version_name(info->version));
	table_name(&sb, "Mode", dvbt2_mode_name(info->mode));
	table_name(&sb, "Guard", dvbt2_guard_name(info->guard));
	table_int(&sb, "Data PLPs", info->num_data_plps);
	table_int(&sb, "Active PLP", info->active_plp_id);
	table_name(&sb, "QAM", dvbt2_qam_name(info->qam));
	table_name(&sb, "Code rate", dvbt2_coderate_name(info->code_rate));
	if (info->inband_ts_rate_valid) {
		snprintf(tmp, sizeof(tmp), "%lu bps",
			 (unsigned long)info->inband_ts_rate_bps);
		table_line(&sb, "In-band TS rate", tmp);
	} else {
		table_line(&sb, "In-band TS rate", "n/a");
	}
	if (info->l1_change >= 0)
		table_line(&sb, "L1 change", info->l1_change ? "yes" : "no");
	else
		table_line(&sb, "L1 change", "n/a");
	if (info->plp_error >= 0)
		table_line(&sb, "PLP error", info->plp_error ? "yes" : "no");
	else
		table_line(&sb, "PLP error", "n/a");
	table_name(&sb, "Spectrum", spectrum_name(info->spectrum_inv));
	if (info->packet_errors_valid) {
		snprintf(tmp, sizeof(tmp), "%lu",
			 (unsigned long)info->packet_errors);
		table_line(&sb, "Packet errors", tmp);
	} else {
		table_line(&sb, "Packet errors", "n/a");
	}
	if (info->snr_mdb >= 0) {
		snprintf(tmp, sizeof(tmp), "%.1f dB", info->snr_mdb / 1000.0);
		table_line(&sb, "SNR", tmp);
	} else {
		table_line(&sb, "SNR", "n/a");
	}
	if (info->sampling_offset_valid) {
		snprintf(tmp, sizeof(tmp), "%d ppm", info->sampling_offset_ppm);
		table_line(&sb, "Sampling offset", tmp);
	} else {
		table_line(&sb, "Sampling offset", "n/a");
	}
	snprintf(tmp, sizeof(tmp), "%d %%", info->signal_pct);
	table_line(&sb, "Signal", tmp);
	if (info->l1_post.valid) {
		sb_printf(&sb, "%-20s %d PLP, %d aux, %d slices\n",
			  "L1 post", info->l1_post.num_plps,
			  info->l1_post.num_aux, info->l1_post.sub_slices);
		if (info->l1_post.freq_valid) {
			snprintf(tmp, sizeof(tmp), "%lu Hz",
				 (unsigned long)info->l1_post.freq_hz);
			table_line(&sb, "L1 post freq", tmp);
		} else {
			table_line(&sb, "L1 post freq", "n/a");
		}
	} else {
		table_line(&sb, "L1 post", "n/a");
		table_line(&sb, "L1 post freq", "n/a");
	}
	if (info->bb_header.valid) {
		table_name(&sb, "BB stream",
			   dvbt2_stream_name(info->bb_header.stream_input));
		table_int(&sb, "BB packet length",
			  info->bb_header.user_packet_length);
		table_int(&sb, "BB data length",
			  info->bb_header.data_field_length);
	} else {
		table_line(&sb, "BB stream", "n/a");
		table_line(&sb, "BB packet length", "n/a");
		table_line(&sb, "BB data length", "n/a");
	}

	return sb_result(&sb);
}

int cxd2880_status_format_json(const struct cxd2880_status *status,
			       char *buf, size_t len)
{
	struct sbuf sb;

	if (!status || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	sb_printf(&sb, "{\"frequency_hz\":%lu,\"bandwidth_hz\":%lu",
		  (unsigned long)status->frequency_hz,
		  (unsigned long)status->bandwidth_hz);
	sb_printf(&sb, ",\"system\":\"%s\"", std_name(status->standard));
	sb_printf(&sb, ",\"sync\":%d,\"ts_lock\":%d", status->sync,
		  status->ts_lock ? 1 : 0);
	sb_printf(&sb, ",\"has_signal\":%d,\"has_carrier\":%d,\"has_lock\":%d",
		  status->has_signal ? 1 : 0, status->has_carrier ? 1 : 0,
		  status->has_lock ? 1 : 0);
	sb_puts(&sb, ",\"snr_mdb\":");
	json_opt_int(&sb, status->snr_mdb);
	sb_puts(&sb, "}\n");
	return sb_result(&sb);
}

int cxd2880_status_format_table(const struct cxd2880_status *status,
				char *buf, size_t len)
{
	struct sbuf sb;
	char tmp[64];

	if (!status || !buf)
		return -EINVAL;

	sb_init(&sb, buf, len);
	snprintf(tmp, sizeof(tmp), "%.3f MHz", status->frequency_hz / 1e6);
	table_line(&sb, "Frequency", tmp);
	snprintf(tmp, sizeof(tmp), "%.3f MHz", status->bandwidth_hz / 1e6);
	table_line(&sb, "Bandwidth", tmp);
	table_line(&sb, "System", std_name(status->standard));
	table_int(&sb, "Sync", status->sync);
	table_line(&sb, "TS lock", status->ts_lock ? "yes" : "no");
	table_line(&sb, "Signal", status->has_signal ? "yes" : "no");
	table_line(&sb, "Carrier", status->has_carrier ? "yes" : "no");
	table_line(&sb, "Lock", status->has_lock ? "yes" : "no");
	if (status->snr_mdb >= 0) {
		snprintf(tmp, sizeof(tmp), "%.1f dB", status->snr_mdb / 1000.0);
		table_line(&sb, "SNR", tmp);
	} else {
		table_line(&sb, "SNR", "n/a");
	}

	return sb_result(&sb);
}

/* ------------------------------------------------------------------ */
/* Snapshot                                                            */
/* ------------------------------------------------------------------ */

#ifndef CXD2880_STATS_FORMAT_ONLY

#define STATS_READ(expr, okvar) do { \
	int _r = (expr); \
	(okvar) = (_r == 0); \
	if (_r != 0 && _r != -EAGAIN && _r != -EINVAL) \
		return _r; \
} while (0)

static void stats_reset(struct cxd2880_stats *s)
{
	memset(s, 0, sizeof(*s));
	s->system = CXD2880_AUTO;
	s->sync = -1;
	s->snr_mdb = -1;
	s->rf_valid = 0;
	s->sampling_offset_valid = 0;
	s->packet_errors_valid = 0;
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
	s->dvbt2_inband_ts_rate_valid = 0;
	s->dvbt2_l1_change = -1;
	s->dvbt2_plp_error = -1;
	s->dvbt2_spectrum_inv = -1;
	s->dvbt2_l1_post_valid = 0;
	s->dvbt2_l1_post_sub_slices = -1;
	s->dvbt2_l1_post_num_plps = -1;
	s->dvbt2_l1_post_num_aux = -1;
	s->dvbt2_l1_post_rf_idx = -1;
	s->dvbt2_l1_post_freq_valid = 0;
	s->dvbt2_l1_post_fef_type = -1;
	s->dvbt2_l1_post_fef_intvl = -1;
	s->dvbt2_bbheader_valid = 0;
	s->dvbt2_bbheader_stream = -1;
	s->dvbt2_bbheader_single = -1;
	s->dvbt2_bbheader_ccm = -1;
	s->dvbt2_bbheader_issy_indicator = -1;
	s->dvbt2_bbheader_null_deletion = -1;
	s->dvbt2_bbheader_ext = -1;
	s->dvbt2_bbheader_isi = -1;
	s->dvbt2_bbheader_packet_length = -1;
	s->dvbt2_bbheader_data_field_length = -1;
	s->dvbt2_bbheader_sync_byte = -1;
	s->dvbt2_bbheader_plp_mode = -1;
}

static void dvbt_info_reset(struct cxd2880_dvbt_info *info)
{
	memset(info, 0, sizeof(*info));
	info->cell_id = -1;
	info->mode = -1;
	info->guard = -1;
	info->constellation = -1;
	info->hierarchy = -1;
	info->code_rate_hp = -1;
	info->code_rate_lp = -1;
	info->tps_length_indicator = -1;
	info->tps_fnum = -1;
	info->spectrum_inv = -1;
	info->packet_errors_valid = 0;
	info->snr_mdb = -1;
	info->sampling_offset_valid = 0;
}

static void dvbt2_info_reset(struct cxd2880_dvbt2_info *info)
{
	memset(info, 0, sizeof(*info));
	info->cell_id = -1;
	info->network_id = -1;
	info->profile = -1;
	info->version = -1;
	info->mode = -1;
	info->guard = -1;
	info->num_data_plps = -1;
	info->active_plp_id = -1;
	info->qam = -1;
	info->code_rate = -1;
	info->inband_ts_rate_valid = 0;
	info->l1_change = -1;
	info->plp_error = -1;
	info->spectrum_inv = -1;
	info->packet_errors_valid = 0;
	info->snr_mdb = -1;
	info->sampling_offset_valid = 0;
	info->l1_post.valid = 0;
	info->l1_post.sub_slices = -1;
	info->l1_post.num_plps = -1;
	info->l1_post.num_aux = -1;
	info->l1_post.rf_idx = -1;
	info->l1_post.freq_valid = 0;
	info->l1_post.fef_type = -1;
	info->l1_post.fef_intvl = -1;
	info->bb_header.valid = 0;
	info->bb_header.stream_input = -1;
	info->bb_header.is_single_input_stream = -1;
	info->bb_header.is_constant_coding_modulation = -1;
	info->bb_header.issy_indicator = -1;
	info->bb_header.null_packet_deletion = -1;
	info->bb_header.ext = -1;
	info->bb_header.input_stream_identifier = -1;
	info->bb_header.user_packet_length = -1;
	info->bb_header.data_field_length = -1;
	info->bb_header.sync_byte = -1;
	info->bb_header.plp_mode = -1;
}

static int stats_read_common(struct cxd2880_dev *dev,
			     struct cxd2880_stats *s)
{
	int signal_pct = 0;
	int rf_level = 0;
	int32_t offset = 0;

	if (cxd2880_read_signal(dev, &signal_pct) == 0)
		s->signal_pct = signal_pct;
	if (cxd2880_read_rf_level(dev, &rf_level) == 0) {
		s->rf_level_mdbm = rf_level;
		s->rf_valid = 1;
	}
	if (cxd2880_read_carrier_offset(dev, &offset) == 0)
		s->carrier_offset_hz = offset;
	return 0;
}

static int info_read_snr(struct cxd2880_dev *dev, int *snr)
{
	int value = 0;
	int ok;
	int ret;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		ret = cxd2880_tnrdmd_dvbt_mon_snr(&dev->tnr, &value);
	} else {
		u8 sync_state = 0, ts_lock = 0, unlock_detected = 0;
		int locked = 0;
		int i;

		/*
		 * The T2 SNR register is only valid once the sync state has
		 * advanced past the first lock. A status snapshot taken the
		 * instant TS lock appears still reads 0 and the core returns
		 * -EAGAIN, so give it up to one second while the mux is locked.
		 */
		if (cxd2880_tnrdmd_dvbt2_mon_sync_stat(&dev->tnr,
						       &sync_state, &ts_lock,
						       &unlock_detected) == 0)
			locked = ts_lock;
		ret = cxd2880_tnrdmd_dvbt2_mon_snr(&dev->tnr, &value);
		for (i = 0; locked && ret == -EAGAIN && i < 20; i++) {
			msleep(50);
			ret = cxd2880_tnrdmd_dvbt2_mon_snr(&dev->tnr,
							   &value);
		}
	}
	STATS_READ(ret, ok);
	if (ok)
		*snr = value;
	return 0;
}

static int info_read_sampling(struct cxd2880_dev *dev, int *ppm, int *valid)
{
	int value = 0;
	int ok;
	int ret;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_sampling_offset(&dev->tnr, &value);
	else
		ret = cxd2880_tnrdmd_dvbt2_mon_sampling_offset(&dev->tnr, &value);
	STATS_READ(ret, ok);
	if (ok) {
		*ppm = value;
		*valid = 1;
	}
	return 0;
}

static int info_read_packet_errors(struct cxd2880_dev *dev, u32 *errors,
				   int *valid)
{
	u32 value = 0;
	int ok;
	int ret;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_packet_error_number(&dev->tnr,
								  &value);
	else
		ret = cxd2880_tnrdmd_dvbt2_mon_packet_error_number(&dev->tnr,
								   &value);
	STATS_READ(ret, ok);
	if (ok) {
		*errors = value;
		*valid = 1;
	}
	return 0;
}

static int info_read_spectrum(struct cxd2880_dev *dev, int *inverted)
{
	enum cxd2880_tnrdmd_spectrum_sense sense = 0;
	int ok;
	int ret;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT)
		ret = cxd2880_tnrdmd_dvbt_mon_spectrum_sense(&dev->tnr, &sense);
	else
		ret = cxd2880_tnrdmd_dvbt2_mon_spectrum_sense(&dev->tnr, &sense);
	STATS_READ(ret, ok);
	if (ok)
		*inverted = sense == CXD2880_TNRDMD_SPECTRUM_INV ? 1 : 0;
	return 0;
}

/* errors / total as parts per billion, rounded. */
static uint32_t stats_ratio_ppb(uint32_t errors, uint32_t total)
{
	return (uint32_t)(((uint64_t)errors * 1000000000ULL + total / 2) /
			  total);
}

/*
 * One measurement period of error counters. A counter that is not ready
 * leaves its fields invalid instead of failing the snapshot.
 */
static void stats_read_error_counters(struct cxd2880_dev *dev,
				      struct cxd2880_stats *s)
{
	struct cxd2880_err_counters c;

	if (cxd2880_err_read(dev, &c))
		return;

	if (c.pre_bit_valid) {
		s->pre_bit_errors = c.pre_bit_errors;
		s->pre_bit_total = c.pre_bit_total;
		s->pre_bit_valid = 1;
		if (c.pre_bit_total) {
			s->pre_ber_ppb = stats_ratio_ppb(c.pre_bit_errors,
							 c.pre_bit_total);
			s->pre_ber_valid = 1;
		}
	}
	if (c.post_bit_valid) {
		s->post_bit_errors = c.post_bit_errors;
		s->post_bit_total = c.post_bit_total;
		s->post_bit_valid = 1;
		if (c.post_bit_total) {
			s->post_ber_ppb = stats_ratio_ppb(c.post_bit_errors,
							  c.post_bit_total);
			s->post_ber_valid = 1;
		}
	}
	if (c.block_valid) {
		s->block_errors = c.block_errors;
		s->block_total = c.block_total;
		s->block_valid = 1;
		if (c.block_total) {
			s->per_ppb = stats_ratio_ppb(c.block_errors,
						     c.block_total);
			s->per_valid = 1;
		}
	}
}

int cxd2880_get_dvbt_info(struct cxd2880_dev *dev,
			  struct cxd2880_dvbt_info *info)
{
	struct cxd2880_dvbt_tpsinfo tps;
	enum cxd2880_dvbt_mode mode;
	enum cxd2880_dvbt_guard guard;
	int signal_pct = 0;
	int ok;
	int ret;

	if (!dev || !info)
		return -EINVAL;

	dvbt_info_reset(info);
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;
	if (dev->tnr.sys != CXD2880_DTV_SYS_DVBT)
		return -EINVAL;

	ret = cxd2880_tnrdmd_dvbt_mon_mode_guard(&dev->tnr, &mode, &guard);
	STATS_READ(ret, ok);
	if (ok) {
		info->mode = (int)mode;
		info->guard = (int)guard;
	}

	ret = cxd2880_tnrdmd_dvbt_mon_tps_info(&dev->tnr, &tps);
	STATS_READ(ret, ok);
	if (ok) {
		info->constellation = (int)tps.constellation;
		info->hierarchy = (int)tps.hierarchy;
		info->code_rate_hp = (int)tps.rate_hp;
		info->code_rate_lp = (int)tps.rate_lp;
		info->tps_length_indicator = tps.length_indicator;
		info->tps_fnum = tps.fnum;
		if (tps.cell_id_ok)
			info->cell_id = tps.cell_id;
	}

	ret = info_read_spectrum(dev, &info->spectrum_inv);
	if (ret)
		return ret;
	ret = info_read_snr(dev, &info->snr_mdb);
	if (ret)
		return ret;
	ret = info_read_sampling(dev, &info->sampling_offset_ppm,
				 &info->sampling_offset_valid);
	if (ret)
		return ret;
	ret = info_read_packet_errors(dev, &info->packet_errors,
				      &info->packet_errors_valid);
	if (ret)
		return ret;
	if (cxd2880_read_signal(dev, &signal_pct) == 0)
		info->signal_pct = signal_pct;
	return 0;
}

int cxd2880_get_dvbt2_info(struct cxd2880_dev *dev,
			   struct cxd2880_dvbt2_info *info)
{
	struct cxd2880_dvbt2_l1pre l1;
	struct cxd2880_dvbt2_ofdm ofdm;
	struct cxd2880_dvbt2_plp plp;
	struct cxd2880_dvbt2_l1post l1post;
	struct cxd2880_dvbt2_bbheader bb;
	enum cxd2880_dvbt2_profile profile;
	enum cxd2880_dvbt2_version version;
	enum cxd2880_dvbt2_plp_constell qam;
	enum cxd2880_dvbt2_plp_code_rate code_rate;
	u8 plp_ids[256];
	u8 num_plps = 0;
	u8 l1_change = 0;
	u8 plp_error = 0;
	u32 ts_rate = 0;
	int signal_pct = 0;
	int ok;
	int ret;

	if (!dev || !info)
		return -EINVAL;

	dvbt2_info_reset(info);
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;
	if (dev->tnr.sys != CXD2880_DTV_SYS_DVBT2)
		return -EINVAL;

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_pre(&dev->tnr, &l1);
	STATS_READ(ret, ok);
	if (ok) {
		if (l1.cell_id != 0xffff)
			info->cell_id = l1.cell_id;
		if (l1.network_id != 0xffff)
			info->network_id = l1.network_id;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_profile(&dev->tnr, &profile);
	STATS_READ(ret, ok);
	if (ok)
		info->profile = (int)profile;

	ret = cxd2880_tnrdmd_dvbt2_mon_version(&dev->tnr, &version);
	STATS_READ(ret, ok);
	if (ok)
		info->version = (int)version;

	ret = cxd2880_tnrdmd_dvbt2_mon_ofdm(&dev->tnr, &ofdm);
	STATS_READ(ret, ok);
	if (ok) {
		info->mode = (int)ofdm.mode;
		info->guard = (int)ofdm.gi;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_data_plps(&dev->tnr, plp_ids,
						 &num_plps);
	STATS_READ(ret, ok);
	if (ok)
		info->num_data_plps = num_plps;

	ret = cxd2880_tnrdmd_dvbt2_mon_active_plp(&dev->tnr,
						  CXD2880_DVBT2_PLP_DATA,
						  &plp);
	STATS_READ(ret, ok);
	if (ok)
		info->active_plp_id = plp.id;

	ret = cxd2880_tnrdmd_dvbt2_mon_qam(&dev->tnr, CXD2880_DVBT2_PLP_DATA,
					   &qam);
	STATS_READ(ret, ok);
	if (ok)
		info->qam = (int)qam;

	ret = cxd2880_tnrdmd_dvbt2_mon_code_rate(&dev->tnr,
						 CXD2880_DVBT2_PLP_DATA,
						 &code_rate);
	STATS_READ(ret, ok);
	if (ok)
		info->code_rate = (int)code_rate;

	ret = cxd2880_tnrdmd_dvbt2_mon_in_bandb_ts_rate(&dev->tnr,
							CXD2880_DVBT2_PLP_DATA,
							&ts_rate);
	STATS_READ(ret, ok);
	if (ok) {
		info->inband_ts_rate_bps = ts_rate;
		info->inband_ts_rate_valid = 1;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_change(&dev->tnr, &l1_change);
	STATS_READ(ret, ok);
	if (ok)
		info->l1_change = l1_change ? 1 : 0;

	ret = cxd2880_tnrdmd_dvbt2_mon_data_plp_error(&dev->tnr, &plp_error);
	STATS_READ(ret, ok);
	if (ok)
		info->plp_error = plp_error ? 1 : 0;

	ret = cxd2880_tnrdmd_dvbt2_mon_l1_post(&dev->tnr, &l1post);
	STATS_READ(ret, ok);
	if (ok) {
		info->l1_post.valid = 1;
		info->l1_post.sub_slices = l1post.sub_slices_per_frame;
		info->l1_post.num_plps = l1post.num_plps;
		info->l1_post.num_aux = l1post.num_aux;
		info->l1_post.rf_idx = l1post.rf_idx;
		info->l1_post.freq_hz = l1post.freq;
		info->l1_post.freq_valid = 1;
		info->l1_post.fef_type = l1post.fef_type;
		info->l1_post.fef_length = l1post.fef_length;
		info->l1_post.fef_intvl = l1post.fef_intvl;
	}

	ret = cxd2880_tnrdmd_dvbt2_mon_bbheader(&dev->tnr,
						CXD2880_DVBT2_PLP_DATA, &bb);
	STATS_READ(ret, ok);
	if (ok) {
		info->bb_header.valid = 1;
		info->bb_header.stream_input = (int)bb.stream_input;
		info->bb_header.is_single_input_stream =
			bb.is_single_input_stream;
		info->bb_header.is_constant_coding_modulation =
			bb.is_constant_coding_modulation;
		info->bb_header.issy_indicator = bb.issy_indicator;
		info->bb_header.null_packet_deletion =
			bb.null_packet_deletion;
		info->bb_header.ext = bb.ext;
		info->bb_header.input_stream_identifier =
			bb.input_stream_identifier;
		info->bb_header.user_packet_length = bb.user_packet_length;
		info->bb_header.data_field_length = bb.data_field_length;
		info->bb_header.sync_byte = bb.sync_byte;
		info->bb_header.issy = bb.issy;
		info->bb_header.plp_mode = (int)bb.plp_mode;
	}

	ret = info_read_spectrum(dev, &info->spectrum_inv);
	if (ret)
		return ret;
	ret = info_read_snr(dev, &info->snr_mdb);
	if (ret)
		return ret;
	ret = info_read_sampling(dev, &info->sampling_offset_ppm,
				 &info->sampling_offset_valid);
	if (ret)
		return ret;
	ret = info_read_packet_errors(dev, &info->packet_errors,
				      &info->packet_errors_valid);
	if (ret)
		return ret;
	if (cxd2880_read_signal(dev, &signal_pct) == 0)
		info->signal_pct = signal_pct;
	return 0;
}

static void stats_copy_dvbt(struct cxd2880_stats *s,
			    const struct cxd2880_dvbt_info *info)
{
	s->dvbt_cell_id = info->cell_id;
	s->dvbt_mode = info->mode;
	s->dvbt_guard = info->guard;
	s->dvbt_constellation = info->constellation;
	s->dvbt_hierarchy = info->hierarchy;
	s->dvbt_code_rate_hp = info->code_rate_hp;
	s->dvbt_code_rate_lp = info->code_rate_lp;
	s->dvbt_tps_length_indicator = info->tps_length_indicator;
	s->dvbt_tps_fnum = info->tps_fnum;
	s->dvbt_spectrum_inv = info->spectrum_inv;
	s->packet_errors = info->packet_errors;
	s->packet_errors_valid = info->packet_errors_valid;
	s->snr_mdb = info->snr_mdb;
	s->sampling_offset_ppm = info->sampling_offset_ppm;
	s->sampling_offset_valid = info->sampling_offset_valid;
	s->signal_pct = info->signal_pct;
}

static void stats_copy_dvbt2(struct cxd2880_stats *s,
			     const struct cxd2880_dvbt2_info *info)
{
	s->dvbt2_cell_id = info->cell_id;
	s->dvbt2_network_id = info->network_id;
	s->dvbt2_profile = info->profile;
	s->dvbt2_version = info->version;
	s->dvbt2_mode = info->mode;
	s->dvbt2_guard = info->guard;
	s->dvbt2_num_data_plps = info->num_data_plps;
	s->dvbt2_active_plp_id = info->active_plp_id;
	s->dvbt2_qam = info->qam;
	s->dvbt2_code_rate = info->code_rate;
	s->dvbt2_inband_ts_rate_bps = info->inband_ts_rate_bps;
	s->dvbt2_inband_ts_rate_valid = info->inband_ts_rate_valid;
	s->dvbt2_l1_change = info->l1_change;
	s->dvbt2_plp_error = info->plp_error;
	s->dvbt2_spectrum_inv = info->spectrum_inv;
	s->dvbt2_l1_post_valid = info->l1_post.valid;
	s->dvbt2_l1_post_sub_slices = info->l1_post.sub_slices;
	s->dvbt2_l1_post_num_plps = info->l1_post.num_plps;
	s->dvbt2_l1_post_num_aux = info->l1_post.num_aux;
	s->dvbt2_l1_post_rf_idx = info->l1_post.rf_idx;
	s->dvbt2_l1_post_freq_hz = info->l1_post.freq_hz;
	s->dvbt2_l1_post_freq_valid = info->l1_post.freq_valid;
	s->dvbt2_l1_post_fef_type = info->l1_post.fef_type;
	s->dvbt2_l1_post_fef_length = info->l1_post.fef_length;
	s->dvbt2_l1_post_fef_intvl = info->l1_post.fef_intvl;
	s->dvbt2_bbheader_valid = info->bb_header.valid;
	s->dvbt2_bbheader_stream = info->bb_header.stream_input;
	s->dvbt2_bbheader_single = info->bb_header.is_single_input_stream;
	s->dvbt2_bbheader_ccm =
		info->bb_header.is_constant_coding_modulation;
	s->dvbt2_bbheader_issy_indicator = info->bb_header.issy_indicator;
	s->dvbt2_bbheader_null_deletion = info->bb_header.null_packet_deletion;
	s->dvbt2_bbheader_ext = info->bb_header.ext;
	s->dvbt2_bbheader_isi = info->bb_header.input_stream_identifier;
	s->dvbt2_bbheader_packet_length = info->bb_header.user_packet_length;
	s->dvbt2_bbheader_data_field_length = info->bb_header.data_field_length;
	s->dvbt2_bbheader_sync_byte = info->bb_header.sync_byte;
	s->dvbt2_bbheader_issy = info->bb_header.issy;
	s->dvbt2_bbheader_plp_mode = info->bb_header.plp_mode;
	s->packet_errors = info->packet_errors;
	s->packet_errors_valid = info->packet_errors_valid;
	s->snr_mdb = info->snr_mdb;
	s->sampling_offset_ppm = info->sampling_offset_ppm;
	s->sampling_offset_valid = info->sampling_offset_valid;
	s->signal_pct = info->signal_pct;
}

int cxd2880_get_stats(struct cxd2880_dev *dev, struct cxd2880_stats *stats)
{
	struct cxd2880_status st;
	int ret;

	if (!dev || !stats)
		return -EINVAL;

	stats_reset(stats);

	ret = cxd2880_read_status(dev, &st);
	if (ret)
		return ret;
	stats->system = st.standard;
	stats->sync = st.sync;
	stats->ts_lock = st.ts_lock ? 1 : 0;
	stats->snr_mdb = st.snr_mdb;

	ret = stats_read_common(dev, stats);
	if (ret)
		return ret;

	/* The system monitors only answer while the demodulator is active. */
	if (dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE)
		return 0;

	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT) {
		struct cxd2880_dvbt_info info;

		ret = cxd2880_get_dvbt_info(dev, &info);
		if (ret)
			return ret;
		stats_copy_dvbt(stats, &info);
		stats_read_error_counters(dev, stats);
		return 0;
	}
	if (dev->tnr.sys == CXD2880_DTV_SYS_DVBT2) {
		struct cxd2880_dvbt2_info info;

		ret = cxd2880_get_dvbt2_info(dev, &info);
		if (ret)
			return ret;
		stats_copy_dvbt2(stats, &info);
		stats_read_error_counters(dev, stats);
		return 0;
	}
	return 0;
}


#endif /* CXD2880_STATS_FORMAT_ONLY */
