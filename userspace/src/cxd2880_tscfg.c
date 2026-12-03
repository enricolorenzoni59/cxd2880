// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_tscfg.c - TS output and PID filter configuration.
 *
 * The register-level writes go through the kernel tuner core, so this module
 * only validates the knobs, sequences them and provides read-back plus the
 * pure parsers/formatters used by the CLI and its host tests.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"
#include "cxd2880_tscfg.h"
#include "cxd2880_tnrdmd.h"

int cxd2880_tscfg_parse_u32(const char *text, uint32_t min, uint32_t max,
			    uint32_t *out)
{
	char *end;
	unsigned long value;

	if (!text || !*text || !out)
		return -EINVAL;

	errno = 0;
	value = strtoul(text, &end, 0);
	if (errno || end == text || *end != '\0')
		return -EINVAL;
	if (value < min || value > max)
		return -ERANGE;

	*out = (uint32_t)value;
	return 0;
}

int cxd2880_tscfg_parse_pid(const char *text, uint16_t *pid)
{
	uint32_t value;
	int ret;

	ret = cxd2880_tscfg_parse_u32(text, 0, 0x1fff, &value);
	if (ret)
		return ret;
	*pid = (uint16_t)value;
	return 0;
}

int cxd2880_tscfg_parse_clock(const char *text,
			      enum cxd2880_ts_clock_mode *mode)
{
	uint32_t value;
	int ret;

	if (!text || !mode)
		return -EINVAL;

	if (!strcasecmp(text, "full")) {
		*mode = CXD2880_TS_CLOCK_FULL;
		return 0;
	}
	if (!strcasecmp(text, "half")) {
		*mode = CXD2880_TS_CLOCK_HALF;
		return 0;
	}

	ret = cxd2880_tscfg_parse_u32(text, 0, 0xffffffffU, &value);
	if (ret)
		return -EINVAL;

	switch (value) {
	case 0:
	case CXD2880_TS_CLOCK_FULL_HZ:
		*mode = CXD2880_TS_CLOCK_FULL;
		return 0;
	case 1:
	case CXD2880_TS_CLOCK_HALF_HZ:
		*mode = CXD2880_TS_CLOCK_HALF;
		return 0;
	default:
		return -EINVAL;
	}
}

static int ts_read_regs(struct cxd2880_dev *dev, enum cxd2880_io_tgt tgt,
			uint8_t bank, uint8_t address, uint8_t *buf, size_t len)
{
	int ret;

	ret = dev->io.write_reg(&dev->io, tgt, 0x00, bank);
	if (ret)
		return ret;
	return dev->io.read_regs(&dev->io, tgt, address, buf, (u32)len);
}

int cxd2880_ts_config_get(struct cxd2880_dev *dev,
			  struct cxd2880_ts_config *cfg)
{
	uint8_t pin[3], pwm[3], buf[6], intr[2], gap = 0;
	int ret;

	if (!dev || !cfg)
		return -EINVAL;

	memset(cfg, 0, sizeof(*cfg));

	ret = ts_read_regs(dev, CXD2880_IO_TGT_SYS, 0x00, 0x50, pin,
			   sizeof(pin));
	if (ret)
		return ret;
	ret = ts_read_regs(dev, CXD2880_IO_TGT_SYS, 0x00, 0x48, intr,
			   sizeof(intr));
	if (ret)
		return ret;
	ret = ts_read_regs(dev, CXD2880_IO_TGT_DMD, 0x00, 0x22, pwm,
			   sizeof(pwm));
	if (ret)
		return ret;
	ret = ts_read_regs(dev, CXD2880_IO_TGT_DMD, 0x00, 0x99, buf,
			   sizeof(buf));
	if (ret)
		return ret;
	ret = ts_read_regs(dev, CXD2880_IO_TGT_DMD, 0x00, 0xd6, &gap, 1);
	if (ret)
		return ret;

	cfg->pin_current = pin[1] & 0x3f;
	cfg->pin_pullup_manual = !!(pin[0] & 0x80);
	cfg->pin_pullup = pin[0] & 0x3f;
	cfg->pin_output_enable = !!(pin[0] & 0x80);
	cfg->pin_high = (pin[2] & 0x1f) != 0;

	cfg->clock_mode = (enum cxd2880_ts_clock_mode)dev->tnr.srl_ts_clk_frq;
	cfg->byte_clock_manual = dev->tnr.ts_byte_clk_manual_setting;

	cfg->packet_gap = gap & 0x07;
	cfg->backwards_compatible = dev->tnr.is_ts_backwards_compatible_mode;

	cfg->pwm = ((unsigned int)(pwm[1] & 0x1f) << 8) | pwm[2];
	cfg->interrupt = (uint16_t)(((uint16_t)intr[0] << 8) | intr[1]);

	cfg->buf_almost_empty = ((unsigned int)(buf[0] & 0x07) << 8) | buf[1];
	cfg->buf_almost_full = ((unsigned int)(buf[2] & 0x07) << 8) | buf[3];
	cfg->buf_read_ready = ((unsigned int)(buf[4] & 0x07) << 8) | buf[5];

	ret = cxd2880_get_pid_filter(dev, &cfg->pid_filter);
	if (ret)
		return ret;

	cfg->fields = CXD2880_TS_FIELD_ALL;
	return 0;
}

static int ts_validate(const struct cxd2880_ts_config *cfg)
{
	size_t i;

	if (cfg->fields & ~CXD2880_TS_FIELD_ALL)
		return -EINVAL;
	if (!cfg->fields)
		return -EINVAL;

	if ((cfg->fields & CXD2880_TS_FIELD_PIN_CURRENT) &&
	    cfg->pin_current > 0x3f)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_PIN_PULLUP_MANUAL) &&
	    (cfg->pin_pullup_manual != 0 && cfg->pin_pullup_manual != 1))
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_PIN_PULLUP) &&
	    cfg->pin_pullup > 0x3f)
		return -ERANGE;
	if (cfg->fields & CXD2880_TS_FIELD_PIN_LEVEL) {
		if (cfg->pin_output_enable != 0 && cfg->pin_output_enable != 1)
			return -ERANGE;
		if (cfg->pin_high != 0 && cfg->pin_high != 1)
			return -ERANGE;
	}
	if ((cfg->fields & CXD2880_TS_FIELD_CLOCK_MODE) &&
	    cfg->clock_mode != CXD2880_TS_CLOCK_FULL &&
	    cfg->clock_mode != CXD2880_TS_CLOCK_HALF)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_BYTE_CLOCK) &&
	    cfg->byte_clock_manual > 0xff)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_PACKET_GAP) &&
	    cfg->packet_gap > 7)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_BACKWARDS_COMPATIBLE) &&
	    cfg->backwards_compatible != 0 && cfg->backwards_compatible != 1)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_PWM) && cfg->pwm > 0x1000)
		return -ERANGE;
	/* An interrupt mask is a uint16_t, so it cannot be out of range. */
	if ((cfg->fields & CXD2880_TS_FIELD_BUF_ALMOST_EMPTY) &&
	    cfg->buf_almost_empty > 0x7ff)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_BUF_ALMOST_FULL) &&
	    cfg->buf_almost_full > 0x7ff)
		return -ERANGE;
	if ((cfg->fields & CXD2880_TS_FIELD_BUF_READ_READY) &&
	    cfg->buf_read_ready > 0x7ff)
		return -ERANGE;

	if (cfg->fields & CXD2880_TS_FIELD_PID_FILTER) {
		if (cfg->pid_filter.count > CXD2880_TS_PID_SLOTS)
			return -E2BIG;
		for (i = 0; i < cfg->pid_filter.count; i++) {
			if (cfg->pid_filter.pid[i].pid > 0x1fff)
				return -ERANGE;
		}
	}

	return 0;
}

int cxd2880_ts_config_set(struct cxd2880_dev *dev,
			  const struct cxd2880_ts_config *cfg)
{
	int ret;

	if (!dev || !cfg)
		return -EINVAL;

	ret = ts_validate(cfg);
	if (ret)
		return ret;

	if (cfg->fields & CXD2880_TS_FIELD_PIN_CURRENT) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TSPIN_CURRENT,
					     (int)cfg->pin_current);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PIN_PULLUP_MANUAL) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TSPIN_PULLUP_MANUAL,
					     cfg->pin_pullup_manual);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PIN_PULLUP) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TSPIN_PULLUP,
					     (int)cfg->pin_pullup);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_CLOCK_MODE) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TSCLK_FREQ,
					     (int)cfg->clock_mode);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_BYTE_CLOCK) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TSBYTECLK_MANUAL,
					     (int)cfg->byte_clock_manual);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PACKET_GAP) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TS_PACKET_GAP,
					     (int)cfg->packet_gap);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_BACKWARDS_COMPATIBLE) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TS_BACKWARDS_COMPATIBLE,
					     cfg->backwards_compatible);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PWM) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_PWM_VALUE,
					     (int)cfg->pwm);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_INTERRUPT) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_INTERRUPT,
					     cfg->interrupt);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_BUF_ALMOST_EMPTY) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TS_BUF_ALMOST_EMPTY_THRS,
					     (int)cfg->buf_almost_empty);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_BUF_ALMOST_FULL) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TS_BUF_ALMOST_FULL_THRS,
					     (int)cfg->buf_almost_full);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_BUF_READ_READY) {
		ret = cxd2880_tnrdmd_set_cfg(&dev->tnr,
					     CXD2880_TNRDMD_CFG_TS_BUF_RRDY_THRS,
					     (int)cfg->buf_read_ready);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PIN_LEVEL) {
		ret = cxd2880_tnrdmd_set_ts_pin_high_low(&dev->tnr,
							 (u8)cfg->pin_output_enable,
							 (u8)cfg->pin_high);
		if (ret)
			return ret;
	}
	if (cfg->fields & CXD2880_TS_FIELD_PID_FILTER) {
		if (cfg->pid_filter.count == 0) {
			ret = cxd2880_clear_pid_filter(dev);
		} else {
			uint16_t pids[CXD2880_TS_PID_SLOTS];
			size_t i, n = 0;

			for (i = 0; i < cfg->pid_filter.count; i++) {
				if (cfg->pid_filter.pid[i].enabled)
					pids[n++] = cfg->pid_filter.pid[i].pid;
			}
			if (n == 0)
				ret = cxd2880_clear_pid_filter(dev);
			else
				ret = cxd2880_set_pid_filter(dev, pids, n,
							     cfg->pid_filter.negative);
		}
		if (ret)
			return ret;
	}

	return 0;
}

struct ts_out {
	char *buf;
	size_t len;
	size_t used;
	int error;
};

static void ts_emit(struct ts_out *out, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (out->error)
		return;

	va_start(ap, fmt);
	n = vsnprintf(out->buf + out->used, out->len - out->used, fmt, ap);
	va_end(ap);
	if (n < 0) {
		out->error = -EINVAL;
		return;
	}
	if ((size_t)n >= out->len - out->used) {
		out->error = -ENOSPC;
		return;
	}
	out->used += (size_t)n;
}

static const char *ts_clock_name(enum cxd2880_ts_clock_mode mode)
{
	return mode == CXD2880_TS_CLOCK_HALF ? "half" : "full";
}

static unsigned int ts_clock_hz(enum cxd2880_ts_clock_mode mode)
{
	return mode == CXD2880_TS_CLOCK_HALF ? CXD2880_TS_CLOCK_HALF_HZ :
					      CXD2880_TS_CLOCK_FULL_HZ;
}

int cxd2880_tscfg_format_table(const struct cxd2880_ts_config *cfg,
			       char *buf, size_t len)
{
	struct ts_out out = { buf, len, 0, 0 };
	size_t i;

	if (!cfg || !buf || len == 0)
		return -EINVAL;

	ts_emit(&out, "pin_current             0x%02x (%u)\n",
		cfg->pin_current, cfg->pin_current);
	ts_emit(&out, "pin_pullup_manual       %d\n",
		cfg->pin_pullup_manual);
	ts_emit(&out, "pin_pullup              0x%02x (%u)\n",
		cfg->pin_pullup, cfg->pin_pullup);
	if (cfg->pin_output_enable)
		ts_emit(&out, "pin_level               enabled %s\n",
			cfg->pin_high ? "high" : "low");
	else
		ts_emit(&out, "pin_level               disabled\n");
	ts_emit(&out, "ts_clock_mode           %s (%u Hz)\n",
		ts_clock_name(cfg->clock_mode), ts_clock_hz(cfg->clock_mode));
	ts_emit(&out, "byte_clock_manual       %u\n", cfg->byte_clock_manual);
	ts_emit(&out, "packet_gap              %u\n", cfg->packet_gap);
	ts_emit(&out, "backwards_compatible    %d\n",
		cfg->backwards_compatible);
	ts_emit(&out, "pwm                     0x%04x (%u)\n",
		cfg->pwm, cfg->pwm);
	ts_emit(&out, "interrupt               0x%04x\n", cfg->interrupt);
	ts_emit(&out, "buf_almost_empty        %u\n", cfg->buf_almost_empty);
	ts_emit(&out, "buf_almost_full         %u\n", cfg->buf_almost_full);
	ts_emit(&out, "buf_read_ready          %u\n", cfg->buf_read_ready);
	ts_emit(&out, "pid_filter              negative=%d count=%zu\n",
		cfg->pid_filter.negative ? 1 : 0, cfg->pid_filter.count);

	for (i = 0; i < cfg->pid_filter.count && i < CXD2880_TS_PID_SLOTS; i++)
		ts_emit(&out, "pid[%zu]                 0x%04x\n", i,
			cfg->pid_filter.pid[i].pid);

	return out.error;
}

int cxd2880_tscfg_format_json(const struct cxd2880_ts_config *cfg,
			      char *buf, size_t len)
{
	struct ts_out out = { buf, len, 0, 0 };
	size_t i;

	if (!cfg || !buf || len == 0)
		return -EINVAL;

	ts_emit(&out,
		"{\"pin_current\":%u,\"pin_pullup_manual\":%s,"
		"\"pin_pullup\":%u,\"pin_output_enable\":%s,\"pin_high\":%s,",
		cfg->pin_current, cfg->pin_pullup_manual ? "true" : "false",
		cfg->pin_pullup, cfg->pin_output_enable ? "true" : "false",
		cfg->pin_high ? "true" : "false");
	ts_emit(&out,
		"\"clock_mode\":\"%s\",\"clock_hz\":%u,"
		"\"byte_clock_manual\":%u,\"packet_gap\":%u,"
		"\"backwards_compatible\":%s,",
		ts_clock_name(cfg->clock_mode), ts_clock_hz(cfg->clock_mode),
		cfg->byte_clock_manual, cfg->packet_gap,
		cfg->backwards_compatible ? "true" : "false");
	ts_emit(&out,
		"\"pwm\":%u,\"interrupt\":\"0x%04x\","
		"\"buf_almost_empty\":%u,\"buf_almost_full\":%u,"
		"\"buf_read_ready\":%u,",
		cfg->pwm, cfg->interrupt, cfg->buf_almost_empty,
		cfg->buf_almost_full, cfg->buf_read_ready);
	ts_emit(&out, "\"pid_filter\":{\"negative\":%s,\"count\":%zu,\"pids\":[",
		cfg->pid_filter.negative ? "true" : "false",
		cfg->pid_filter.count);
	for (i = 0; i < cfg->pid_filter.count && i < CXD2880_TS_PID_SLOTS; i++)
		ts_emit(&out, "%s\"0x%04x\"", i ? "," : "",
			cfg->pid_filter.pid[i].pid);
	ts_emit(&out, "]}}\n");

	return out.error;
}
