/* SPDX-License-Identifier: GPL-2.0 */
/*
 * cxd2880_iqcap.h - I/Q capture helpers.
 *
 * The device entry points live in the public header. The parser, decoder and
 * formatter below are pure and shared with the CLI, so they can be tested on
 * a host without a tuner.
 */

#ifndef CXD2880_IQCAP_H
#define CXD2880_IQCAP_H

#include <stddef.h>
#include <stdint.h>

#include "cxd2880.h"

/* Monitor location, matching the kernel debugfs iqcap implementation. */
#define CXD2880_IQCAP_DMD_BANK 0x1b
#define CXD2880_IQCAP_MON_ADDR 0x45
#define CXD2880_IQCAP_MON_LEN 4

/* Samples captured per bank select before the bank is selected again. */
#define CXD2880_IQCAP_CHUNK 256

/*
 * cxd2880_iqcap_parse_samples - parse a sample count.
 *
 * Accepts the usual C bases ("4096", "0x1000") and requires the whole string
 * to be consumed. The range is 1..CXD2880_IQCAP_MAX_SAMPLES.
 *
 * Return: 0, or -EINVAL on a malformed or out-of-range count.
 */
int cxd2880_iqcap_parse_samples(const char *text, uint32_t *samples);

/*
 * cxd2880_iqcap_s12 - decode a 12-bit two's complement sample.
 *
 * @hi: first byte; only its low nibble belongs to the sample.
 * @lo: second byte.
 */
int16_t cxd2880_iqcap_s12(uint8_t hi, uint8_t lo);

/*
 * cxd2880_iqcap_decode - decode the four monitor bytes into host order.
 *
 * @rec: destination record.
 * @t_ns: nanoseconds since the first sample.
 * @data: the four bytes read from registers 0x45-0x48.
 */
void cxd2880_iqcap_decode(struct cxd2880_iqcap_record *rec, uint32_t t_ns,
			  const uint8_t data[CXD2880_IQCAP_MON_LEN]);

/*
 * cxd2880_iqcap_encode - store one record in the little-endian stream format.
 *
 * @out: receives CXD2880_IQCAP_RECORD_SIZE bytes.
 * @rec: record to encode.
 */
void cxd2880_iqcap_encode(uint8_t out[CXD2880_IQCAP_RECORD_SIZE],
			  const struct cxd2880_iqcap_record *rec);

/*
 * cxd2880_iqcap_format_json - render a capture summary as one JSON line.
 *
 * Form: {"requested":N,"captured":N,"bytes":N,"cancelled":true|false}\n
 *
 * Return: 0, -EINVAL on a bad argument, or -ENOSPC when @buf is too small.
 */
int cxd2880_iqcap_format_json(char *buf, size_t len,
			      const struct cxd2880_iqcap_summary *summary);

#endif /* CXD2880_IQCAP_H */
