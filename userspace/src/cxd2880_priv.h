/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_priv.h - private device state shared by the library modules.
 *
 * The public header only forward-declares struct cxd2880_dev. The modules
 * that need the tuner handle (the device lifecycle, the stats snapshot and
 * the scan engine) include this header instead.
 */

#ifndef CXD2880_PRIV_H
#define CXD2880_PRIV_H

#include <signal.h>
#include <stdint.h>

#include "cxd2880.h"
#include "cxd2880_io.h"
#include "cxd2880_spidev.h"
#include "cxd2880_tnrdmd.h"
#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_tnrdmd_dvbt2.h"

#define CXD2880_SPI_PATH_MAX 256

int cxd2880_fix_tuner_power(struct cxd2880_dev *dev);

/*
 * PSI identification for one locked transport. Non-static so the host test
 * can drive it over a fake transport; it is not part of the public API.
 */
void cxd2880_scan_identify(struct cxd2880_dev *dev,
			   struct cxd2880_scan_result *r,
			   unsigned int identify_ms);

struct cxd2880_dev {
	struct cxd2880_spidev sp;
	/* The bus this handle was opened on, so recovery can reopen it. */
	char spi_path[CXD2880_SPI_PATH_MAX];
	uint32_t speed_hz;
	/* Negative errno from the last removal/transport fault, 0 when clean. */
	int bus_error;
	/*
	 * Test seam for the recovery test: when set it opens the transport and
	 * installs the io callbacks instead of cxd2880_spidev_open(). A real
	 * handle leaves it NULL.
	 */
	int (*bus_reopen)(struct cxd2880_dev *dev);
	struct cxd2880_io io;
	struct cxd2880_tnrdmd tnr;
	struct cxd2880_dvbt_tune_param dvbt;
	struct cxd2880_dvbt2_tune_param dvbt2;
	uint32_t freq_hz;
	uint32_t bw_hz;
	enum cxd2880_std std;
	int ts_started;
	uint64_t ts_packets;
	uint64_t ts_bytes;
	uint32_t ts_starts;
	uint32_t ts_info_errors;
	uint32_t ts_read_errors;
	uint32_t ts_overflow;
	uint32_t ts_overflow_events;
	int ts_overflow_on;
	uint32_t ts_underflow;
	uint32_t ts_max_backlog;
	/* Effective PID filter and its accounting. */
	int pid_filter_active;
	int pid_filter_negative;
	int pid_filter_software;
	size_t pid_filter_count;
	uint16_t pid_filter_pids[CXD2880_TS_SW_PIDS_MAX];
	struct cxd2880_pid_stats pid_stats;
	/* General tune/read/scan cancellation flag. */
	volatile int cancel;
	/* Runs the tune settle waits; see cxd2880_set_wait_hook(). */
	void (*wait_hook)(void *arg, unsigned int ms);
	void *wait_hook_arg;
	/* Set during the AGC wait: the calls on the handle skip the bus. */
	int settling;
	volatile sig_atomic_t iqcap_cancel;
	/* LNA threshold override, re-bound after every tuner create. */
	struct cxd2880_tnrdmd_lna_thrs_tbl_air lna_air;
	int lna_override;
	/* Services from the most recent scan identification. */
	size_t scan_service_count;
	struct cxd2880_scan_service scan_services[CXD2880_SCAN_MAX_SERVICES];
};

#endif /* CXD2880_PRIV_H */
