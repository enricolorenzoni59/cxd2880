/* SPDX-License-Identifier: GPL-2.0 */
/*
 * libcxd2880 - userspace driver for the Sony CXD2880 DVB-T/T2 tuner.
 *
 * The library talks to the demodulator over a Linux spidev bus. It exposes
 * just enough of a DVB frontend for a recorder: open a bus, tune, read the
 * status and pull MPEG-TS packets from the demodulator's SPI buffer.
 */

#ifndef LIBCXD2880_H
#define LIBCXD2880_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CXD2880_API_VERSION 1

enum cxd2880_std {
	CXD2880_AUTO = 0,
	CXD2880_DVBT = 3,
	CXD2880_DVBT2 = 16,
};

struct cxd2880_status {
	uint32_t frequency_hz;
	uint32_t bandwidth_hz;
	enum cxd2880_std standard;	/* the system actually tuned */
	int sync;			/* raw demodulator sync state, 0..6 */
	int ts_lock;
	int has_signal;
	int has_carrier;
	int has_lock;
	int snr_mdb;			/* signal-to-noise ratio, millidecibel */
	int chip_id;
};

/*
 * cxd2880_probe - read the chip ID of the tuner on a spidev node.
 * @spi_path: /dev/spidevB.C or a NULL/empty string to pick the first node.
 * @chip_id: receives the raw chip ID register (0x62 or 0x6a on a CXD2880).
 *
 * Return: 0 on a supported demodulator, -ENODEV when the bus answers but the
 * ID is not a CXD2880, or another negative errno.
 */
int cxd2880_probe(const char *spi_path, uint8_t *chip_id);

/*
 * cxd2880_discover - probe the /dev/spidev* nodes of a bus.
 * @bus: a bus token ("spi0", "/dev/spidev0.0", ...) or NULL for every node.
 * @paths: receives up to @max paths, caller frees each with free().
 *
 * Return: number of tuners found, or a negative errno.
 */
int cxd2880_discover(const char *bus, char **paths, size_t max);

struct cxd2880_dev;

int cxd2880_open(struct cxd2880_dev **dev, const char *spi_path,
		 uint32_t speed_hz);
void cxd2880_close(struct cxd2880_dev *dev);
int cxd2880_chip_id(struct cxd2880_dev *dev, uint8_t *chip_id);

/*
 * cxd2880_tune - run the two-phase tune and leave the TS flowing.
 * @standard: CXD2880_DVBT2, CXD2880_DVBT or CXD2880_AUTO. AUTO tries
 *            DVB-T2 first and falls back to DVB-T when nothing locks.
 * @plp_id: data PLP for DVB-T2, 0 for DVB-T.
 *
 * The call blocks for about a second while the AGC settles.
 */
int cxd2880_tune(struct cxd2880_dev *dev, uint32_t frequency_hz,
		 uint32_t bandwidth_hz, enum cxd2880_std standard,
		 uint16_t plp_id);

int cxd2880_read_status(struct cxd2880_dev *dev, struct cxd2880_status *status);

/* Signal strength as a percentage, for DVBv5 FE_SCALE_RELATIVE. */
int cxd2880_read_signal(struct cxd2880_dev *dev, int *strength_percent);

/*
 * cxd2880_read_ts - read MPEG-TS packets (188 bytes each) from the chip.
 * @timeout_ms: how long to wait for the first packet, 0 for a single poll.
 *
 * Return: bytes written to @buf, 0 on timeout, or a negative errno.
 */
ssize_t cxd2880_read_ts(struct cxd2880_dev *dev, void *buf, size_t buflen,
			int timeout_ms);

/* Optional: pass through only the listed PIDs, or drop them if @negative. */
int cxd2880_set_pid_filter(struct cxd2880_dev *dev, const uint16_t *pids,
			   size_t count, int negative);
int cxd2880_clear_pid_filter(struct cxd2880_dev *dev);

/* Carrier offset of the current tune, in Hz. */
int cxd2880_read_carrier_offset(struct cxd2880_dev *dev, int32_t *offset_hz);

/* RF level in millidecibel-metres (0.001 dBm); available after tune2. */
int cxd2880_read_rf_level(struct cxd2880_dev *dev, int *rf_level_mdbm);

/* DVB-T2 profile for a tune; ignored for DVB-T. */
enum cxd2880_scan_profile {
	CXD2880_SCAN_PROFILE_ANY = 0,
	CXD2880_SCAN_PROFILE_BASE,
	CXD2880_SCAN_PROFILE_LITE,
};

int cxd2880_tune_profile(struct cxd2880_dev *dev, uint32_t frequency_hz,
			 uint32_t bandwidth_hz, enum cxd2880_std standard,
			 uint16_t plp_id, enum cxd2880_scan_profile profile);

enum cxd2880_scan_plp_mode {
	CXD2880_SCAN_PLP_AUTO = 0,
	CXD2880_SCAN_PLP_ALL,
	CXD2880_SCAN_PLP_LIST,
};

struct cxd2880_scan_params {
	uint32_t start_hz;
	uint32_t end_hz;
	uint32_t step_hz;
	const uint32_t *channels_hz;	/* explicit list, overrides the grid */
	size_t n_channels;
	const uint32_t *skip_hz;	/* candidates already in a checkpoint */
	size_t n_skip_hz;
	const uint32_t *bandwidths_hz;
	size_t n_bandwidths;
	enum cxd2880_std system;
	int t2_first;
	enum cxd2880_scan_profile profile;
	enum cxd2880_scan_plp_mode plp_mode;
	const uint16_t *plps;
	size_t n_plps;
	unsigned int dwell_ms;
	unsigned int retries;
	const int32_t *offsets_hz;
	size_t n_offsets;
	int min_snr_mdb;		/* 0 disables the check */
	int min_signal_pct;		/* 0 disables the check */
	int require_ts_lock;
	int report_rf;			/* report every candidate, not only locks */
	int min_rf_mdbm;		/* skip dwell below this RF level */
	int identify;			/* read PSI after a lock */
	unsigned int identify_ms;
	unsigned int max_seconds;	/* 0 means no limit */
};

struct cxd2880_scan_result {
	uint32_t frequency_hz;
	uint32_t bandwidth_hz;
	enum cxd2880_std system;
	enum cxd2880_scan_profile profile;
	int plp;			/* -1 for DVB-T and auto */
	int sync;
	int ts_lock;
	int snr_mdb;
	int signal_pct;
	int rf_level_mdbm;
	int rf_valid;
	int32_t carrier_offset_hz;
	int cell_id;			/* -1 when not available */
	int onid;			/* -1 when not identified */
	int tsid;			/* -1 when not identified */
	char provider[64];
	char network[64];
};

typedef int (*cxd2880_scan_cb)(void *opaque,
			       const struct cxd2880_scan_result *result);

/*
 * Tune-and-lock sweep. It is not a spectrum analyser: every candidate is
 * tuned and polled for sync/lock. The callback runs on the calling thread
 * and a non-zero return stops the scan. The device is busy for streaming
 * while the scan runs.
 */
int cxd2880_scan(struct cxd2880_dev *dev,
		 const struct cxd2880_scan_params *params,
		 cxd2880_scan_cb cb, void *opaque);

/* Thread-safe: sets the cancel flag checked between candidates. */
void cxd2880_scan_cancel(struct cxd2880_dev *dev);

const char *cxd2880_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif /* LIBCXD2880_H */
