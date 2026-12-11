/* SPDX-License-Identifier: GPL-2.0 */
/*
 * libcxd2880 - userspace driver for the Sony CXD2880 DVB-T/T2 tuner.
 *
 * The library uses Linux spidev or a CH347 USB–SPI bridge. It exposes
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
#define CXD2880_VERSION_STRING "1"

/* Version of the library, matching the pkg-config version. */
const char *cxd2880_version(void);

/*
 * Library diagnostics.
 *
 * The level controls messages the library writes to stderr; it has no effect
 * on the kernel driver or on debugfs. The default is CXD2880_LOG_ERROR, so a
 * normal run stays quiet. The setting is process wide.
 */
enum cxd2880_log_level {
	CXD2880_LOG_NONE = 0,
	CXD2880_LOG_ERROR = 1,
	CXD2880_LOG_WARN = 2,
	CXD2880_LOG_INFO = 3,
	CXD2880_LOG_DEBUG = 4,
};

void cxd2880_set_log_level(enum cxd2880_log_level level);
enum cxd2880_log_level cxd2880_get_log_level(void);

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
 * struct cxd2880_stats - one kernel-parity monitor snapshot.
 *
 * A snapshot describes the system that is currently tuned. Integer fields
 * use -1 (or a *_valid flag) when the demodulator did not have the value,
 * for example before the mux is locked. Units are noted per field.
 *
 * The DVB-T and DVB-T2 blocks are both present in the struct; only the block
 * matching the tuned system is filled. The other block keeps its -1/zero
 * defaults.
 */
struct cxd2880_stats {
	enum cxd2880_std system;	/* system the snapshot describes */

	/* Common frontend measurements. */
	int sync;			/* raw sync state 0..6, 7 while unlocked */
	int ts_lock;			/* 0 or 1 */
	int snr_mdb;			/* SNR in millidecibel, -1 unavailable */
	int signal_pct;			/* signal strength 0..100 */
	int rf_level_mdbm;		/* RF level in 0.001 dBm */
	int rf_valid;			/* rf_level_mdbm is valid */
	int32_t carrier_offset_hz;	/* carrier offset in Hz */
	int sampling_offset_ppm;	/* sampling offset in ppm */
	int sampling_offset_valid;	/* sampling_offset_ppm is valid */
	uint32_t packet_errors;		/* raw TS packet error counter */
	int packet_errors_valid;	/* packet_errors is valid */

	/*
	 * Bit and block error counters, for the measurement period that just
	 * elapsed. Unlike the kernel frontend cache these are not accumulated
	 * across snapshots: a snapshot reports what the demodulator latched
	 * for the last period. Counters are zero and *_valid is 0 when the
	 * period was not ready. BER and PER are integer parts per billion
	 * (errors * 1e9 / total), rounded, so 1e-6 is 1000.
	 */
	uint32_t pre_bit_errors;
	uint32_t pre_bit_total;
	int pre_bit_valid;		/* both pre_bit_* are valid */
	uint32_t post_bit_errors;
	uint32_t post_bit_total;
	int post_bit_valid;		/* both post_bit_* are valid */
	uint32_t block_errors;
	uint32_t block_total;
	int block_valid;		/* both block_* are valid */
	uint32_t pre_ber_ppb;		/* pre-Viterbi BER, parts per billion */
	int pre_ber_valid;		/* pre_ber_ppb is valid */
	uint32_t post_ber_ppb;		/* post-Viterbi BER, parts per billion */
	int post_ber_valid;		/* post_ber_ppb is valid */
	uint32_t per_ppb;		/* block error rate, parts per billion */
	int per_valid;			/* per_ppb is valid */

	/* DVB-T physical layer, -1 when unavailable. */
	int dvbt_cell_id;
	int dvbt_mode;			/* enum cxd2880_dvbt_mode */
	int dvbt_guard;			/* enum cxd2880_dvbt_guard */
	int dvbt_constellation;		/* enum cxd2880_dvbt_constellation */
	int dvbt_hierarchy;		/* enum cxd2880_dvbt_hierarchy */
	int dvbt_code_rate_hp;		/* enum cxd2880_dvbt_coderate */
	int dvbt_code_rate_lp;		/* enum cxd2880_dvbt_coderate */
	int dvbt_tps_length_indicator;
	int dvbt_tps_fnum;
	int dvbt_spectrum_inv;		/* 0 normal, 1 inverted, -1 unknown */

	/* DVB-T2 physical layer, -1/0 when unavailable. */
	int dvbt2_cell_id;
	int dvbt2_network_id;
	int dvbt2_profile;		/* enum cxd2880_dvbt2_profile */
	int dvbt2_version;		/* enum cxd2880_dvbt2_version */
	int dvbt2_mode;			/* enum cxd2880_dvbt2_mode */
	int dvbt2_guard;		/* enum cxd2880_dvbt2_guard */
	int dvbt2_num_data_plps;
	int dvbt2_active_plp_id;
	int dvbt2_qam;			/* enum cxd2880_dvbt2_plp_constell */
	int dvbt2_code_rate;		/* enum cxd2880_dvbt2_plp_code_rate */
	uint32_t dvbt2_inband_ts_rate_bps;
	int dvbt2_inband_ts_rate_valid;
	int dvbt2_l1_change;		/* 0 or 1, -1 unavailable */
	int dvbt2_plp_error;		/* 0 or 1, -1 unavailable */
	int dvbt2_spectrum_inv;		/* 0 normal, 1 inverted, -1 unknown */

	/* DVB-T2 L1 post signalling, valid when the *_valid flag is set. */
	int dvbt2_l1_post_valid;
	int dvbt2_l1_post_sub_slices;
	int dvbt2_l1_post_num_plps;
	int dvbt2_l1_post_num_aux;
	int dvbt2_l1_post_rf_idx;
	uint32_t dvbt2_l1_post_freq_hz;
	int dvbt2_l1_post_freq_valid;
	int dvbt2_l1_post_fef_type;
	uint32_t dvbt2_l1_post_fef_length;
	int dvbt2_l1_post_fef_intvl;

	/* DVB-T2 base-band header, valid when dvbt2_bbheader_valid is set. */
	int dvbt2_bbheader_valid;
	int dvbt2_bbheader_stream;
	int dvbt2_bbheader_single;
	int dvbt2_bbheader_ccm;
	int dvbt2_bbheader_issy_indicator;
	int dvbt2_bbheader_null_deletion;
	int dvbt2_bbheader_ext;
	int dvbt2_bbheader_isi;
	int dvbt2_bbheader_packet_length;
	int dvbt2_bbheader_data_field_length;
	int dvbt2_bbheader_sync_byte;
	uint32_t dvbt2_bbheader_issy;
	int dvbt2_bbheader_plp_mode;
};

/*
 * struct cxd2880_dvbt_info - DVB-T physical layer snapshot.
 *
 * This is the payload of cxd2880_get_dvbt_info(). Integer fields use -1 when
 * the monitor could not answer, for example before the mux is locked. Units
 * match struct cxd2880_stats.
 */
struct cxd2880_dvbt_info {
	int cell_id;			/* -1 when the TPS cell id is not ready */
	int mode;			/* enum cxd2880_dvbt_mode */
	int guard;			/* enum cxd2880_dvbt_guard */
	int constellation;		/* enum cxd2880_dvbt_constellation */
	int hierarchy;			/* enum cxd2880_dvbt_hierarchy */
	int code_rate_hp;		/* enum cxd2880_dvbt_coderate */
	int code_rate_lp;		/* enum cxd2880_dvbt_coderate */
	int tps_length_indicator;
	int tps_fnum;
	int spectrum_inv;		/* 0 normal, 1 inverted, -1 unknown */
	uint32_t packet_errors;
	int packet_errors_valid;
	int snr_mdb;			/* millidecibel, -1 unavailable */
	int sampling_offset_ppm;
	int sampling_offset_valid;
	int signal_pct;			/* SSI 0..100 */
};

/* DVB-T2 L1 post signalling, see struct cxd2880_dvbt2_info. */
struct cxd2880_dvbt2_l1_post_info {
	int valid;
	int sub_slices;
	int num_plps;
	int num_aux;
	int rf_idx;
	uint32_t freq_hz;
	int freq_valid;
	int fef_type;
	uint32_t fef_length;
	int fef_intvl;
};

/* DVB-T2 base-band header, see struct cxd2880_dvbt2_info. */
struct cxd2880_dvbt2_bb_header_info {
	int valid;
	int stream_input;		/* enum cxd2880_dvbt2_stream */
	int is_single_input_stream;
	int is_constant_coding_modulation;
	int issy_indicator;
	int null_packet_deletion;
	int ext;
	int input_stream_identifier;
	int user_packet_length;
	int data_field_length;
	int sync_byte;
	uint32_t issy;
	int plp_mode;			/* enum cxd2880_dvbt2_plp_mode */
};

/*
 * struct cxd2880_dvbt2_info - DVB-T2 physical layer snapshot.
 *
 * This is the payload of cxd2880_get_dvbt2_info(). Integer fields use -1 when
 * the monitor could not answer. The nested L1 post and base-band header blocks
 * carry their own valid flag.
 */
struct cxd2880_dvbt2_info {
	int cell_id;
	int network_id;
	int profile;			/* enum cxd2880_dvbt2_profile */
	int version;			/* enum cxd2880_dvbt2_version */
	int mode;			/* enum cxd2880_dvbt2_mode */
	int guard;			/* enum cxd2880_dvbt2_guard */
	int num_data_plps;
	int active_plp_id;
	int qam;			/* enum cxd2880_dvbt2_plp_constell */
	int code_rate;			/* enum cxd2880_dvbt2_plp_code_rate */
	uint32_t inband_ts_rate_bps;
	int inband_ts_rate_valid;
	int l1_change;			/* 0 or 1, -1 unavailable */
	int plp_error;			/* 0 or 1, -1 unavailable */
	int spectrum_inv;		/* 0 normal, 1 inverted, -1 unknown */
	uint32_t packet_errors;
	int packet_errors_valid;
	int snr_mdb;			/* millidecibel, -1 unavailable */
	int sampling_offset_ppm;
	int sampling_offset_valid;
	int signal_pct;			/* SSI 0..100 */
	struct cxd2880_dvbt2_l1_post_info l1_post;
	struct cxd2880_dvbt2_bb_header_info bb_header;
};

/*
 * cxd2880_probe - read the chip ID of the tuner.
 * @spi_path: /dev/spidevB.C or "ch347".
 * @chip_id: receives the raw chip ID register (0x62 or 0x6a on a CXD2880).
 *
 * Return: 0 on a supported demodulator, -ENODEV when the bus answers but the
 * ID is not a CXD2880, or another negative errno.
 */
int cxd2880_probe(const char *spi_path, uint8_t *chip_id);

enum cxd2880_recover_variant {
	CXD2880_RECOVER_AUTO = 0,
	CXD2880_RECOVER_ES1_0X,
	CXD2880_RECOVER_ES1_11,
};

/*
 * cxd2880_recover - re-run the chip init sequence without trusting the chip ID.
 *
 * For a tuner left in an unknown state (for example after a killed stream),
 * this opens the spidev node directly and replays the SYS init sequence for
 * the requested variant, trying again a few times. It does not need the
 * kernel driver and must be run while the SPI device is bound to spidev.
 */
int cxd2880_recover(const char *spi_path, uint32_t speed_hz,
		    enum cxd2880_recover_variant variant, unsigned int attempts,
		    uint8_t *chip_id);

/*
 * cxd2880_discover - probe available SPI transports.
 * @bus: a bus token ("spi0", "/dev/spidev0.0", "ch347") or NULL for all.
 * @paths: receives up to @max paths, caller frees each with free().
 *
 * Return: number of tuners found, or a negative errno.
 */
int cxd2880_discover(const char *bus, char **paths, size_t max);

struct cxd2880_dev;

int cxd2880_open(struct cxd2880_dev **dev, const char *spi_path,
		 uint32_t speed_hz);

/*
 * cxd2880_close - release the handle.
 *
 * If the tuner is still active it is put to sleep first. A failed sleep does
 * not stop the handle from being released: the SPI descriptor is closed and
 * the device is freed either way.
 */
void cxd2880_close(struct cxd2880_dev *dev);

/*
 * cxd2880_sleep - power the demodulator down.
 *
 * Stops TS output and runs the core sleep sequence. After a successful call
 * the device is inactive: status and stats report no tuned system and a
 * later cxd2880_tune() re-initialises the chip. Sleeping an already sleeping
 * device is a no-op. A device that has only been opened is sleeping already.
 *
 * Return: 0 on success, or a negative errno. On failure the device state is
 * whatever the core sequence left behind.
 */
int cxd2880_sleep(struct cxd2880_dev *dev);

/*
 * cxd2880_wake - re-initialise a sleeping demodulator.
 *
 * Runs the same chip reset and init sequence as cxd2880_open(), so any
 * previous tune and its counters are discarded. The device is ready for a
 * new cxd2880_tune() when the call returns. Waking an active device is safe
 * and reinitialises it too.
 *
 * Return: 0 on success, or a negative errno.
 */
int cxd2880_wake(struct cxd2880_dev *dev);

/*
 * cxd2880_recover_bus - reopen the SPI transport after a removal or bus fault.
 *
 * Closes the current descriptor, reopens the same node at the same speed and
 * replays the tuner init sequence. On success cancellation is cleared, the
 * LNA threshold override survives, and the handle is initialised but not
 * tuned: call cxd2880_tune() again before reading TS.
 *
 * cxd2880_read_ts() returns -ENODEV, -EPIPE or -EIO (EIO only after its
 * transfer retries) when the transport has failed. The handle is then left
 * closed for streaming and later reads return the same errno without touching
 * the bus; wait for the device to come back, then call this function and
 * resume the tune/read loop. The hot TS path never reopens the bus on its
 * own. A transient -ETIMEDOUT or a bad-request errno does not invalidate the
 * handle.
 *
 * Return: 0 on success, -EINVAL when @dev has no remembered bus, or the
 * negative errno from reopening or reinitialising it. After a failure the
 * handle stays closed and another recovery attempt is allowed; it remains
 * safe to pass to cxd2880_close().
 */
int cxd2880_recover_bus(struct cxd2880_dev *dev);

int cxd2880_chip_id(struct cxd2880_dev *dev, uint8_t *chip_id);

/*
 * Register-level diagnostics.
 *
 * These calls access one register bank through the same SPI transport as the
 * tuner. The device must be open but need not be tuned. A bank holds 256
 * bytes, an access must stay inside the bank, and a write is limited to 16
 * bytes, matching the kernel debugfs interface. Diagnostics are not
 * serialised against a tune or a running stream.
 */
enum cxd2880_reg_target {
	CXD2880_REG_SYS = 0,
	CXD2880_REG_DMD = 1,
};

int cxd2880_reg_read(struct cxd2880_dev *dev, enum cxd2880_reg_target target,
		     uint8_t bank, uint8_t address, uint8_t *buf, size_t len);
int cxd2880_reg_write(struct cxd2880_dev *dev, enum cxd2880_reg_target target,
		      uint8_t bank, uint8_t address, const uint8_t *buf,
		      size_t len);

/* Bytes returned by the internal-CPU mailbox after a command. */
#define CXD2880_CPU_RESULT_SIZE 32

/*
 * cxd2880_cpu_command - run one internal-CPU mailbox command.
 * @command: the two command bytes, high byte first (b5b, then b5c).
 * @result: receives CXD2880_CPU_RESULT_SIZE bytes.
 * @result_len: size of @result, at least CXD2880_CPU_RESULT_SIZE.
 *
 * The call writes the command to bank 0x10, waits for the CPU and reads the
 * mailbox back from bank 0x1a, like the kernel cpucmd debugfs file.
 *
 * Return: 0 on success, or a negative errno. @result is only meaningful when
 * the call succeeds.
 */
int cxd2880_cpu_command(struct cxd2880_dev *dev, uint16_t command,
			uint8_t *result, size_t result_len);

/*
 * LNA threshold override. Mirrors the kernel lna_thrs file: one pair of
 * off-to-on and on-to-off thresholds is applied to every air-table entry.
 * The override is kept across cxd2880_wake() and is written again by chip
 * initialisation. cxd2880_reset_lna_thresholds() drops the override and puts
 * the SDK defaults back.
 *
 * Return: 0 on success, or a negative errno.
 */
int cxd2880_set_lna_thresholds(struct cxd2880_dev *dev, unsigned int off_on,
			       unsigned int on_off);
int cxd2880_reset_lna_thresholds(struct cxd2880_dev *dev);

/*
 * I/Q sample capture.
 *
 * The demodulator exposes an undocumented sample monitor in DMD bank 0x1b,
 * registers 0x45-0x48. Every read returns two fresh 12-bit two's complement
 * samples, I then Q. cxd2880_iqcap_start() selects the bank and records the
 * requested number of samples in one blocking pass, the same way the kernel
 * debugfs iqcap file does.
 *
 * The capture is held in a normal heap buffer owned by the handle. It is
 * bounded to CXD2880_IQCAP_MAX_SAMPLES records and remains readable until
 * cxd2880_iqcap_free(). A capture is not serialised against a tune or a
 * running stream; stop the TS reader before starting one.
 */

/* Largest accepted capture, in samples. Matches the kernel debugfs limit. */
#define CXD2880_IQCAP_MAX_SAMPLES 262144

/* One raw record on the wire: 8 bytes, all little-endian. */
#define CXD2880_IQCAP_RECORD_SIZE 8

/*
 * struct cxd2880_iqcap_record - one decoded sample.
 *
 * This is the host-order view. The raw byte stream returned by
 * cxd2880_iqcap_read() stores the same fields little-endian:
 *   offset 0: t_ns, uint32
 *   offset 4: i, int16 (12-bit sample sign-extended)
 *   offset 6: q, int16
 * t_ns is nanoseconds since the first sample, modulo 2^32.
 */
struct cxd2880_iqcap_record {
	uint32_t t_ns;
	int16_t i;
	int16_t q;
};

struct cxd2880_iqcap;

/*
 * struct cxd2880_iqcap_summary - outcome of a capture.
 *
 * requested and captured are sample counts, bytes is captured times
 * CXD2880_IQCAP_RECORD_SIZE, and cancelled is 1 when the capture stopped
 * before the requested count because cxd2880_iqcap_cancel() was called.
 */
struct cxd2880_iqcap_summary {
	uint32_t requested;
	uint32_t captured;
	uint64_t bytes;
	int cancelled;
};

/*
 * cxd2880_iqcap_start - capture @samples I/Q records.
 *
 * @samples must be in 1..CXD2880_IQCAP_MAX_SAMPLES. On success and on a
 * capture error *cap receives a handle that owns the (possibly partial)
 * buffer; on a validation or allocation error *cap is NULL.
 *
 * Return: 0 when every sample was captured, -ECANCELED when a concurrent
 * cxd2880_iqcap_cancel() stopped the capture early, or another negative errno
 * when a register access failed. In the last two cases the caller may still
 * stream the partial capture with cxd2880_iqcap_read().
 */
int cxd2880_iqcap_start(struct cxd2880_dev *dev, uint32_t samples,
			struct cxd2880_iqcap **cap);

/*
 * cxd2880_iqcap_read - copy the next raw records out of a capture.
 *
 * @buf receives up to @len bytes of the little-endian stream described above.
 * Reads are sequential and a short read means the capture is exhausted.
 *
 * Return: bytes copied, 0 at the end of the capture, or a negative errno.
 */
ssize_t cxd2880_iqcap_read(struct cxd2880_iqcap *cap, void *buf, size_t len);

/*
 * cxd2880_iqcap_stop - finish a capture and report what was recorded.
 *
 * Fills @summary (which may be NULL) and marks the handle stopped. It is
 * idempotent and does not release the buffer; cxd2880_iqcap_read() still
 * works until cxd2880_iqcap_free().
 *
 * Return: 0, or -EINVAL on a NULL handle.
 */
int cxd2880_iqcap_stop(struct cxd2880_iqcap *cap,
		       struct cxd2880_iqcap_summary *summary);

/*
 * cxd2880_iqcap_cancel - stop a capture in progress.
 *
 * Sets a flag checked between samples by the thread inside
 * cxd2880_iqcap_start(). It performs only a plain store, so it is safe to call
 * from a signal handler. The next start on the same device clears the flag.
 */
void cxd2880_iqcap_cancel(struct cxd2880_dev *dev);

/* Release a capture handle and its heap buffer. NULL is accepted. */
void cxd2880_iqcap_free(struct cxd2880_iqcap *cap);

/*
 * cxd2880_cancel - ask the current tune, read or scan to stop early.
 *
 * Sets a flag checked between tune phases, in the TS read/poll loop and
 * between scan candidates. The call only performs a plain atomic store, so it
 * is safe to use from a signal handler. cxd2880_scan_cancel() is an alias.
 * A new cxd2880_tune() clears the flag; a cancelled tune or read returns
 * -ECANCELED.
 */
void cxd2880_cancel(struct cxd2880_dev *dev);

/*
 * cxd2880_set_wait_hook - let the caller run the settle waits of a tune.
 *
 * A tune waits a second for the AGC between its two phases (and up to
 * three more for an automatic DVB-T2/DVB-T choice). Without a hook the
 * library sleeps, with the caller's locks held. With one, it calls
 * @hook(@arg, ms) instead: the hook may release the lock that serialises
 * the calls on @dev, sleep @ms and take the lock again before it returns.
 *
 * During the AGC wait the handle reports a tune in progress without
 * touching the bus: cxd2880_read_status() no sync (sync -1, no lock),
 * cxd2880_read_signal() 0 %, cxd2880_read_monitor_text() the header and
 * "tuning=1", cxd2880_read_ts() -EAGAIN, and a second cxd2880_tune()
 * -EBUSY. During the automatic-standard polls the calls work as usual.
 * A NULL @hook restores the plain sleep.
 */
void cxd2880_set_wait_hook(struct cxd2880_dev *dev,
			   void (*hook)(void *arg, unsigned int ms), void *arg);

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

/*
 * cxd2880_read_status_fast - the cheap subset of cxd2880_read_status().
 *
 * Reads only the demodulator sync state, so it skips the SNR monitor and the
 * rest of the slow, lock-dependent measurements. The frequency, bandwidth,
 * standard, sync and lock fields are filled like the full call; snr_mdb is
 * -1. Use it from a tight polling loop that only needs lock progress.
 */
int cxd2880_read_status_fast(struct cxd2880_dev *dev,
			     struct cxd2880_status *status);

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

/*
 * PID filter.
 *
 * The demodulator has 16 filter slots. Each slot is either disabled or holds
 * one 13-bit PID. A positive filter passes only the listed PIDs; a negative
 * filter passes everything except them. Slots can be reprogrammed at any time
 * with cxd2880_set_pid_filter().
 *
 * A request of at most CXD2880_TS_PID_SLOTS entries is programmed into the
 * hardware filter. A larger request, up to CXD2880_TS_SW_PIDS_MAX entries,
 * puts the hardware into its pass-all mode and keeps the list in software;
 * cxd2880_read_ts() then drops the unwanted packets on the host. Requests
 * beyond CXD2880_TS_SW_PIDS_MAX fail with -E2BIG instead of being truncated.
 *
 * The handle is not thread-safe. A filter change is safe between reads, but
 * do not call cxd2880_set_pid_filter() or cxd2880_clear_pid_filter() while a
 * cxd2880_read_ts() is in flight on the same handle.
 */
#define CXD2880_TS_PID_SLOTS 16
#define CXD2880_TS_SW_PIDS_MAX 256

struct cxd2880_ts_pid {
	uint16_t pid;
	int enabled;
};

struct cxd2880_ts_pid_filter {
	int negative;
	size_t count;				/* enabled entries in @pid */
	struct cxd2880_ts_pid pid[CXD2880_TS_PID_SLOTS];
};

/* Optional: pass through only the listed PIDs, or drop them if @negative. */
int cxd2880_set_pid_filter(struct cxd2880_dev *dev, const uint16_t *pids,
			   size_t count, int negative);
int cxd2880_clear_pid_filter(struct cxd2880_dev *dev);

/*
 * cxd2880_get_pid_filter - read the filter the demodulator currently holds.
 *
 * @filter receives the negative flag and the enabled slots, compacted in
 * hardware order. Disabled slots are not reported. This reads the chip, so it
 * also sees a filter installed by a previous process. When a host-side
 * software filter is active the hardware holds pass-all, so use
 * cxd2880_get_pid_stats() to read back the effective list.
 *
 * Return: 0, or a negative errno.
 */
int cxd2880_get_pid_filter(struct cxd2880_dev *dev,
			   struct cxd2880_ts_pid_filter *filter);

/*
 * TS output configuration.
 *
 * The fields mirror the tuner's TS output knobs. A struct is used both for
 * reading the current configuration and for applying a partial update: on a
 * set only the fields named in @fields are written, on a get @fields names
 * the values that were filled.
 *
 * The TS pin level knob only exists when the chip drives a parallel TS bus.
 * On this SPI interface cxd2880_ts_config_set() reports -ENOTTY for it rather
 * than pretending the write happened.
 */
enum cxd2880_ts_field {
	CXD2880_TS_FIELD_PIN_CURRENT		= 1u << 0,
	CXD2880_TS_FIELD_PIN_PULLUP_MANUAL	= 1u << 1,
	CXD2880_TS_FIELD_PIN_PULLUP		= 1u << 2,
	CXD2880_TS_FIELD_PIN_LEVEL		= 1u << 3,
	CXD2880_TS_FIELD_CLOCK_MODE		= 1u << 4,
	CXD2880_TS_FIELD_BYTE_CLOCK		= 1u << 5,
	CXD2880_TS_FIELD_PACKET_GAP		= 1u << 6,
	CXD2880_TS_FIELD_BACKWARDS_COMPATIBLE	= 1u << 7,
	CXD2880_TS_FIELD_PWM			= 1u << 8,
	CXD2880_TS_FIELD_INTERRUPT		= 1u << 9,
	CXD2880_TS_FIELD_BUF_ALMOST_EMPTY	= 1u << 10,
	CXD2880_TS_FIELD_BUF_ALMOST_FULL	= 1u << 11,
	CXD2880_TS_FIELD_BUF_READ_READY		= 1u << 12,
	CXD2880_TS_FIELD_PID_FILTER		= 1u << 13,
	CXD2880_TS_FIELD_ALL			= (1u << 14) - 1,
};

enum cxd2880_ts_clock_mode {
	CXD2880_TS_CLOCK_FULL = 0,
	CXD2880_TS_CLOCK_HALF = 1,
};

/* Nominal rates used to name the two serial clock selections. */
#define CXD2880_TS_CLOCK_FULL_HZ 27000000U
#define CXD2880_TS_CLOCK_HALF_HZ 13500000U

struct cxd2880_ts_config {
	uint32_t fields;			/* CXD2880_TS_FIELD_* */

	/* TS pin. */
	unsigned int pin_current;		/* 0..0x3f */
	int pin_pullup_manual;			/* 0 or 1 */
	unsigned int pin_pullup;		/* 0..0x3f */
	int pin_output_enable;			/* drive the TS pin explicitly */
	int pin_high;				/* 0 low, 1 high */

	/* Clocks. */
	enum cxd2880_ts_clock_mode clock_mode;
	unsigned int byte_clock_manual;		/* 0..0xff */

	/* Packet formatting and host signalling. */
	unsigned int packet_gap;		/* 0..7 */
	int backwards_compatible;		/* 0 or 1 */
	unsigned int pwm;			/* 0..0x1000 */
	uint16_t interrupt;			/* interrupt mask */

	/* TS buffer thresholds, 11 bits each. */
	unsigned int buf_almost_empty;
	unsigned int buf_almost_full;
	unsigned int buf_read_ready;

	struct cxd2880_ts_pid_filter pid_filter;
};

/*
 * cxd2880_ts_config_get - read the current TS output configuration.
 *
 * Register-backed knobs are read back from the chip; the clock selectors and
 * backwards-compatible mode come from the tuner state. @cfg->fields is set to
 * CXD2880_TS_FIELD_ALL on success.
 */
int cxd2880_ts_config_get(struct cxd2880_dev *dev,
			  struct cxd2880_ts_config *cfg);

/*
 * cxd2880_ts_config_set - apply the fields named in @cfg->fields.
 *
 * All values are range-checked before the first register is written, so a bad
 * value leaves the chip untouched. Fields that the current interface cannot
 * program (for example the parallel TS pin level on SPI) return -ENOTTY.
 * Unknown field bits return -EINVAL. Setting an empty field set is an error.
 */
int cxd2880_ts_config_set(struct cxd2880_dev *dev,
			  const struct cxd2880_ts_config *cfg);

/* Carrier offset of the current tune, in Hz. */
int cxd2880_read_carrier_offset(struct cxd2880_dev *dev, int32_t *offset_hz);

/* RF level in millidecibel-metres (0.001 dBm); available after tune2. */
int cxd2880_read_rf_level(struct cxd2880_dev *dev, int *rf_level_mdbm);

/*
 * cxd2880_get_dvbt_info / cxd2880_get_dvbt2_info - read one system's monitors.
 *
 * The dedicated getters fill the physical layer block of the requested
 * system. cxd2880_get_stats() is the combined snapshot and uses the same
 * monitor calls. Each monitor that is not ready leaves its field unavailable
 * instead of failing the call, and an inactive device fills the -1 defaults.
 *
 * Return: 0 on success, -EINVAL when the arguments are bad or the tuner is
 * tuned to the other system, or another negative errno.
 */
int cxd2880_get_dvbt_info(struct cxd2880_dev *dev,
			  struct cxd2880_dvbt_info *info);
int cxd2880_get_dvbt2_info(struct cxd2880_dev *dev,
			   struct cxd2880_dvbt2_info *info);

/*
 * cxd2880_get_stats - read a kernel-parity monitor snapshot.
 *
 * Fills @stats for the system that is currently tuned. Individual monitor
 * calls that are not ready yet (-EAGAIN) or not applicable (-EINVAL) leave
 * their field unavailable instead of failing the whole snapshot, so this is
 * usable before the mux is locked. The call returns 0 with a snapshot even
 * when only the sync state could be read.
 */
int cxd2880_get_stats(struct cxd2880_dev *dev, struct cxd2880_stats *stats);

/*
 * cxd2880_read_monitor_text - the kernel driver's debugfs status, from userspace.
 *
 * Writes "key=value" lines in the format of the kernel fork's debugfs
 * status file (status_version=1), so the consumers written for it (the
 * Tvheadend CXD2880 poller, dvb_monitor) read a userspace tuner unchanged:
 * state, sys, freq_khz, bw_mhz first, then whatever the demodulator has.
 * With @full the undocumented channel monitors follow (chan_state, echo
 * delay/spread/level, chan_var_raw, ...: see docs/cxd2880-registers.md in
 * the monorepo); they are printed only with TS lock, when they mean
 * something. A field that cannot be read is left out rather than guessed.
 *
 * Returns the length written, -EINVAL on bad arguments or -ENOSPC when
 * @len is too small (the full text is under 1 KiB). The caller serialises
 * it with the other calls on @dev.
 */
int cxd2880_read_monitor_text(struct cxd2880_dev *dev, int full, char *buf,
			      size_t len);

struct cxd2880_ts_stats {
	uint64_t packets;
	uint64_t bytes;
	uint32_t starts;
	uint32_t info_errors;
	uint32_t read_errors;
	uint32_t overflow;
	uint32_t underflow;
	uint32_t max_backlog;
};

/* Counters for the TS buffer protocol; reset when a stream starts. */
int cxd2880_get_ts_stats(struct cxd2880_dev *dev,
			 struct cxd2880_ts_stats *stats);

/*
 * Number of times the tuner TS buffer overflow flag turned on since the
 * stream started. The flag stays set after the first loss, so @overflow in
 * cxd2880_ts_stats grows with every subsequent poll; this counter is the
 * one to alert on. It is a separate accessor because cxd2880_ts_stats is
 * caller-allocated and its layout is part of the ABI.
 */
int cxd2880_get_ts_overflow_events(struct cxd2880_dev *dev,
				   uint32_t *events);

#define CXD2880_TS_PID_STATS_MAX CXD2880_TS_SW_PIDS_MAX

/* Per-PID packet and byte count; @pid is zero when the entry is unused. */
struct cxd2880_pid_count {
	uint16_t pid;
	uint64_t packets;
	uint64_t bytes;
};

/*
 * struct cxd2880_pid_stats - accounting for the active PID filter.
 *
 * @filter_active is 0 when no filter is installed, in which case the rest of
 * the struct is zero. @software is 1 when the list is applied on the host
 * because it did not fit the 16 hardware slots. @count is the number of
 * entries in @pid, in request order.
 *
 * @total_packets and @total_bytes count the packets cxd2880_read_ts()
 * returned to the caller. @dropped_packets and @dropped_bytes count the
 * packets the host-side filter discarded; they stay zero for a hardware
 * filter, because the demodulator drops those before the host sees them.
 *
 * Each @pid entry counts every returned packet with that PID. In a negative
 * software filter the listed PIDs are the dropped ones, so their entries
 * count drops rather than returned packets.
 *
 * The counters reset when the filter is set or cleared and when a new stream
 * starts (the first read after a tune or a wake).
 */
struct cxd2880_pid_stats {
	int filter_active;
	int negative;
	int software;
	size_t count;
	uint64_t total_packets;
	uint64_t total_bytes;
	uint64_t dropped_packets;
	uint64_t dropped_bytes;
	struct cxd2880_pid_count pid[CXD2880_TS_PID_STATS_MAX];
};

/* Copy the current PID-filter counters; see struct cxd2880_pid_stats. */
int cxd2880_get_pid_stats(struct cxd2880_dev *dev,
			  struct cxd2880_pid_stats *stats);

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

/*
 * struct cxd2880_scan_service - one service found by scan identification.
 *
 * The service table (SDT) supplies @service_id, @service_type, @provider and
 * @name. The EIT present/following table supplies @event_name and @event_text
 * when the mux carries a short event for that service; @has_event is 0
 * otherwise. Names are the raw DVB text bytes; no character set conversion is
 * performed. An empty provider name is valid.
 *
 * This is a new type for API v1: it does not change struct
 * cxd2880_scan_result, so programs built against an older library keep
 * working.
 */
#define CXD2880_SCAN_MAX_SERVICES 32
#define CXD2880_SCAN_SERVICE_NAME_SIZE 64
#define CXD2880_SCAN_EVENT_NAME_SIZE 128
#define CXD2880_SCAN_EVENT_TEXT_SIZE 256

struct cxd2880_scan_service {
	uint16_t service_id;
	int service_type;		/* -1 when the SDT did not say */
	char name[CXD2880_SCAN_SERVICE_NAME_SIZE];
	char provider[CXD2880_SCAN_SERVICE_NAME_SIZE];
	int has_event;
	char event_name[CXD2880_SCAN_EVENT_NAME_SIZE];
	char event_text[CXD2880_SCAN_EVENT_TEXT_SIZE];
};

/*
 * cxd2880_scan_service_count - services kept from the latest identification.
 *
 * The scanner refreshes the service list for every candidate that it
 * identifies. Read it from the scan callback: the list describes the result
 * being delivered and is replaced by the next one. The count is zero when
 * identification was disabled, did not run, or the mux carried no SDT.
 */
size_t cxd2880_scan_service_count(const struct cxd2880_dev *dev);

/*
 * cxd2880_scan_get_services - copy the latest service list.
 *
 * Copies at most @max entries into @services (which may be NULL when @max is
 * zero) and returns the number of entries available, so a caller can discover
 * the size with a first call. The list is bounded to CXD2880_SCAN_MAX_SERVICES
 * entries; services beyond that bound are not collected.
 */
size_t cxd2880_scan_get_services(const struct cxd2880_dev *dev,
				 struct cxd2880_scan_service *services,
				 size_t max);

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

/* Thread-safe alias for cxd2880_cancel(); kept for scan callers. */
void cxd2880_scan_cancel(struct cxd2880_dev *dev);

const char *cxd2880_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif /* LIBCXD2880_H */
