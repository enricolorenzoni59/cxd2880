// SPDX-License-Identifier: GPL-2.0
/*
 * cxd2880_checkpoint.c - load and atomically extend the scanner checkpoint.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cxd2880_checkpoint.h"

static int checkpoint_parse_line(const char *line, uint32_t *hz)
{
	const char *p;
	char *end;
	unsigned long value;

	p = strstr(line, "\"frequency_hz\"");
	if (!p)
		return -1;
	p += strlen("\"frequency_hz\"");
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != ':')
		return -1;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p < '0' || *p > '9')
		return -1;
	errno = 0;
	value = strtoul(p, &end, 10);
	if (errno || end == p || value > 0xffffffffUL)
		return -1;
	*hz = (uint32_t)value;
	return 0;
}

int cxd2880_checkpoint_parse(FILE *fp, uint32_t *out, size_t max)
{
	char line[1024];
	size_t count = 0;

	if (!fp || (!out && max))
		return -EINVAL;

	while (fgets(line, sizeof(line), fp)) {
		uint32_t hz;

		if (count >= max)
			break;
		if (checkpoint_parse_line(line, &hz) == 0)
			out[count++] = hz;
	}
	if (ferror(fp))
		return -EIO;
	return (int)count;
}

int cxd2880_checkpoint_load(const char *path, uint32_t *out, size_t max,
			    size_t *count)
{
	FILE *fp;
	int n;

	if (!path || !count || (!out && max))
		return -EINVAL;
	*count = 0;

	fp = fopen(path, "r");
	if (!fp) {
		/* A missing resume file means "start fresh". */
		if (errno == ENOENT)
			return 0;
		return -errno;
	}
	n = cxd2880_checkpoint_parse(fp, out, max);
	fclose(fp);
	if (n < 0)
		return n;
	*count = (size_t)n;
	return 0;
}

int cxd2880_checkpoint_contains(const uint32_t *freqs, size_t count,
				uint32_t hz)
{
	size_t i;

	if (!freqs)
		return 0;
	for (i = 0; i < count; i++) {
		if (freqs[i] == hz)
			return 1;
	}
	return 0;
}

int cxd2880_checkpoint_append(const char *path, const char *line)
{
	char *tmp;
	size_t tmp_len;
	FILE *in = NULL, *out;
	int ret = 0;

	if (!path || !line)
		return -EINVAL;

	tmp_len = strlen(path) + sizeof(".tmp");
	tmp = malloc(tmp_len);
	if (!tmp)
		return -ENOMEM;
	snprintf(tmp, tmp_len, "%s.tmp", path);

	out = fopen(tmp, "w");
	if (!out) {
		ret = -errno;
		goto out_free;
	}

	in = fopen(path, "r");
	if (in) {
		char buf[4096];
		size_t n;

		while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
			if (fwrite(buf, 1, n, out) != n) {
				ret = -EIO;
				goto out_close;
			}
		}
		if (ferror(in)) {
			ret = -EIO;
			goto out_close;
		}
	} else if (errno != ENOENT) {
		ret = -errno;
		goto out_close;
	}

	if (fputs(line, out) == EOF) {
		ret = -EIO;
		goto out_close;
	}
	if (line[0] && line[strlen(line) - 1] != '\n' && fputc('\n', out) == EOF) {
		ret = -EIO;
		goto out_close;
	}
	if (fflush(out) == EOF || fsync(fileno(out)) < 0) {
		ret = -errno;
		goto out_close;
	}

out_close:
	if (in)
		fclose(in);
	if (fclose(out) && ret == 0)
		ret = -errno;
	if (ret == 0 && rename(tmp, path) < 0)
		ret = -errno;
	if (ret)
		unlink(tmp);
out_free:
	free(tmp);
	return ret;
}
