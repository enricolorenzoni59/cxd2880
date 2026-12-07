// SPDX-License-Identifier: GPL-2.0
/* Command-line value parsing, kept separate so it can be unit-tested. */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cli_parse.h"

static int cxd2880_parse_hz(const char *text, uint32_t *hz)
{
	char *end;
	double value;
	double scale = 1.0;
	int ret = 0;

	if (!text || !*text || !hz)
		return -EINVAL;

	errno = 0;
	value = strtod(text, &end);
	if (errno || end == text || value < 0)
		return -EINVAL;

	while (isspace((unsigned char)*end))
		end++;

	switch (tolower((unsigned char)*end)) {
	case 'g':
		scale = 1e9;
		end++;
		break;
	case 'm':
		scale = 1e6;
		end++;
		break;
	case 'k':
		scale = 1e3;
		end++;
		break;
	default:
		break;
	}

	if (strncasecmp(end, "hz", 2) == 0)
		end += 2;

	if (*end != '\0')
		return -EINVAL;

	value *= scale;
	if (value < 1.0 || value > 4294967295.0)
		return -EINVAL;

	*hz = (uint32_t)(value + 0.5);
	return ret;
}

int cxd2880_parse_freq(const char *text, uint32_t *hz)
{
	return cxd2880_parse_hz(text, hz);
}

int cxd2880_parse_bw(const char *text, uint32_t *hz)
{
	return cxd2880_parse_hz(text, hz);
}

static int parse_threshold(const char *text, unsigned int *value)
{
	char *end;
	unsigned long parsed;

	if (!text || !*text || !value || *text == '-')
		return -EINVAL;

	errno = 0;
	parsed = strtoul(text, &end, 0);
	if (errno || end == text || *end != '\0' || parsed > 0xff)
		return -EINVAL;

	*value = (unsigned int)parsed;
	return 0;
}

int cxd2880_parse_lna_pair(const char *off_on, const char *on_off,
			   unsigned int *off, unsigned int *on)
{
	unsigned int off_value = 0;
	unsigned int on_value = 0;

	if (parse_threshold(off_on, &off_value) ||
	    parse_threshold(on_off, &on_value))
		return -EINVAL;

	*off = off_value;
	*on = on_value;
	return 0;
}

static int parse_channel_number(const char *text, int *number)
{
	char *end;
	long value;

	errno = 0;
	value = strtol(text, &end, 10);
	if (errno || end == text || *end != '\0' || value < 0 || value > 999)
		return -EINVAL;
	*number = (int)value;
	return 0;
}

int cxd2880_parse_channels(const char *text, const char *band,
			   uint32_t *out, size_t max, size_t *count)
{
	char *copy, *tok, *save = NULL;
	uint32_t base, width;
	int vhf3, cmin, cmax;
	size_t n = 0;

	if (!text || !*text || !band || !out || !count)
		return -EINVAL;

	vhf3 = !strcmp(band, "vhf3");
	if (vhf3) {
		cmin = 5;
		cmax = 12;
		base = 177500000U;
		width = 7000000U;
	} else if (!strcmp(band, "uhf")) {
		cmin = 21;
		cmax = 69;
		base = 474000000U;
		width = 8000000U;
	} else {
		return -EINVAL;
	}

	copy = strdup(text);
	if (!copy)
		return -ENOMEM;

	for (tok = strtok_r(copy, ",", &save); tok;
	     tok = strtok_r(NULL, ",", &save)) {
		char *dash = strchr(tok, '-');
		int first, last, lo, hi, c;

		if (dash) {
			*dash = '\0';
			if (parse_channel_number(tok, &first) ||
			    parse_channel_number(dash + 1, &last))
				goto bad;
		} else {
			if (parse_channel_number(tok, &first))
				goto bad;
			last = first;
		}
		lo = first < last ? first : last;
		hi = first < last ? last : first;
		if (lo < cmin || hi > cmax)
			goto bad;
		for (c = lo; c <= hi; c++) {
			if (n >= max) {
				free(copy);
				return -E2BIG;
			}
			out[n++] = base + (uint32_t)(c - cmin) * width;
		}
	}
	free(copy);
	if (!n)
		return -EINVAL;
	*count = n;
	return 0;
bad:
	free(copy);
	return -EINVAL;
}

int cxd2880_parse_log_level(const char *text, enum cxd2880_log_level *level)
{
	char *end;
	long value;

	if (!text || !*text || !level)
		return -EINVAL;

	if (!strcasecmp(text, "none") || !strcasecmp(text, "off")) {
		*level = CXD2880_LOG_NONE;
		return 0;
	}
	if (!strcasecmp(text, "error") || !strcasecmp(text, "err")) {
		*level = CXD2880_LOG_ERROR;
		return 0;
	}
	if (!strcasecmp(text, "warn") || !strcasecmp(text, "warning")) {
		*level = CXD2880_LOG_WARN;
		return 0;
	}
	if (!strcasecmp(text, "info")) {
		*level = CXD2880_LOG_INFO;
		return 0;
	}
	if (!strcasecmp(text, "debug") || !strcasecmp(text, "dbg")) {
		*level = CXD2880_LOG_DEBUG;
		return 0;
	}

	errno = 0;
	value = strtol(text, &end, 10);
	if (errno || end == text || *end || value < 0 || value > 4)
		return -EINVAL;
	*level = (enum cxd2880_log_level)value;
	return 0;
}
