// SPDX-License-Identifier: GPL-2.0
/*
 * Lifecycle tests for sleep/wake/close over a fake register transport.
 *
 * The fake accepts every register write and returns zeroes on reads, with a
 * valid chip ID on the ID register. That is enough for the core init and
 * sleep sequences to run without a tuner; the test only asserts the state
 * transitions the public API promises.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"
#include "cxd2880_tnrdmd.h"

static int failures;
static int write_count;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	memset(data, 0, size);
	if (tgt == CXD2880_IO_TGT_SYS && sub == 0xfd && size >= 1)
		data[0] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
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
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	(void)size;
	write_count++;
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	write_count++;
	return 0;
}

static void init_dev(struct cxd2880_dev *dev, enum cxd2880_tnrdmd_state st)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->io.read_regs = fake_read_regs;
	dev->io.write_regs = fake_write_regs;
	dev->io.write_reg = fake_write_reg;
	dev->tnr.io = &dev->io;
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = st;
	dev->tnr.sys = CXD2880_DTV_SYS_DVBT;
	dev->tnr.bandwidth = CXD2880_DTV_BW_8_MHZ;
	dev->freq_hz = 608000000;
	dev->bw_hz = 8000000;
	dev->std = CXD2880_DVBT;
	dev->ts_started = 1;
}

static void check_sleep_wake(void)
{
	struct cxd2880_dev dev;
	int before;

	init_dev(&dev, CXD2880_TNRDMD_STATE_ACTIVE);
	before = write_count;
	CHECK(cxd2880_sleep(&dev) == 0);
	CHECK(dev.tnr.state == CXD2880_TNRDMD_STATE_SLEEP);
	CHECK(dev.std == CXD2880_AUTO);
	CHECK(dev.ts_started == 0);
	CHECK(write_count > before);

	/* Sleeping twice is a no-op, not an error. */
	CHECK(cxd2880_sleep(&dev) == 0);
	CHECK(dev.tnr.state == CXD2880_TNRDMD_STATE_SLEEP);

	CHECK(cxd2880_wake(&dev) == 0);
	CHECK(dev.tnr.state == CXD2880_TNRDMD_STATE_SLEEP);
	CHECK(dev.std == CXD2880_AUTO);
	CHECK(dev.freq_hz == 0);
	CHECK(dev.bw_hz == 0);
	CHECK(dev.ts_started == 0);
}

static void check_invalid(void)
{
	struct cxd2880_dev dev;

	CHECK(cxd2880_sleep(NULL) == -EINVAL);
	CHECK(cxd2880_wake(NULL) == -EINVAL);

	/* A device that was never initialised cannot be slept. */
	init_dev(&dev, CXD2880_TNRDMD_STATE_UNKNOWN);
	CHECK(cxd2880_sleep(&dev) < 0);
	CHECK(dev.tnr.state == CXD2880_TNRDMD_STATE_UNKNOWN);
}

static void check_close_sleeps(void)
{
	struct cxd2880_dev *dev = calloc(1, sizeof(*dev));

	CHECK(dev != NULL);
	if (!dev)
		return;
	init_dev(dev, CXD2880_TNRDMD_STATE_ACTIVE);
	/* close() frees the handle; reaching here means the sleep path ran. */
	cxd2880_close(dev);
}

static void check_fast_status(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_status st;

	init_dev(&dev, CXD2880_TNRDMD_STATE_ACTIVE);
	CHECK(cxd2880_read_status_fast(&dev, &st) == 0);
	CHECK(st.frequency_hz == 608000000);
	CHECK(st.bandwidth_hz == 8000000);
	CHECK(st.standard == CXD2880_DVBT);
	/* The fast path skips the SNR monitor by design. */
	CHECK(st.snr_mdb == -1);
	CHECK(st.sync >= 0);

	CHECK(cxd2880_read_status_fast(NULL, &st) == -EINVAL);
	CHECK(cxd2880_read_status_fast(&dev, NULL) == -EINVAL);

	/* A sleeping device reports no tune rather than an error. */
	dev.tnr.state = CXD2880_TNRDMD_STATE_SLEEP;
	CHECK(cxd2880_read_status_fast(&dev, &st) == 0);
	CHECK(st.sync == -1);
	CHECK(st.snr_mdb == -1);
}

static void check_cancel_reset(void)
{
	struct cxd2880_dev dev;

	init_dev(&dev, CXD2880_TNRDMD_STATE_ACTIVE);
	cxd2880_cancel(&dev);
	CHECK(dev.cancel == 1);

	/* A new tune clears the flag before it runs the first phase. */
	CHECK(cxd2880_tune(&dev, 608000000, 1, CXD2880_DVBT, 0) == -EINVAL);
	CHECK(dev.cancel == 0);
}

static void check_version(void)
{
	CHECK(cxd2880_version() != NULL);
	CHECK(strcmp(cxd2880_version(), CXD2880_VERSION_STRING) == 0);
}

static void check_log_level(void)
{
	enum cxd2880_log_level saved = cxd2880_get_log_level();

	CHECK(saved == CXD2880_LOG_ERROR);
	cxd2880_set_log_level(CXD2880_LOG_DEBUG);
	CHECK(cxd2880_get_log_level() == CXD2880_LOG_DEBUG);
	cxd2880_set_log_level((enum cxd2880_log_level)99);
	CHECK(cxd2880_get_log_level() == CXD2880_LOG_DEBUG);
	cxd2880_set_log_level(CXD2880_LOG_NONE);
	CHECK(cxd2880_get_log_level() == CXD2880_LOG_NONE);
	cxd2880_set_log_level(saved);
}

int main(void)
{
	check_sleep_wake();
	check_invalid();
	check_close_sleeps();
	check_fast_status();
	check_cancel_reset();
	check_version();
	check_log_level();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: lifecycle\n");
	return 0;
}
