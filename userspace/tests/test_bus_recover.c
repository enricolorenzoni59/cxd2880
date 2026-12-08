// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for bus-error handling and cxd2880_recover_bus().
 *
 * A fake register and SPI transport drives the public read and recovery paths
 * without a tuner. A reopen hook replaces the spidev open only for the test,
 * so the transport can fail or come back while the in-memory chip model keeps
 * answering the init sequence.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_devio_spi.h"
#include "cxd2880_io.h"
#include "cxd2880_priv.h"
#include "cxd2880_spidev.h"
#include "cxd2880_tnrdmd.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define LOOP_ITERATIONS 1000

static u8 fake_mem[2][256][256];
static int fake_bank[2];
static int reg_write_err;
static int spi_write_err;
static int spi_info_err;
static int spi_read_err;
static int spi_partial;
static int reopen_err;
static int reopen_count;

static uint16_t seq[8];
static size_t seq_len;
static size_t seq_pos;
static u8 ts_buf[4 * 188];
static int transport_calls;

static int tgt_index(enum cxd2880_io_tgt tgt)
{
	return tgt == CXD2880_IO_TGT_DMD ? 1 : 0;
}

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	int t = tgt_index(tgt);
	u32 i;

	(void)io;
	if (tgt == CXD2880_IO_TGT_SYS && sub == 0xfd && size >= 1) {
		data[0] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
		return 0;
	}
	for (i = 0; i < size; i++)
		data[i] = fake_mem[t][fake_bank[t]][(u8)(sub + i)];
	/* rf_init1 polls these PLL/ready bits. */
	if (tgt == CXD2880_IO_TGT_SYS && (sub == 0x10 || sub == 0x11) &&
	    size >= 1)
		data[0] = 0x01;
	/* sleep2 polls this bit until the analogue block is ready. */
	if (tgt == CXD2880_IO_TGT_DMD && sub == 0xb2 && size >= 1)
		data[0] = 0x01;
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	int t = tgt_index(tgt);
	u32 i;

	(void)io;
	if (reg_write_err)
		return reg_write_err;
	for (i = 0; i < size; i++)
		fake_mem[t][fake_bank[t]][(u8)(sub + i)] = data[i];
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	int t = tgt_index(tgt);

	(void)io;
	if (reg_write_err)
		return reg_write_err;
	if (sub == 0x00)
		fake_bank[t] = data;
	else
		fake_mem[t][fake_bank[t]][sub] = data;
	return 0;
}

static int fake_spi_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	return spi_write_err;
}

/*
 * A transport that reports every transfer. cxd2880_close() on a handle whose
 * failed recovery cleared the real SPI callbacks must not reach these.
 */
static int counted_spi_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	transport_calls++;
	return -EIO;
}

static int counted_spi_write_read(struct cxd2880_spi *spi, const u8 *tx,
				  u32 tx_size, u8 *rx, u32 rx_size)
{
	(void)spi;
	(void)tx;
	(void)tx_size;
	(void)rx;
	(void)rx_size;
	transport_calls++;
	return -EIO;
}

static int fake_spi_write_read(struct cxd2880_spi *spi, const u8 *tx,
			       u32 tx_size, u8 *rx, u32 rx_size)
{
	(void)spi;
	if (spi_info_err && tx_size == 1 && tx[0] == 0x20)
		return spi_info_err;
	if (tx_size == 1 && tx[0] == 0x20) {
		size_t left = seq_len - seq_pos;

		if (rx_size < 2)
			return -EINVAL;
		rx[0] = (u8)((left >> 8) & 0x07);
		rx[1] = (u8)(left & 0xff);
		return 0;
	}
	if (spi_read_err && tx_size == 3 && tx[0] == 0x10) {
		/* Model a partial transfer that is then abandoned. */
		if (spi_partial && rx && rx_size)
			memset(rx, 0xa5, rx_size / 2);
		return spi_read_err;
	}
	if (tx_size == 3 && tx[0] == 0x10) {
		size_t want = ((size_t)tx[1] << 8) | tx[2];
		size_t i, n = rx_size / 188;

		if (n > want)
			n = want;
		if (n > seq_len - seq_pos)
			n = seq_len - seq_pos;
		for (i = 0; i < n; i++) {
			u8 *pkt = rx + i * 188;
			uint16_t pid = seq[seq_pos + i];

			memset(pkt, 0xff, 188);
			pkt[0] = 0x47;
			pkt[1] = (u8)((pid >> 8) & 0x1f);
			pkt[2] = (u8)(pid & 0xff);
		}
		seq_pos += n;
		return 0;
	}
	return -EINVAL;
}

static void install_fake_io(struct cxd2880_dev *dev)
{
	dev->io.read_regs = fake_read_regs;
	dev->io.write_regs = fake_write_regs;
	dev->io.write_reg = fake_write_reg;
	dev->tnr.io = &dev->io;
}

/*
 * Test seam used by cxd2880_recover_bus(): reopen the transport and install
 * the fake io callbacks. A real handle leaves the hook NULL.
 */
static int fake_reopen(struct cxd2880_dev *dev)
{
	reopen_count++;
	if (reopen_err)
		return reopen_err;

	dev->sp.fd = 42;
	dev->sp.max_xfer = 1u << 18;
	dev->sp.retry_attempts = CXD2880_SPI_DEFAULT_ATTEMPTS;
	dev->sp.spi.write = fake_spi_write;
	dev->sp.spi.write_read = fake_spi_write_read;
	dev->sp.spi.flags = dev->speed_hz;
	dev->sp.spi.user = &dev->sp;
	install_fake_io(dev);
	return 0;
}

static void fake_reset(void)
{
	memset(fake_mem, 0, sizeof(fake_mem));
	memset(fake_bank, 0, sizeof(fake_bank));
	reg_write_err = 0;
	spi_write_err = 0;
	spi_info_err = 0;
	spi_read_err = 0;
	spi_partial = 0;
	reopen_err = 0;
	reopen_count = 0;
	seq_len = 0;
	seq_pos = 0;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->sp.max_xfer = 1u << 18;
	dev->sp.spi.write = fake_spi_write;
	dev->sp.spi.write_read = fake_spi_write_read;
	snprintf(dev->spi_path, sizeof(dev->spi_path), "/dev/fake-spi");
	dev->speed_hz = 1000000;
	dev->bus_reopen = fake_reopen;
	install_fake_io(dev);
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = CXD2880_TNRDMD_STATE_SLEEP;
	dev->ts_started = 1;
}

static void check_recover_success(void)
{
	struct cxd2880_dev dev;

	fake_reset();
	init_dev(&dev);
	dev.cancel = 1;
	dev.bus_error = -ENODEV;
	dev.freq_hz = 608000000;
	dev.bw_hz = 8000000;
	dev.std = CXD2880_DVBT;
	dev.ts_started = 1;
	dev.lna_override = 1;
	dev.lna_air.thrs[0].off_on = 0x21;
	dev.lna_air.thrs[0].on_off = 0x2f;
	dev.tnr.lna_thrs_tbl_air = &dev.lna_air;

	CHECK(cxd2880_recover_bus(&dev) == 0);
	CHECK(reopen_count == 1);
	CHECK(dev.sp.fd == 42);
	CHECK(dev.bus_error == 0);
	CHECK(dev.cancel == 0);
	CHECK(dev.freq_hz == 0);
	CHECK(dev.bw_hz == 0);
	CHECK(dev.std == CXD2880_AUTO);
	CHECK(dev.ts_started == 0);

	/* The diagnostic LNA override survives the create() that init runs. */
	CHECK(dev.lna_override == 1);
	CHECK(dev.tnr.lna_thrs_tbl_air == &dev.lna_air);
	CHECK(dev.lna_air.thrs[0].off_on == 0x21);
	CHECK(dev.lna_air.thrs[0].on_off == 0x2f);
}

static void check_recover_arguments(void)
{
	struct cxd2880_dev dev;

	fake_reset();
	init_dev(&dev);
	dev.spi_path[0] = '\0';

	CHECK(cxd2880_recover_bus(NULL) == -EINVAL);
	CHECK(cxd2880_recover_bus(&dev) == -EINVAL);
	CHECK(reopen_count == 0);
}

static void check_recover_open_failure(void)
{
	struct cxd2880_dev dev;

	fake_reset();
	init_dev(&dev);
	reopen_err = -ENODEV;

	/* A failed reopen leaves a closed, reusable handle. */
	CHECK(cxd2880_recover_bus(&dev) == -ENODEV);
	CHECK(reopen_count == 1);
	CHECK(dev.sp.fd == -1);
	CHECK(strcmp(dev.spi_path, "/dev/fake-spi") == 0);
	CHECK(dev.speed_hz == 1000000);

	reopen_err = 0;
	CHECK(cxd2880_recover_bus(&dev) == 0);
	CHECK(reopen_count == 2);
	CHECK(dev.sp.fd == 42);
}

static void check_recover_init_failure(void)
{
	struct cxd2880_dev dev;

	fake_reset();
	init_dev(&dev);
	reg_write_err = -EIO;

	/* A reopen that succeeds but cannot initialise is closed again. */
	CHECK(cxd2880_recover_bus(&dev) == -EIO);
	CHECK(reopen_count == 1);
	CHECK(dev.sp.fd == -1);

	reg_write_err = 0;
	CHECK(cxd2880_recover_bus(&dev) == 0);
	CHECK(dev.sp.fd == 42);
}

static void check_failed_recover_then_close(void)
{
	struct cxd2880_dev *dev = calloc(1, sizeof(*dev));

	CHECK(dev != NULL);
	if (!dev)
		return;
	fake_reset();
	dev->sp.fd = -1;
	dev->sp.max_xfer = 1u << 18;
	dev->sp.retry_attempts = CXD2880_SPI_DEFAULT_ATTEMPTS;
	/*
	 * Wire a transport that answers, with no fd to close, and make the
	 * reopen after the fault fail on a device node that does not exist.
	 */
	dev->sp.spi.write = counted_spi_write;
	dev->sp.spi.write_read = counted_spi_write_read;
	dev->sp.spi.user = &dev->sp;
	snprintf(dev->spi_path, sizeof(dev->spi_path),
		 "/nonexistent/cxd2880-test-spi");
	dev->speed_hz = 1000000;
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = CXD2880_TNRDMD_STATE_ACTIVE;
	dev->tnr.sys = CXD2880_DTV_SYS_DVBT;
	CHECK(cxd2880_io_spi_create(&dev->io, &dev->sp.spi, 0) == 0);
	dev->tnr.io = &dev->io;

	/*
	 * The reopen fails, so the transport callbacks are cleared. The handle
	 * is still ACTIVE from the streaming fault; close() must not walk the
	 * active-tuner shutdown through the now-NULL SPI callbacks.
	 */
	CHECK(cxd2880_recover_bus(dev) == -ENOENT);
	CHECK(dev->sp.fd == -1);
	CHECK(dev->sp.spi.write == NULL);
	CHECK(dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE);

	/* A second attempt still reports the failure and stays safe to close. */
	CHECK(cxd2880_recover_bus(dev) == -ENOENT);
	CHECK(dev->tnr.state != CXD2880_TNRDMD_STATE_ACTIVE);

	transport_calls = 0;
	cxd2880_close(dev);
	CHECK(transport_calls == 0);
}

static void check_fault_classification(void)
{
	static const int faults[] = { ENODEV, EPIPE, EIO };
	size_t i;

	for (i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		struct cxd2880_dev dev;
		struct cxd2880_ts_stats st;
		int err = -faults[i];

		/* An info-read fault marks the bus and stops the stream. */
		fake_reset();
		init_dev(&dev);
		spi_info_err = err;
		CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) == err);
		CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
		CHECK(st.info_errors == 1);
		CHECK(st.read_errors == 0);
		CHECK(dev.bus_error == err);
		/* The read path does not silently reopen or restart the stream. */
		CHECK(dev.ts_started == 1);

		/* A faulted handle fails fast instead of touching the bus again. */
		CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) == err);
		CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
		CHECK(st.info_errors == 1);

		/* A data-read fault is counted separately. */
		fake_reset();
		init_dev(&dev);
		seq[0] = 0x100;
		seq_len = 1;
		spi_read_err = err;
		spi_partial = 1;
		CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) == err);
		CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
		CHECK(st.info_errors == 0);
		CHECK(st.read_errors == 1);
		CHECK(dev.bus_error == err);
		/* The read path does not silently reopen or restart the stream. */
		CHECK(dev.ts_started == 1);

		/* The data fault also fails fast without another transfer. */
		CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) == err);
		CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
		CHECK(st.read_errors == 1);

		/* Recovery clears the fault and the caller can tune again. */
		CHECK(cxd2880_recover_bus(&dev) == 0);
		CHECK(dev.bus_error == 0);
	}
}

static void check_timeout_is_not_a_bus_fault(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_stats st;

	fake_reset();
	init_dev(&dev);
	spi_info_err = -ETIMEDOUT;
	CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) ==
	      -ETIMEDOUT);
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(st.info_errors == 1);
	/* A timeout is transient: it does not invalidate the transport. */
	CHECK(dev.bus_error == 0);
	CHECK(dev.ts_started == 1);

	/* Nor does a bad request. */
	fake_reset();
	init_dev(&dev);
	spi_info_err = -EINVAL;
	CHECK(cxd2880_read_ts(&dev, ts_buf, sizeof(ts_buf), 0) == -EINVAL);
	CHECK(dev.bus_error == 0);
}

static void check_repeated_lifecycle(void)
{
	int i;

	for (i = 0; i < LOOP_ITERATIONS; i++) {
		struct cxd2880_dev *dev = calloc(1, sizeof(*dev));
		u8 buf[188];

		CHECK(dev != NULL);
		if (!dev)
			return;
		fake_reset();
		init_dev(dev);
		seq[0] = 0x100;
		seq_len = 1;
		CHECK(cxd2880_read_ts(dev, buf, sizeof(buf), 0) == 188);
		/* close() sleeps the tuner and frees the handle. */
		cxd2880_close(dev);
	}
}

static void check_failed_open_loop(void)
{
	int i;

	for (i = 0; i < LOOP_ITERATIONS; i++) {
		struct cxd2880_dev *dev = (struct cxd2880_dev *)0x1;
		int ret;

		ret = cxd2880_open(&dev, "/nonexistent/cxd2880-test-spi",
				   1000000);
		CHECK(ret == -ENOENT);
		CHECK(dev == NULL);
	}
}

int main(void)
{
	check_recover_success();
	check_recover_arguments();
	check_recover_open_failure();
	check_recover_init_failure();
	check_failed_recover_then_close();
	check_fault_classification();
	check_timeout_is_not_a_bus_fault();
	check_repeated_lifecycle();
	check_failed_open_loop();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: bus recover\n");
	return 0;
}
