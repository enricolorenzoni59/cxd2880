/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kstrtou8(), kstrtou16() and kstrtouint() for the host tests, with the
 * kernel rules:
 * base 0 detects a "0x" prefix, a leading zero means octal, one leading '+'
 * is accepted, '-' is rejected, the whole string must be consumed and the
 * value must fit.
 */
#ifndef CXD2880_TEST_LINUX_KSTRTOX_H
#define CXD2880_TEST_LINUX_KSTRTOX_H

#include <errno.h>
#include <limits.h>

#include <linux/types.h>

static inline int cxd2880_test_kstrtoull(const char *s, unsigned int base,
					 unsigned long long *res)
{
	unsigned long long val = 0;
	const char *p = s;
	unsigned int digit;

	if (!s || !*s)
		return -EINVAL;
	if (*p == '+')
		p++;
	else if (*p == '-')
		return -EINVAL;

	if (base == 0) {
		if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
			p += 2;
			base = 16;
		} else {
			base = p[0] == '0' ? 8 : 10;
		}
	}
	if (!*p)
		return -EINVAL;

	for (; *p; p++) {
		if (*p >= '0' && *p <= '9')
			digit = *p - '0';
		else if (*p >= 'a' && *p <= 'f')
			digit = *p - 'a' + 10;
		else if (*p >= 'A' && *p <= 'F')
			digit = *p - 'A' + 10;
		else
			return -EINVAL;
		if (digit >= base)
			return -EINVAL;
		if (val > (ULLONG_MAX - digit) / base)
			return -ERANGE;
		val = val * base + digit;
	}

	*res = val;
	return 0;
}

static inline int kstrtou8(const char *s, unsigned int base, u8 *res)
{
	unsigned long long val;
	int ret;

	ret = cxd2880_test_kstrtoull(s, base, &val);
	if (ret)
		return ret;
	if (val > UCHAR_MAX)
		return -ERANGE;
	*res = (u8)val;
	return 0;
}

static inline int kstrtouint(const char *s, unsigned int base,
			     unsigned int *res)
{
	unsigned long long val;
	int ret;

	ret = cxd2880_test_kstrtoull(s, base, &val);
	if (ret)
		return ret;
	if (val > UINT_MAX)
		return -ERANGE;
	*res = (unsigned int)val;
	return 0;
}

static inline int kstrtou16(const char *s, unsigned int base, u16 *res)
{
	unsigned long long val;
	int ret;

	ret = cxd2880_test_kstrtoull(s, base, &val);
	if (ret)
		return ret;
	if (val > USHRT_MAX)
		return -ERANGE;
	*res = (u16)val;
	return 0;
}

#endif /* CXD2880_TEST_LINUX_KSTRTOX_H */
