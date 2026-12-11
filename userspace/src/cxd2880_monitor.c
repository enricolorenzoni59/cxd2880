// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_monitor.c - the kernel fork's debugfs status for a userspace tuner.
 *
 * The kernel driver published its monitors in debugfs as key=value text,
 * and Tvheadend's CXD2880 poller and dvb_monitor were written against that
 * file. A tuner driven by this library has no debugfs, so the same text is
 * built here from the same registers. Field names, units and the rule that
 * the channel monitors are only printed with TS lock follow the kernel
 * code (cxd2880_dbg_status_show in the monorepo's cxd2880-kmod), where the
 * meaning of each undocumented register is written down.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_dbg_status.h"
#include "cxd2880_priv.h"
#include "cxd2880_tnrdmd_mon.h"
#include "cxd2880_tnrdmd_dvbt_mon.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"

#define MON_STATUS_VERSION 1

struct mon_buf {
	char *buf;
	size_t len;
	size_t used;
	int overflow;
};

static void mon_printf(struct mon_buf *m, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (m->overflow)
		return;
	va_start(ap, fmt);
	n = vsnprintf(m->buf + m->used, m->len - m->used, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= m->len - m->used) {
		m->overflow = 1;
		return;
	}
	m->used += (size_t)n;
}

/* A field is printed only when its read succeeded. */
static void mon_int(struct mon_buf *m, const char *key, int ret, long value)
{
	if (!ret)
		mon_printf(m, "%s=%ld\n", key, value);
}

static int mon_read(struct cxd2880_dev *dev, u8 bank, u8 addr, u8 *data,
		    u32 len)
{
	int ret;

	ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_DMD, 0x00, bank);
	if (ret)
		return ret;
	return dev->io.read_regs(&dev->io, CXD2880_IO_TGT_DMD, addr, data, len);
}

static int mon_read_word(struct cxd2880_dev *dev, u8 bank, u8 addr, u16 *val)
{
	u8 data[2];
	int ret;

	ret = mon_read(dev, bank, addr, data, 2);
	if (!ret)
		*val = (u16)((data[0] << 8) | data[1]);
	return ret;
}

/* Sign-extend the low @bits of @word. */
static int mon_signed(unsigned int word, unsigned int bits)
{
	unsigned int mask = (1u << bits) - 1;
	unsigned int val = word & mask;

	return val & (1u << (bits - 1)) ? (int)val - (int)(1u << bits) : (int)val;
}

/* DVB-T echo and channel monitors (kernel: dbg_status_channel). */
static void mon_channel_dvbt(struct cxd2880_dev *dev, struct mon_buf *m)
{
	u16 word = 0;
	u8 byte = 0;
	int ret, val;

	ret = mon_read_word(dev, 0x12, 0x63, &word);
	mon_int(m, "echo_delay_raw", ret, word);
	val = word & 0x3fff;
	mon_int(m, "echo_present", ret, val != 0x1fff);
	mon_int(m, "echo_delay_samples", ret || val == 0x1fff, mon_signed(val, 14));
	ret = mon_read_word(dev, 0x10, 0x49, &word);
	mon_int(m, "echo_spread_samples", ret, word);
	ret = mon_read_word(dev, 0x15, 0xd0, &word);
	mon_int(m, "echo_level_raw", ret, word);
	ret = mon_read_word(dev, 0x10, 0x50, &word);
	mon_int(m, "cfo_int_carriers", ret, mon_signed(word, 11));
	ret = mon_read(dev, 0x10, 0xe9, &byte, 1);
	mon_int(m, "timing_err_raw", ret, (signed char)byte);
	ret = mon_read_word(dev, 0x14, 0x3e, &word);
	mon_int(m, "chan_var_raw", ret, mon_signed(word, 15));
}

/* DVB-T2 counterparts (kernel: dbg_status_channel_t2). */
static void mon_channel_dvbt2(struct cxd2880_dev *dev, struct mon_buf *m)
{
	u16 word = 0;
	int ret, val;

	ret = mon_read_word(dev, 0x2b, 0xd8, &word);
	mon_int(m, "echo_delay_raw", ret, word);
	val = word & 0x3fff;
	mon_int(m, "echo_present", ret, val != 0x3fff);
	mon_int(m, "echo_delay_samples", ret || val == 0x3fff, mon_signed(val, 14));
	ret = mon_read_word(dev, 0x2a, 0xd1, &word);
	mon_int(m, "echo_level_raw", ret, word);
}

/* Quality estimators 0x63:0x86/0x89, DVB-T only (kernel: dbg_survey). */
static void mon_survey(struct cxd2880_dev *dev, struct mon_buf *m)
{
	u8 data[2] = { 0 };
	int ret;

	ret = mon_read(dev, 0x63, 0x86, data, 2);
	mon_int(m, "err63_86_word", ret, (data[0] << 8) | data[1]);
	ret = mon_read(dev, 0x63, 0x89, data, 2);
	mon_int(m, "err63_89_word", ret, (data[0] << 8) | data[1]);
}

/* Exposed to the tests: everything after the demodulator lock check. */
void cxd2880_monitor_channel(struct cxd2880_dev *dev, int sys, int locked,
			     int full, char *buf, size_t len, size_t *used);

void cxd2880_monitor_channel(struct cxd2880_dev *dev, int sys, int locked,
			     int full, char *buf, size_t len, size_t *used)
{
	struct mon_buf m = { buf, len, *used, 0 };
	u8 byte = 0;
	int ret;

	/*
	 * Channel state (DVB-T; reads 0 in DVB-T2): about 40 with a clean
	 * signal, 48 below about 28 dB of SNR. The kernel prints it whenever
	 * the demodulator is active.
	 */
	ret = mon_read(dev, 0x14, 0x58, &byte, 1);
	mon_int(&m, "chan_state", ret, byte);
	if (full && sys == CXD2880_DTV_SYS_DVBT)
		mon_survey(dev, &m);
	if (full && locked) {
		if (sys == CXD2880_DTV_SYS_DVBT)
			mon_channel_dvbt(dev, &m);
		else if (sys == CXD2880_DTV_SYS_DVBT2)
			mon_channel_dvbt2(dev, &m);
	}
	if (!m.overflow)
		*used = m.used;
	else
		*used = len;
}

int cxd2880_read_monitor_text(struct cxd2880_dev *dev, int full, char *buf,
			      size_t len)
{
	struct cxd2880_tnrdmd *t;
	struct mon_buf m;
	u8 sync = 0, ts_lock = 0, unlock = 0;
	u16 cpu = 0;
	int ret, val = 0, locked = 0;

	if (!dev || !buf || len == 0)
		return -EINVAL;
	t = &dev->tnr;
	m = (struct mon_buf){ buf, len, 0, 0 };
	buf[0] = '\0';

	mon_printf(&m, "status_version=%d\n", MON_STATUS_VERSION);
	mon_printf(&m, "state=%d\nsys=%d\nfreq_khz=%u\nbw_mhz=%u\n",
		   (int)t->state, (int)t->sys, dev->freq_hz / 1000,
		   dev->bw_hz / 1000000);
	/* Like the kernel driver: no monitor reads between the tune phases. */
	if (dev->settling)
		mon_printf(&m, "tuning=1\n");
	else if (t->state == CXD2880_TNRDMD_STATE_ACTIVE) {
		ret = cxd2880_tnrdmd_mon_internal_cpu_status(t, &cpu);
		mon_int(&m, "cpu_status", ret, cpu);
		ret = cxd2880_tnrdmd_mon_rf_lvl(t, &val);
		mon_int(&m, "rf_level_mdbm", ret, val);

		if (t->sys == CXD2880_DTV_SYS_DVBT)
			ret = cxd2880_tnrdmd_dvbt_mon_sync_stat(t, &sync,
							       &ts_lock,
							       &unlock);
		else if (t->sys == CXD2880_DTV_SYS_DVBT2)
			ret = cxd2880_tnrdmd_dvbt2_mon_sync_stat(t, &sync,
								&ts_lock,
								&unlock);
		else
			ret = -EINVAL;
		/*
		 * -EAGAIN means the demodulator has not settled: the three
		 * fields are still the current reading, so print them. The
		 * kernel normalises the result the same way.
		 */
		ret = cxd2880_dbg_status_ret(ret);
		mon_int(&m, "sync_state", ret, sync);
		mon_int(&m, "ts_lock", ret, ts_lock);
		mon_int(&m, "unlock_detected", ret, unlock);
		locked = !ret && ts_lock;

		if (locked) {
			if (t->sys == CXD2880_DTV_SYS_DVBT)
				ret = cxd2880_tnrdmd_dvbt_mon_snr(t, &val);
			else
				ret = cxd2880_tnrdmd_dvbt2_mon_snr(t, &val);
			mon_int(&m, "snr_mdb", ret, val);
		}
		if (!m.overflow)
			cxd2880_monitor_channel(dev, t->sys, locked, full, buf,
						len, &m.used);
		if (m.used >= len)
			m.overflow = 1;
	}
	if (m.overflow) {
		buf[len - 1] = '\0';
		return -ENOSPC;
	}
	return (int)m.used;
}
