// SPDX-License-Identifier: GPL-2.0
/*
 * Unit tests for the userspace copy of the kernel debugfs monitors. A fake
 * DMD register file with banks stands in for the chip; the values are the
 * readings documented in the kernel driver.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"

void cxd2880_monitor_channel(struct cxd2880_dev *dev, int sys, int locked,
			     int full, char *buf, size_t len, size_t *used);

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

struct fake_regs {
	int bank;
	u8 dmd[256][256];
	int fail_bank;			/* reads in this bank fail, -1 none */
};

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	struct fake_regs *f = io->user;

	if (tgt != CXD2880_IO_TGT_DMD || f->bank < 0)
		return -EIO;
	if (f->bank == f->fail_bank)
		return -EIO;
	memcpy(data, &f->dmd[f->bank][sub], size);
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	struct fake_regs *f = io->user;

	if (tgt == CXD2880_IO_TGT_DMD && sub == 0x00)
		f->bank = data;
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	return 0;
}

static void set_word(struct fake_regs *f, u8 bank, u8 addr, u16 word)
{
	f->dmd[bank][addr] = (u8)(word >> 8);
	f->dmd[bank][addr + 1] = (u8)word;
}

static void setup(struct fake_regs *f, struct cxd2880_io *io,
		  struct cxd2880_dev *dev)
{
	memset(f, 0, sizeof(*f));
	f->bank = -1;
	f->fail_bank = -1;
	memset(io, 0, sizeof(*io));
	io->user = f;
	io->read_regs = fake_read_regs;
	io->write_reg = fake_write_reg;
	io->write_regs = fake_write_regs;
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->io = *io;
	dev->tnr.io = &dev->io;
}

static int has(const char *text, const char *line)
{
	char want[96];

	snprintf(want, sizeof(want), "%s\n", line);
	if (!strncmp(text, want, strlen(want)))
		return 1;
	snprintf(want, sizeof(want), "\n%s\n", line);
	return strstr(text, want) != NULL;
}

static int has_key(const char *text, const char *key)
{
	char want[64];

	snprintf(want, sizeof(want), "%s=", key);
	if (!strncmp(text, want, strlen(want)))
		return 1;
	snprintf(want, sizeof(want), "\n%s=", key);
	return strstr(text, want) != NULL;
}

static void check_dvbt_echo(void)
{
	struct fake_regs f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	char buf[1024];
	size_t used = 0;

	setup(&f, &io, &dev);
	f.dmd[0x14][0x58] = 40;			/* chan_state, clean signal */
	set_word(&f, 0x12, 0x63, 609);		/* the 66.6 us SFN echo */
	set_word(&f, 0x10, 0x49, 611);
	set_word(&f, 0x15, 0xd0, 1301);
	set_word(&f, 0x10, 0x50, 0x7fe);		/* -2 carriers */
	f.dmd[0x10][0xe9] = 0xf5;		/* -11 */
	set_word(&f, 0x14, 0x3e, 32696);		/* -72 */
	set_word(&f, 0x63, 0x86, 1400);
	set_word(&f, 0x63, 0x89, 12800);

	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "chan_state=40"));
	CHECK(has(buf, "echo_present=1"));
	CHECK(has(buf, "echo_delay_samples=609"));
	CHECK(has(buf, "echo_spread_samples=611"));
	CHECK(has(buf, "echo_level_raw=1301"));
	CHECK(has(buf, "cfo_int_carriers=-2"));
	CHECK(has(buf, "timing_err_raw=-11"));
	CHECK(has(buf, "chan_var_raw=-72"));
	CHECK(has(buf, "err63_86_word=1400"));
	CHECK(has(buf, "err63_89_word=12800"));

	/* A negative echo: -457 samples read 0x3e37. */
	set_word(&f, 0x12, 0x63, 0x3e37);
	used = 0;
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "echo_delay_samples=-457"));

	/* 0x1fff is "no echo": present=0 and no delay. */
	set_word(&f, 0x12, 0x63, 0x1fff);
	used = 0;
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "echo_present=0"));
	CHECK(!has_key(buf, "echo_delay_samples"));
}

static void check_unlocked_and_fast(void)
{
	struct fake_regs f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	char buf[1024];
	size_t used = 0;

	setup(&f, &io, &dev);
	f.dmd[0x14][0x58] = 48;
	set_word(&f, 0x12, 0x63, 609);

	/* Without TS lock the echo registers are noise: not printed. */
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 0, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "chan_state=48"));
	CHECK(!has_key(buf, "echo_present"));
	CHECK(has_key(buf, "err63_86_word"));

	/* The fast snapshot has chan_state only. */
	used = 0;
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 1, 0, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "chan_state=48"));
	CHECK(!has_key(buf, "echo_present"));
	CHECK(!has_key(buf, "err63_86_word"));
}

static void check_dvbt2_and_errors(void)
{
	struct fake_regs f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	char buf[1024];
	size_t used = 0;

	setup(&f, &io, &dev);
	set_word(&f, 0x2b, 0xd8, 1656);		/* 181.1 us on ch40 */
	set_word(&f, 0x2a, 0xd1, 3106);
	set_word(&f, 0x12, 0x63, 609);		/* DVB-T bank, must be unused */
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT2, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "echo_delay_samples=1656"));
	CHECK(has(buf, "echo_level_raw=3106"));
	CHECK(!has_key(buf, "echo_spread_samples"));
	CHECK(!has_key(buf, "err63_86_word"));

	set_word(&f, 0x2b, 0xd8, 0x3fff);
	used = 0;
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT2, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has(buf, "echo_present=0"));

	/* A failed read leaves its field out. */
	setup(&f, &io, &dev);
	f.fail_bank = 0x15;
	used = 0;
	cxd2880_monitor_channel(&dev, CXD2880_DTV_SYS_DVBT, 1, 1, buf,
				sizeof(buf), &used);
	buf[used] = '\0';
	CHECK(has_key(buf, "echo_present"));
	CHECK(!has_key(buf, "echo_level_raw"));
}

static void check_text(void)
{
	struct fake_regs f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	char buf[1024], small[16];

	setup(&f, &io, &dev);
	dev.freq_hz = 626000000;
	dev.bw_hz = 8000000;
	/* Not active: the header only, which the consumers need. */
	CHECK(cxd2880_read_monitor_text(&dev, 1, buf, sizeof(buf)) > 0);
	CHECK(!strncmp(buf, "status_version=1\nstate=", 23));
	CHECK(has(buf, "freq_khz=626000"));
	CHECK(has(buf, "bw_mhz=8"));
	CHECK(!has_key(buf, "chan_state"));

	CHECK(cxd2880_read_monitor_text(&dev, 1, small, sizeof(small)) == -ENOSPC);
	CHECK(small[sizeof(small) - 1] == '\0');
	CHECK(cxd2880_read_monitor_text(NULL, 1, buf, sizeof(buf)) == -EINVAL);
	CHECK(cxd2880_read_monitor_text(&dev, 1, NULL, 1) == -EINVAL);
	CHECK(cxd2880_read_monitor_text(&dev, 1, buf, 0) == -EINVAL);
}

static void check_text_eagain(void)
{
	struct fake_regs f;
	struct cxd2880_io io;
	struct cxd2880_dev dev;
	char buf[1024];

	setup(&f, &io, &dev);
	dev.freq_hz = 626000000;
	dev.bw_hz = 8000000;
	dev.tnr.state = CXD2880_TNRDMD_STATE_ACTIVE;
	dev.tnr.sys = CXD2880_DTV_SYS_DVBT;
	/*
	 * A settling demodulator reports sync state 7 and -EAGAIN, but it has
	 * already filled ts_lock and unlock_detected; the kernel prints them.
	 */
	f.dmd[0x0d][0x10] = 0x17;		/* sync 7, unlock 1, no TS lock */
	CHECK(cxd2880_read_monitor_text(&dev, 0, buf, sizeof(buf)) > 0);
	CHECK(has(buf, "sync_state=7"));
	CHECK(has(buf, "ts_lock=0"));
	CHECK(has(buf, "unlock_detected=1"));
}

int main(void)
{
	check_dvbt_echo();
	check_unlocked_and_fast();
	check_dvbt2_and_errors();
	check_text();
	check_text_eagain();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("test_monitor: ok\n");
	return 0;
}
