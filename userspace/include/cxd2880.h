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

const char *cxd2880_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif /* LIBCXD2880_H */
