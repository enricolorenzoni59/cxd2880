// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_iqcap.c - I/Q sample capture from the DMD monitor.
 *
 * This ports the kernel debugfs iqcap file. The demodulator returns two fresh
 * 12-bit two's complement samples (I then Q) from DMD bank 0x1b, registers
 * 0x45-0x48 on every read. The kernel vmalloc buffer and ktime timestamps
 * become a bounded heap buffer and CLOCK_MONOTONIC nanoseconds here; no
 * kernel API reaches the portable core.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cxd2880_iqcap.h"
#include "cxd2880_priv.h"

struct cxd2880_iqcap {
	uint8_t *buf;
	size_t bytes;
	size_t offset;
	uint32_t requested;
	uint32_t captured;
	int cancelled;
};

/* ------------------------------------------------------------------ */
/* Pure helpers                                                        */
/* ------------------------------------------------------------------ */

int cxd2880_iqcap_parse_samples(const char *text, uint32_t *samples)
{
	char *end;
	unsigned long value;

	if (!text || !samples || !*text || text[0] == '-')
		return -EINVAL;

	errno = 0;
	value = strtoul(text, &end, 0);
	if (errno || end == text || *end)
		return -EINVAL;
	if (value == 0 || value > CXD2880_IQCAP_MAX_SAMPLES)
		return -EINVAL;

	*samples = (uint32_t)value;
	return 0;
}

int16_t cxd2880_iqcap_s12(uint8_t hi, uint8_t lo)
{
	unsigned int raw = ((unsigned int)(hi & 0x0f) << 8) | lo;

	if (raw & 0x800)
		raw |= ~0xfffu;
	return (int16_t)(int)raw;
}

void cxd2880_iqcap_decode(struct cxd2880_iqcap_record *rec, uint32_t t_ns,
			  const uint8_t data[CXD2880_IQCAP_MON_LEN])
{
	if (!rec || !data)
		return;

	rec->t_ns = t_ns;
	rec->i = cxd2880_iqcap_s12(data[0], data[1]);
	rec->q = cxd2880_iqcap_s12(data[2], data[3]);
}

void cxd2880_iqcap_encode(uint8_t out[CXD2880_IQCAP_RECORD_SIZE],
			  const struct cxd2880_iqcap_record *rec)
{
	uint16_t i, q;

	if (!out || !rec)
		return;

	i = (uint16_t)rec->i;
	q = (uint16_t)rec->q;

	out[0] = (uint8_t)rec->t_ns;
	out[1] = (uint8_t)(rec->t_ns >> 8);
	out[2] = (uint8_t)(rec->t_ns >> 16);
	out[3] = (uint8_t)(rec->t_ns >> 24);
	out[4] = (uint8_t)i;
	out[5] = (uint8_t)(i >> 8);
	out[6] = (uint8_t)q;
	out[7] = (uint8_t)(q >> 8);
}

int cxd2880_iqcap_format_json(char *buf, size_t len,
			      const struct cxd2880_iqcap_summary *summary)
{
	int n;

	if (!buf || !summary)
		return -EINVAL;

	n = snprintf(buf, len,
		     "{\"requested\":%u,\"captured\":%u,\"bytes\":%llu,"
		     "\"cancelled\":%s}\n",
		     summary->requested, summary->captured,
		     (unsigned long long)summary->bytes,
		     summary->cancelled ? "true" : "false");
	if (n < 0)
		return -EINVAL;
	if ((size_t)n >= len)
		return -ENOSPC;

	return 0;
}

/* ------------------------------------------------------------------ */
/* Device access                                                       */
/* ------------------------------------------------------------------ */

static uint64_t monotonic_ns(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int cxd2880_iqcap_start(struct cxd2880_dev *dev, uint32_t samples,
			struct cxd2880_iqcap **cap)
{
	struct cxd2880_iqcap *c;
	uint64_t t0;
	unsigned int i;
	int ret = 0;

	if (!dev || !cap || samples == 0 ||
	    samples > CXD2880_IQCAP_MAX_SAMPLES)
		return -EINVAL;
	*cap = NULL;

	c = calloc(1, sizeof(*c));
	if (!c)
		return -ENOMEM;

	c->buf = malloc((size_t)samples * CXD2880_IQCAP_RECORD_SIZE);
	if (!c->buf) {
		free(c);
		return -ENOMEM;
	}

	c->requested = samples;
	dev->iqcap_cancel = 0;
	t0 = monotonic_ns();

	while (c->captured < samples) {
		if (dev->iqcap_cancel) {
			c->cancelled = 1;
			ret = -ECANCELED;
			break;
		}

		/* A failed bank select must abort before the sample reads:
		 * they would otherwise capture another bank. */
		ret = dev->io.write_reg(&dev->io, CXD2880_IO_TGT_DMD, 0x00,
					CXD2880_IQCAP_DMD_BANK);
		if (ret)
			break;

		for (i = 0; i < CXD2880_IQCAP_CHUNK && c->captured < samples;
		     i++) {
			struct cxd2880_iqcap_record rec;
			uint8_t data[CXD2880_IQCAP_MON_LEN];
			uint64_t now;

			if (dev->iqcap_cancel) {
				c->cancelled = 1;
				ret = -ECANCELED;
				break;
			}

			ret = dev->io.read_regs(&dev->io, CXD2880_IO_TGT_DMD,
						CXD2880_IQCAP_MON_ADDR, data,
						sizeof(data));
			if (ret)
				break;

			now = monotonic_ns();
			cxd2880_iqcap_decode(&rec,
					     (uint32_t)(now >= t0 ? now - t0 : 0),
					     data);
			cxd2880_iqcap_encode(c->buf +
					     (size_t)c->captured *
					     CXD2880_IQCAP_RECORD_SIZE, &rec);
			c->captured++;
		}

		if (ret)
			break;
	}

	c->bytes = (size_t)c->captured * CXD2880_IQCAP_RECORD_SIZE;
	*cap = c;
	return ret;
}

ssize_t cxd2880_iqcap_read(struct cxd2880_iqcap *cap, void *buf, size_t len)
{
	size_t avail, take;

	if (!cap || !buf)
		return -EINVAL;
	if (cap->offset >= cap->bytes)
		return 0;

	avail = cap->bytes - cap->offset;
	take = len < avail ? len : avail;
	memcpy(buf, cap->buf + cap->offset, take);
	cap->offset += take;

	return (ssize_t)take;
}

int cxd2880_iqcap_stop(struct cxd2880_iqcap *cap,
		       struct cxd2880_iqcap_summary *summary)
{
	if (!cap)
		return -EINVAL;

	if (summary) {
		summary->requested = cap->requested;
		summary->captured = cap->captured;
		summary->bytes = cap->bytes;
		summary->cancelled = cap->cancelled;
	}

	return 0;
}

void cxd2880_iqcap_cancel(struct cxd2880_dev *dev)
{
	if (dev)
		dev->iqcap_cancel = 1;
}

void cxd2880_iqcap_free(struct cxd2880_iqcap *cap)
{
	if (!cap)
		return;
	free(cap->buf);
	free(cap);
}
