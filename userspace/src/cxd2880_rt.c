// SPDX-License-Identifier: GPL-2.0
/* Real-time scheduling helper; see cxd2880_rt.h. */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880_rt.h"

#ifdef __linux__
#include <sched.h>
#endif

static int lower_char(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A' + 'a';
	return c;
}

static int equals_nocase(const char *a, const char *b)
{
	while (*a && *b) {
		if (lower_char((unsigned char)*a) !=
		    lower_char((unsigned char)*b))
			return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

int cxd2880_rt_priority_parse(const char *text)
{
	const char *p = text;
	char *end;
	long value;

	if (!p)
		return -EINVAL;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!*p)
		return -EINVAL;
	if (equals_nocase(p, "off") || equals_nocase(p, "none"))
		return 0;
	if (*p == '-')
		return -EINVAL;
	errno = 0;
	value = strtol(p, &end, 10);
	if (errno || end == p)
		return -EINVAL;
	while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
		end++;
	if (*end != '\0' || value < 0 || value > 99)
		return -EINVAL;
	return (int)value;
}

int cxd2880_rt_self(int priority)
{
	if (priority < 1 || priority > 99)
		return -EINVAL;
#ifdef __linux__
	{
		struct sched_param param;

		memset(&param, 0, sizeof(param));
		param.sched_priority = priority;
		if (sched_setscheduler(0, SCHED_FIFO, &param) < 0)
			return -errno;
		return 0;
	}
#else
	return -ENOTSUP;
#endif
}
