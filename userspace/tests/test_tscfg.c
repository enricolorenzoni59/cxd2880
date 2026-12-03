// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the TS output and PID filter configuration.
 *
 * The register transport is a small in-memory model: every write is kept and
 * read back, so cxd2880_ts_config_get() is exercised through the same path it
 * uses on a real tuner.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_io.h"
#include "cxd2880_priv.h"
#include "cxd2880_tscfg.h"
#include "cxd2880_tnrdmd.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define TGT_COUNT 2

static u8 fake_mem[TGT_COUNT][256][256];
static int fake_bank[TGT_COUNT];
static int fake_writes;

static int tgt_index(enum cxd2880_io_tgt tgt)
{
	return tgt == CXD2880_IO_TGT_DMD ? 1 : 0;
}

static void fake_reset(void)
{
	memset(fake_mem, 0, sizeof(fake_mem));
	memset(fake_bank, 0, sizeof(fake_bank));
	fake_writes = 0;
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
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	int t = tgt_index(tgt);
	u32 i;

	(void)io;
	for (i = 0; i < size; i++)
		fake_mem[t][fake_bank[t]][(u8)(sub + i)] = data[i];
	fake_writes++;
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	int t = tgt_index(tgt);

	(void)io;
	if (sub == 0x00)
		fake_bank[t] = data;
	else
		fake_mem[t][fake_bank[t]][sub] = data;
	fake_writes++;
	return 0;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->io.read_regs = fake_read_regs;
	dev->io.write_regs = fake_write_regs;
	dev->io.write_reg = fake_write_reg;
	dev->tnr.io = &dev->io;
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = CXD2880_TNRDMD_STATE_SLEEP;
}

static void check_parsers(void)
{
	uint32_t value = 0;
	uint16_t pid = 0;
	enum cxd2880_ts_clock_mode clock;

	CHECK(cxd2880_tscfg_parse_u32("0x10", 0, 0x20, &value) == 0);
	CHECK(value == 16);
	CHECK(cxd2880_tscfg_parse_u32("32", 0, 0x20, &value) == 0);
	CHECK(value == 32);
	CHECK(cxd2880_tscfg_parse_u32("33", 0, 0x20, &value) == -ERANGE);
	CHECK(cxd2880_tscfg_parse_u32("", 0, 0x20, &value) == -EINVAL);
	CHECK(cxd2880_tscfg_parse_u32("nope", 0, 0x20, &value) == -EINVAL);

	CHECK(cxd2880_tscfg_parse_pid("0x1fff", &pid) == 0);
	CHECK(pid == 0x1fff);
	CHECK(cxd2880_tscfg_parse_pid("0x2000", &pid) == -ERANGE);
	CHECK(cxd2880_tscfg_parse_pid("-1", &pid) == -ERANGE);

	CHECK(cxd2880_tscfg_parse_clock("full", &clock) == 0);
	CHECK(clock == CXD2880_TS_CLOCK_FULL);
	CHECK(cxd2880_tscfg_parse_clock("HALF", &clock) == 0);
	CHECK(clock == CXD2880_TS_CLOCK_HALF);
	CHECK(cxd2880_tscfg_parse_clock("27000000", &clock) == 0);
	CHECK(clock == CXD2880_TS_CLOCK_FULL);
	CHECK(cxd2880_tscfg_parse_clock("13500000", &clock) == 0);
	CHECK(clock == CXD2880_TS_CLOCK_HALF);
	CHECK(cxd2880_tscfg_parse_clock("1", &clock) == 0);
	CHECK(clock == CXD2880_TS_CLOCK_HALF);
	CHECK(cxd2880_tscfg_parse_clock("123", &clock) == -EINVAL);
}

static void fill_config(struct cxd2880_ts_config *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->fields = CXD2880_TS_FIELD_ALL;
	cfg->pin_current = 0x12;
	cfg->pin_pullup_manual = 1;
	cfg->pin_pullup = 0x15;
	cfg->pin_output_enable = 1;
	cfg->pin_high = 1;
	cfg->clock_mode = CXD2880_TS_CLOCK_HALF;
	cfg->byte_clock_manual = 0x42;
	cfg->packet_gap = 5;
	cfg->backwards_compatible = 1;
	cfg->pwm = 0x123;
	cfg->interrupt = 0xabcd;
	cfg->buf_almost_empty = 0x101;
	cfg->buf_almost_full = 0x202;
	cfg->buf_read_ready = 0x303;
	cfg->pid_filter.negative = 1;
	cfg->pid_filter.count = 2;
	cfg->pid_filter.pid[0].pid = 0x0000;
	cfg->pid_filter.pid[0].enabled = 1;
	cfg->pid_filter.pid[1].pid = 0x0010;
	cfg->pid_filter.pid[1].enabled = 1;
}

static void check_formatters(void)
{
	struct cxd2880_ts_config cfg;
	char buf[2048];

	fill_config(&cfg);
	CHECK(cxd2880_tscfg_format_table(&cfg, buf, sizeof(buf)) == 0);
	CHECK(strstr(buf, "pin_current") != NULL);
	CHECK(strstr(buf, "0x12") != NULL);
	CHECK(strstr(buf, "ts_clock_mode") != NULL);
	CHECK(strstr(buf, "half") != NULL);
	CHECK(strstr(buf, "pid[0]") != NULL);
	CHECK(strstr(buf, "0x0010") != NULL);

	CHECK(cxd2880_tscfg_format_json(&cfg, buf, sizeof(buf)) == 0);
	CHECK(strstr(buf, "\"pin_current\":18") != NULL);
	CHECK(strstr(buf, "\"clock_mode\":\"half\"") != NULL);
	CHECK(strstr(buf, "\"negative\":true") != NULL);
	CHECK(strstr(buf, "\"0x0010\"") != NULL);

	CHECK(cxd2880_tscfg_format_json(&cfg, buf, 8) == -ENOSPC);
	CHECK(cxd2880_tscfg_format_table(NULL, buf, sizeof(buf)) == -EINVAL);
}

static void check_set_get(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_config cfg, got;

	fake_reset();
	init_dev(&dev);
	fill_config(&cfg);
	/* The parallel pin level is not available over SPI. */
	cfg.fields &= ~CXD2880_TS_FIELD_PIN_LEVEL;
	cfg.pin_output_enable = 0;
	cfg.pin_high = 0;

	CHECK(cxd2880_ts_config_set(&dev, &cfg) == 0);
	CHECK(cxd2880_ts_config_get(&dev, &got) == 0);

	CHECK(got.pin_current == 0x12);
	CHECK(got.pin_pullup_manual == 1);
	CHECK(got.pin_pullup == 0x15);
	CHECK(got.clock_mode == CXD2880_TS_CLOCK_HALF);
	CHECK(got.byte_clock_manual == 0x42);
	CHECK(got.packet_gap == 5);
	CHECK(got.backwards_compatible == 1);
	CHECK(got.pwm == 0x123);
	CHECK(got.interrupt == 0xabcd);
	CHECK(got.buf_almost_empty == 0x101);
	CHECK(got.buf_almost_full == 0x202);
	CHECK(got.buf_read_ready == 0x303);
	CHECK(got.pid_filter.negative == 1);
	CHECK(got.pid_filter.count == 2);
	CHECK(got.pid_filter.pid[0].pid == 0x0000);
	CHECK(got.pid_filter.pid[1].pid == 0x0010);
	CHECK(got.fields == CXD2880_TS_FIELD_ALL);
}

static void check_invalid(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_config cfg;
	int before;

	fake_reset();
	init_dev(&dev);

	memset(&cfg, 0, sizeof(cfg));
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -EINVAL);
	cfg.fields = 1u << 31;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -EINVAL);

	before = fake_writes;
	memset(&cfg, 0, sizeof(cfg));
	cfg.fields = CXD2880_TS_FIELD_PIN_CURRENT;
	cfg.pin_current = 0x40;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -ERANGE);

	cfg.fields = CXD2880_TS_FIELD_PWM;
	cfg.pwm = 0x1001;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -ERANGE);

	cfg.fields = CXD2880_TS_FIELD_PID_FILTER;
	cfg.pid_filter.count = CXD2880_TS_PID_SLOTS + 1;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -E2BIG);
	CHECK(fake_writes == before);

	CHECK(cxd2880_ts_config_set(NULL, &cfg) == -EINVAL);
	CHECK(cxd2880_ts_config_get(NULL, &cfg) == -EINVAL);
	CHECK(cxd2880_ts_config_get(&dev, NULL) == -EINVAL);
}

static void check_pin_level_unsupported(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_config cfg;

	fake_reset();
	init_dev(&dev);
	memset(&cfg, 0, sizeof(cfg));
	cfg.fields = CXD2880_TS_FIELD_PIN_LEVEL;
	cfg.pin_output_enable = 1;
	cfg.pin_high = 1;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == -ENOTTY);
}

static void check_pid_filter(void)
{
	struct cxd2880_dev dev;
	uint16_t pids[CXD2880_TS_PID_SLOTS + 1];
	struct cxd2880_ts_pid_filter filter;
	struct cxd2880_ts_config cfg;
	size_t i;

	fake_reset();
	init_dev(&dev);

	for (i = 0; i < CXD2880_TS_PID_SLOTS; i++)
		pids[i] = (uint16_t)(0x100 + i);
	pids[CXD2880_TS_PID_SLOTS] = 0x200;

	CHECK(cxd2880_set_pid_filter(&dev, pids, CXD2880_TS_PID_SLOTS, 0) == 0);
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.negative == 0);
	CHECK(filter.count == CXD2880_TS_PID_SLOTS);
	CHECK(filter.pid[0].pid == 0x100);
	CHECK(filter.pid[15].pid == 0x10f);

	/* More than the 16 hardware slots falls back to the host filter. */
	CHECK(cxd2880_set_pid_filter(&dev, pids, CXD2880_TS_PID_SLOTS + 1,
				     0) == 0);
	{
		struct cxd2880_pid_stats st;

		CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
		CHECK(st.filter_active == 1);
		CHECK(st.software == 1);
		CHECK(st.count == CXD2880_TS_PID_SLOTS + 1);
		CHECK(st.pid[0].pid == 0x100);
		CHECK(st.pid[CXD2880_TS_PID_SLOTS].pid == 0x200);
	}
	/* The chip holds pass-all; the read-back shows the null PID. */
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.count == 1);
	CHECK(filter.negative == 1);
	CHECK(filter.pid[0].pid == 0x1fff);

	CHECK(cxd2880_set_pid_filter(&dev, pids, 0, 0) == 0);
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.count == 0);

	/* A shorter list clears the slots the longer list had used. */
	CHECK(cxd2880_set_pid_filter(&dev, pids, 3, 0) == 0);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 1, 1) == 0);
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.count == 1);
	CHECK(filter.pid[0].pid == 0x100);
	CHECK(filter.negative == 1);

	pids[0] = 0x2000;
	CHECK(cxd2880_set_pid_filter(&dev, pids, 1, 0) == -ERANGE);

	CHECK(cxd2880_clear_pid_filter(&dev) == 0);
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.count == 1);
	CHECK(filter.pid[0].pid == 0x1fff);
	CHECK(filter.negative == 1);

	/* Disabled entries in a ts_config filter are not programmed. */
	fake_reset();
	memset(&cfg, 0, sizeof(cfg));
	cfg.fields = CXD2880_TS_FIELD_PID_FILTER;
	cfg.pid_filter.count = 3;
	cfg.pid_filter.pid[0].pid = 0x0100;
	cfg.pid_filter.pid[0].enabled = 1;
	cfg.pid_filter.pid[1].pid = 0x0200;
	cfg.pid_filter.pid[1].enabled = 0;
	cfg.pid_filter.pid[2].pid = 0x0300;
	cfg.pid_filter.pid[2].enabled = 1;
	CHECK(cxd2880_ts_config_set(&dev, &cfg) == 0);
	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.count == 2);
	CHECK(filter.pid[0].pid == 0x0100);
	CHECK(filter.pid[1].pid == 0x0300);
}

int main(void)
{
	check_parsers();
	check_formatters();
	check_set_get();
	check_invalid();
	check_pin_level_unsupported();
	check_pid_filter();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: tscfg\n");
	return 0;
}
