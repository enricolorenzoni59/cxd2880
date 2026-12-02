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
