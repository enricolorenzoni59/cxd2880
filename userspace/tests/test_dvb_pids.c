// SPDX-License-Identifier: GPL-2.0
/*
 * Hardware PID filter for the DVB shim.
 *
 * The shim used to read the whole multiplex over SPI and drop the unwanted
 * PIDs on the host. The auxiliary SPI of a Raspberry Pi 4 tops out around
 * 23 Mbit/s, so a 34.5 Mbit/s DVB-T2 multiplex lost a third of its packets
 * even when Tvheadend only wanted a handful of PIDs. The shim now programs
 * the demodulator's 16-slot filter with the PIDs Tvheadend asks for, and
 * falls back to pass-all for the full TS or a longer list.
 *
 * cxd2880_set_pid_filter() and cxd2880_clear_pid_filter() are replaced here
 * so the test sees what reaches the chip.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_dvb_pids.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int set_calls, clear_calls, set_ret, clear_ret;
static uint16_t set_pids[CXD2880_TS_PID_SLOTS];
static size_t set_count;
static int set_negative;

int
cxd2880_set_pid_filter(struct cxd2880_dev *dev, const uint16_t *pids,
		       size_t count, int negative)
{
	(void)dev;
	set_calls++;
	set_count = count;
	set_negative = negative;
	if (count <= CXD2880_TS_PID_SLOTS)
		memcpy(set_pids, pids, count * sizeof(pids[0]));
	return set_ret;
}

int
cxd2880_clear_pid_filter(struct cxd2880_dev *dev)
{
	(void)dev;
	clear_calls++;
	return clear_ret;
}

static void
reset_calls(void)
{
	set_calls = clear_calls = 0;
	set_ret = clear_ret = 0;
	set_count = 0;
	set_negative = -1;
}

static struct cxd2880_dev *const dev = (struct cxd2880_dev *)&failures;

/* A short list goes to the chip once, sorted and without duplicates. */
static void
check_short_list(void)
{
	struct cxd_dvb_hw_pids hw = { 0 };
	const uint16_t want[] = { 0x12, 0, 0x11, 0x12, 0x1000 };

	reset_calls();
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 5) == 0);
	CHECK(set_calls == 1);
	CHECK(clear_calls == 0);
	CHECK(set_negative == 0);
	CHECK(set_count == 4);
	CHECK(set_pids[0] == 0 && set_pids[1] == 0x11 &&
	      set_pids[2] == 0x12 && set_pids[3] == 0x1000);

	/* The same union in another order: nothing to write. */
	{
		const uint16_t again[] = { 0x1000, 0x11, 0x12, 0 };

		CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, again, 4) == 0);
		CHECK(set_calls == 1);
	}
}

/* Full TS, no subscription yet, or more PIDs than slots: pass-all. */
static void
check_pass_all(void)
{
	struct cxd_dvb_hw_pids hw = { 0 };
	uint16_t many[CXD2880_TS_PID_SLOTS + 1];
	const uint16_t one[] = { 0x12 };
	int i;

	for (i = 0; i < CXD2880_TS_PID_SLOTS + 1; i++)
		many[i] = (uint16_t)(0x100 + i);

	reset_calls();
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 1, NULL, 0) == 0);
	CHECK(clear_calls == 1);
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 1, NULL, 0) == 0);
	CHECK(clear_calls == 1);

	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, one, 1) == 0);
	CHECK(set_calls == 1 && set_count == 1 && set_pids[0] == 0x12);

	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, many,
				    CXD2880_TS_PID_SLOTS + 1) == 0);
	CHECK(clear_calls == 2);
	CHECK(set_calls == 1);

	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, NULL, 0) == 0);
	CHECK(clear_calls == 2);
}

/* Sixteen distinct PIDs still fit, even when the list repeats some. */
static void
check_sixteen_with_duplicates(void)
{
	struct cxd_dvb_hw_pids hw = { 0 };
	uint16_t list[CXD2880_TS_PID_SLOTS + 4];
	int i;

	for (i = 0; i < CXD2880_TS_PID_SLOTS; i++)
		list[i] = (uint16_t)(0x200 + i);
	for (; i < CXD2880_TS_PID_SLOTS + 4; i++)
		list[i] = 0x200;

	reset_calls();
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, list,
				    CXD2880_TS_PID_SLOTS + 4) == 0);
	CHECK(set_calls == 1);
	CHECK(set_count == CXD2880_TS_PID_SLOTS);
	CHECK(clear_calls == 0);
}

/* A tune clears the chip filter: after invalidate the list is rewritten. */
static void
check_invalidate(void)
{
	struct cxd_dvb_hw_pids hw = { 0 };
	const uint16_t want[] = { 0, 0x12 };

	reset_calls();
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 2) == 0);
	cxd_dvb_hw_pids_set_pass_all(&hw);
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 2) == 0);
	CHECK(set_calls == 2);

	/* The tune left pass-all, so a full-TS request writes nothing. */
	cxd_dvb_hw_pids_set_pass_all(&hw);
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 1, NULL, 0) == 0);
	CHECK(clear_calls == 0);

	/* A reopened handle: the chip state is unknown, so write it. */
	cxd_dvb_hw_pids_invalidate(&hw);
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 1, NULL, 0) == 0);
	CHECK(clear_calls == 1);
}

/* A failed write is retried on the next call and reported. */
static void
check_failure_retries(void)
{
	struct cxd_dvb_hw_pids hw = { 0 };
	const uint16_t want[] = { 0, 0x12 };

	reset_calls();
	set_ret = -EIO;
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 2) == -EIO);
	set_ret = 0;
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 2) == 0);
	CHECK(set_calls == 2);
	CHECK(cxd_dvb_hw_pids_apply(dev, &hw, 0, want, 2) == 0);
	CHECK(set_calls == 2);
}

int
main(void)
{
	check_short_list();
	check_pass_all();
	check_sixteen_with_duplicates();
	check_invalidate();
	check_failure_retries();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("test_dvb_pids: ok\n");
	return 0;
}
