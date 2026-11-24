// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_tnrdmd_mon.h"
#include "fake_io.h"

static int cmpstn_calls;
static int cmpstn_delta;

static int test_cmpstn(struct cxd2880_tnrdmd *tnr_dmd, int *rf_lvl_db)
{
	(void)tnr_dmd;
	cmpstn_calls++;
	*rf_lvl_db += cmpstn_delta;
	return 0;
}

static void setup(struct cxd2880_tnrdmd *tnr_dmd, struct fake_io *fake)
{
	memset(tnr_dmd, 0, sizeof(*tnr_dmd));
	fake_io_init(fake);
	tnr_dmd->io = &fake->io;
	tnr_dmd->state = CXD2880_TNRDMD_STATE_ACTIVE;
	tnr_dmd->diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
}

static void test_rf_lvl(void)
{
	struct cxd2880_tnrdmd tnr_dmd;
	struct fake_io fake;
	int rf_lvl = 0;
	int i;

	assert(cxd2880_tnrdmd_mon_rf_lvl(NULL, &rf_lvl) == -EINVAL);
	setup(&tnr_dmd, &fake);
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, NULL) == -EINVAL);

	setup(&tnr_dmd, &fake);
	tnr_dmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == -EINVAL);

	/* Each of the nine transfers can fail. */
	for (i = 1; i <= 9; i++) {
		setup(&tnr_dmd, &fake);
		fake.fail_at = i;
		assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == -EIO);
	}

	/* A non zero status register aborts the read. */
	setup(&tnr_dmd, &fake);
	fake_io_set(&fake, CXD2880_IO_TGT_SYS, 0x15,
		    (const u8[]){ 0x01, 0x00 }, 2);
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == -EINVAL);

	/* Zero level. */
	setup(&tnr_dmd, &fake);
	rf_lvl = 0x7fff;
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == 0);
	assert(rf_lvl == 0);

	/* Positive level. */
	setup(&tnr_dmd, &fake);
	fake_io_set(&fake, CXD2880_IO_TGT_SYS, 0x11,
		    (const u8[]){ 0x08, 0x00 }, 2);
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == 0);
	assert(rf_lvl == 64 * 125);

	/* Negative level: all eleven bits set is -1. */
	setup(&tnr_dmd, &fake);
	fake_io_set(&fake, CXD2880_IO_TGT_SYS, 0x11,
		    (const u8[]){ 0xff, 0xe0 }, 2);
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == 0);
	assert(rf_lvl == -125);

	/* The per-device compensation runs last. */
	setup(&tnr_dmd, &fake);
	fake_io_set(&fake, CXD2880_IO_TGT_SYS, 0x11,
		    (const u8[]){ 0x08, 0x00 }, 2);
	cmpstn_calls = 0;
	cmpstn_delta = 1000;
	tnr_dmd.rf_lvl_cmpstn = test_cmpstn;
	assert(cxd2880_tnrdmd_mon_rf_lvl(&tnr_dmd, &rf_lvl) == 0);
	assert(cmpstn_calls == 1);
	assert(rf_lvl == 64 * 125 + 1000);
}

static void test_rf_lvl_sub(void)
{
	struct cxd2880_tnrdmd main_dmd;
	struct cxd2880_tnrdmd sub_dmd;
	struct fake_io main_io;
	struct fake_io sub_io;
	int rf_lvl = 0;

	assert(cxd2880_tnrdmd_mon_rf_lvl_sub(NULL, &rf_lvl) == -EINVAL);
	setup(&main_dmd, &main_io);
	assert(cxd2880_tnrdmd_mon_rf_lvl_sub(&main_dmd, NULL) == -EINVAL);

	/* Only a main device has a sub device to ask. */
	setup(&main_dmd, &main_io);
	assert(cxd2880_tnrdmd_mon_rf_lvl_sub(&main_dmd, &rf_lvl) == -EINVAL);

	setup(&main_dmd, &main_io);
	setup(&sub_dmd, &sub_io);
	main_dmd.diver_mode = CXD2880_TNRDMD_DIVERMODE_MAIN;
	main_dmd.diver_sub = &sub_dmd;
	fake_io_set(&sub_io, CXD2880_IO_TGT_SYS, 0x11,
		    (const u8[]){ 0x08, 0x00 }, 2);
	assert(cxd2880_tnrdmd_mon_rf_lvl_sub(&main_dmd, &rf_lvl) == 0);
	assert(rf_lvl == 64 * 125);
}

static void test_cpu_status(void)
{
	struct cxd2880_tnrdmd tnr_dmd;
	struct fake_io fake;
	u16 status = 0;
	int i;

	assert(cxd2880_tnrdmd_mon_internal_cpu_status(NULL, &status) == -EINVAL);
	setup(&tnr_dmd, &fake);
	assert(cxd2880_tnrdmd_mon_internal_cpu_status(&tnr_dmd, NULL) == -EINVAL);

	for (i = 1; i <= 2; i++) {
		setup(&tnr_dmd, &fake);
		fake.fail_at = i;
		assert(cxd2880_tnrdmd_mon_internal_cpu_status(&tnr_dmd,
							      &status) == -EIO);
	}

	setup(&tnr_dmd, &fake);
	fake_io_set(&fake, CXD2880_IO_TGT_SYS, 0x15,
		    (const u8[]){ 0x12, 0x34 }, 2);
	assert(cxd2880_tnrdmd_mon_internal_cpu_status(&tnr_dmd, &status) == 0);
	assert(status == 0x1234);
}

static void test_cpu_status_sub(void)
{
	struct cxd2880_tnrdmd main_dmd;
	struct cxd2880_tnrdmd sub_dmd;
	struct fake_io main_io;
	struct fake_io sub_io;
	u16 status = 0;

	assert(cxd2880_tnrdmd_mon_internal_cpu_status_sub(NULL, &status) ==
	       -EINVAL);
	setup(&main_dmd, &main_io);
	assert(cxd2880_tnrdmd_mon_internal_cpu_status_sub(&main_dmd, NULL) ==
	       -EINVAL);

	setup(&main_dmd, &main_io);
	assert(cxd2880_tnrdmd_mon_internal_cpu_status_sub(&main_dmd, &status) ==
	       -EINVAL);

	setup(&main_dmd, &main_io);
	setup(&sub_dmd, &sub_io);
	main_dmd.diver_mode = CXD2880_TNRDMD_DIVERMODE_MAIN;
	main_dmd.diver_sub = &sub_dmd;
	fake_io_set(&sub_io, CXD2880_IO_TGT_SYS, 0x15,
		    (const u8[]){ 0xab, 0xcd }, 2);
	assert(cxd2880_tnrdmd_mon_internal_cpu_status_sub(&main_dmd, &status) ==
	       0);
	assert(status == 0xabcd);
}

int main(void)
{
	test_rf_lvl();
	test_rf_lvl_sub();
	test_cpu_status();
	test_cpu_status_sub();
	puts("Common monitor tests passed.");
	return 0;
}
