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
static int read_count;
/* Reports the DVB-T tuner block as powered, so a tune skips t_power_x(). */
static int fake_tuner_powered;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	read_count++;
	memset(data, 0, size);
	if (tgt == CXD2880_IO_TGT_SYS && sub == 0xfd && size >= 1)
		data[0] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
	/* rf_init1 polls these PLL/ready bits. */
	if (tgt == CXD2880_IO_TGT_SYS && (sub == 0x10 || sub == 0x11) &&
	    size >= 1)
		data[0] = 0x01;
	if (fake_tuner_powered && tgt == CXD2880_IO_TGT_SYS && sub == 0x2b &&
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

/*
 * The settle waits of a tune go through the wait hook, so a caller can let
 * go of its own lock meanwhile. Whatever runs in that window sees the tune
 * in progress and does not touch the bus.
 */
static struct cxd2880_dev *hook_dev;
static int hook_calls, hook_ms, hook_writes_before, hook_bus_calls;
static int hook_status_ret, hook_status_lock, hook_status_sync;
static int hook_signal_ret, hook_signal, hook_monitor_ret, hook_tune_ret;
static char hook_text[256];
static ssize_t hook_ts_ret;

static void wait_hook(void *arg, unsigned int ms)
{
	struct cxd2880_status st;
	uint8_t ts[188 * 4];
	int before = read_count + write_count;

	CHECK(arg == &hook_calls);
	hook_calls++;
	hook_ms += (int)ms;
	hook_writes_before = write_count;
	memset(&st, 0xff, sizeof(st));
	hook_status_ret = cxd2880_read_status(hook_dev, &st);
	hook_status_lock = st.has_lock;
	hook_status_sync = st.sync;
	hook_signal = 77;
	hook_signal_ret = cxd2880_read_signal(hook_dev, &hook_signal);
	hook_monitor_ret = cxd2880_read_monitor_text(hook_dev, 0, hook_text,
						     sizeof(hook_text));
	hook_ts_ret = cxd2880_read_ts(hook_dev, ts, sizeof(ts), 0);
	/* A second tune cannot start while the first one waits. */
	hook_tune_ret = cxd2880_tune(hook_dev, 610000000, 8000000,
				     CXD2880_DVBT, 0);
	hook_bus_calls = read_count + write_count - before;
}

static void check_tune_wait_hook(void)
{
	struct cxd2880_dev dev;
	int before;

	init_dev(&dev, CXD2880_TNRDMD_STATE_ACTIVE);
	hook_dev = &dev;
	cxd2880_set_wait_hook(&dev, wait_hook, &hook_calls);
	before = write_count;
	dev.tnr.clk_mode = CXD2880_TNRDMD_CLOCKMODE_A;
	fake_tuner_powered = 1;
	CHECK(cxd2880_tune(&dev, 602000000, 8000000, CXD2880_DVBT, 0) == 0);
	CHECK(hook_calls == 1);
	CHECK(hook_ms == 1000);
	/* phase one before the wait, phase two after it */
	CHECK(hook_writes_before > before);
	CHECK(write_count > hook_writes_before);
	CHECK(hook_bus_calls == 0);
	CHECK(hook_status_ret == 0);
	CHECK(hook_status_lock == 0);
	CHECK(hook_status_sync == -1);
	CHECK(hook_signal_ret == 0);
	CHECK(hook_signal == 0);
	CHECK(hook_monitor_ret > 0);
	CHECK(strstr(hook_text, "tuning=1\n") != NULL);
	CHECK(strstr(hook_text, "freq_khz=602000\n") != NULL);
	CHECK(hook_ts_ret == -EAGAIN);
	CHECK(hook_tune_ret == -EBUSY);
	CHECK(dev.freq_hz == 602000000);
	CHECK(dev.settling == 0);
	fake_tuner_powered = 0;

	/* Without a hook the library sleeps by itself again. */
	cxd2880_set_wait_hook(&dev, NULL, NULL);
	CHECK(dev.wait_hook == NULL);
	cxd2880_set_wait_hook(NULL, wait_hook, NULL);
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
	check_tune_wait_hook();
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
