// SPDX-License-Identifier: GPL-2.0
/*
 * kinfo - tune a Linux DVB frontend and print its status as one JSON line.
 *
 * Used for the userspace-vs-kernel comparison: run it against adapter0 while
 * the userspace CLI reports the same mux from the second HAT.
 *
 *   cc -O2 -o kinfo tests/hw/kinfo.c
 *   ./kinfo /dev/dvb/adapter0/frontend0 594M t
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/dvb/frontend.h>

static uint32_t parse_hz(const char *s)
{
	char *end;
	unsigned long v = strtoul(s, &end, 0);

	if (*end == 'M' || *end == 'm')
		v *= 1000000UL;
	else if (*end == 'k' || *end == 'K')
		v *= 1000UL;
	return (uint32_t)v;
}

static int get_stat(int fd, uint32_t cmd, struct dtv_stats *out)
{
	struct dtv_property p;

	struct dtv_properties props;

	memset(&p, 0, sizeof(p));
	p.cmd = cmd;
	props.num = 1;
	props.props = &p;
	if (ioctl(fd, FE_GET_PROPERTY, &props) < 0)
		return -1;
	*out = p.u.st.stat[0];
	return 0;
}

static long long stat_val(const struct dtv_stats *st)
{
	if (st->scale == FE_SCALE_NOT_AVAILABLE)
		return -1;
	if (st->scale == FE_SCALE_DECIBEL)
		return (long long)st->svalue;
	return (long long)st->uvalue;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/dvb/adapter0/frontend0";
	uint32_t freq = argc > 2 ? parse_hz(argv[2]) : 594000000;
	int dvbt = argc > 3 ? strcmp(argv[3], "t2") != 0 : 1;
	int fd, i;
	struct dtv_property props[8];
	struct dtv_properties set;
	struct dtv_stats cnr, strength, pre_err, pre_tot, post_err, post_tot;
	struct dtv_stats blk_err, blk_tot;
	uint32_t lock = 0;
	int64_t now;

	fd = open(path, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", path, strerror(errno));
		return 2;
	}

	memset(props, 0, sizeof(props));
	props[0].cmd = DTV_CLEAR;
	props[1].cmd = DTV_DELIVERY_SYSTEM;
	props[1].u.data = dvbt ? SYS_DVBT : SYS_DVBT2;
	props[2].cmd = DTV_FREQUENCY;
	props[2].u.data = freq;
	props[3].cmd = DTV_BANDWIDTH_HZ;
	props[3].u.data = 8000000;
	props[4].cmd = DTV_TUNE;
	set.num = 5;
	set.props = props;
	if (ioctl(fd, FE_SET_PROPERTY, &set) < 0) {
		fprintf(stderr, "tune: %s\n", strerror(errno));
		close(fd);
		return 2;
	}

	for (i = 0; i < 150; i++) {
		if (ioctl(fd, FE_READ_STATUS, &lock) == 0 &&
		    (lock & FE_HAS_LOCK))
			break;
		usleep(20000);
	}

	memset(&cnr, 0, sizeof(cnr));
	memset(&strength, 0, sizeof(strength));
	memset(&pre_err, 0, sizeof(pre_err));
	memset(&pre_tot, 0, sizeof(pre_tot));
	memset(&post_err, 0, sizeof(post_err));
	memset(&post_tot, 0, sizeof(post_tot));
	memset(&blk_err, 0, sizeof(blk_err));
	memset(&blk_tot, 0, sizeof(blk_tot));
	get_stat(fd, DTV_STAT_CNR, &cnr);
	get_stat(fd, DTV_STAT_SIGNAL_STRENGTH, &strength);
	get_stat(fd, DTV_STAT_PRE_ERROR_BIT_COUNT, &pre_err);
	get_stat(fd, DTV_STAT_PRE_TOTAL_BIT_COUNT, &pre_tot);
	get_stat(fd, DTV_STAT_POST_ERROR_BIT_COUNT, &post_err);
	get_stat(fd, DTV_STAT_POST_TOTAL_BIT_COUNT, &post_tot);
	get_stat(fd, DTV_STAT_ERROR_BLOCK_COUNT, &blk_err);
	get_stat(fd, DTV_STAT_TOTAL_BLOCK_COUNT, &blk_tot);

	now = (int64_t)time(NULL);
	printf("{\"source\":\"kernel\",\"path\":\"%s\",\"time\":%lld,"
	       "\"frequency_hz\":%u,\"system\":\"%s\",\"lock\":%d,"
	       "\"cnr_mdb\":%lld,\"strength_rel\":%lld,"
	       "\"pre_error_bits\":%lld,\"pre_total_bits\":%lld,"
	       "\"post_error_bits\":%lld,\"post_total_bits\":%lld,"
	       "\"error_blocks\":%lld,\"total_blocks\":%lld}\n",
	       path, (long long)now, freq, dvbt ? "DVB-T" : "DVB-T2",
	       !!(lock & FE_HAS_LOCK),
	       stat_val(&cnr), stat_val(&strength),
	       stat_val(&pre_err), stat_val(&pre_tot),
	       stat_val(&post_err), stat_val(&post_tot),
	       stat_val(&blk_err), stat_val(&blk_tot));
	close(fd);
	return (lock & FE_HAS_LOCK) ? 0 : 1;
}
