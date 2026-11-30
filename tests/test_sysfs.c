// SPDX-License-Identifier: GPL-2.0-only
/*
 * Tests for the sysfs snapshot: the attribute names are the ABI, the values
 * have to survive a reader that copies the snapshot mid-refresh, and a field
 * that could not be read has to say so instead of showing the previous mux.
 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_sysfs.h"

static const char *render(const struct cxd2880_sysfs_snap *snap,
			  enum cxd2880_sysfs_field field)
{
	static char out[64];
	int n = cxd2880_sysfs_format(out, sizeof(out), snap, field);

	assert(n == (int)strlen(out));
	assert(n > 0);
	return out;
}

static void test_names_and_values(void)
{
	static const struct {
		enum cxd2880_sysfs_field field;
		const char *name;
		s64 value;
		const char *text;
	} cases[] = {
		{ CXD2880_SYSFS_STATE, "state", 2, "2\n" },
		{ CXD2880_SYSFS_DELIVERY_SYSTEM, "delivery_system", 16, "16\n" },
		{ CXD2880_SYSFS_FREQUENCY_KHZ, "frequency_khz", 546000,
		  "546000\n" },
		{ CXD2880_SYSFS_BANDWIDTH_KHZ, "bandwidth_khz", 8000,
		  "8000\n" },
		{ CXD2880_SYSFS_CPU_STATUS, "cpu_status", 1, "1\n" },
		{ CXD2880_SYSFS_SYNC_STATE, "sync_state", 6, "6\n" },
		{ CXD2880_SYSFS_TS_LOCK, "ts_lock", 1, "1\n" },
		{ CXD2880_SYSFS_UNLOCK_DETECTED, "unlock_detected", 0, "0\n" },
		{ CXD2880_SYSFS_RF_LEVEL_MDBM, "rf_level_mdbm", -42000,
		  "-42000\n" },
		{ CXD2880_SYSFS_SNR_MDB, "snr_mdb", 33500, "33500\n" },
		{ CXD2880_SYSFS_CARRIER_OFFSET_HZ, "carrier_offset_hz", -1250,
		  "-1250\n" },
		{ CXD2880_SYSFS_SAMPLING_OFFSET, "sampling_offset", 3, "3\n" },
		{ CXD2880_SYSFS_PRE_BIT_ERR, "pre_bit_err", 12, "12\n" },
		{ CXD2880_SYSFS_PRE_BIT_CNT, "pre_bit_cnt", 8192, "8192\n" },
		{ CXD2880_SYSFS_POST_BIT_ERR, "post_bit_err", 0, "0\n" },
		{ CXD2880_SYSFS_POST_BIT_CNT, "post_bit_cnt", 4096, "4096\n" },
		{ CXD2880_SYSFS_BLOCK_ERR, "block_err", 7, "7\n" },
		{ CXD2880_SYSFS_BLOCK_CNT, "block_cnt", 900, "900\n" },
		/*
		 * A u32 counter past LONG_MAX: on a 32-bit kernel a `long`
		 * would print it negative, which is why the formatter works in
		 * s64.
		 */
		{ CXD2880_SYSFS_PACKET_ERRORS, "packet_errors", 4294967295LL,
		  "4294967295\n" },
	};
	struct cxd2880_sysfs_snap snap = { 0 };
	unsigned int i, j;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		cxd2880_sysfs_begin(&snap);
		cxd2880_sysfs_set(&snap, cases[i].field, 0, cases[i].value);

		assert(!strcmp(cxd2880_sysfs_name(cases[i].field),
			       cases[i].name));
		assert(!strcmp(render(&snap, cases[i].field), cases[i].text));

		/* The names are the user-space interface: no duplicates. */
		for (j = i + 1; j < ARRAY_SIZE(cases); j++)
			assert(strcmp(cases[i].name, cases[j].name));
	}
}

static void test_missing_values(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };
	unsigned int field;

	/* Nothing has been read yet: every measurement reads "na". */
	cxd2880_sysfs_begin(&snap);
	for (field = 0; field < CXD2880_SYSFS_COUNT; field++) {
		switch (field) {
		case CXD2880_SYSFS_STATUS_VERSION:
		case CXD2880_SYSFS_SNAPSHOT_SEQ:
		case CXD2880_SYSFS_TUNING:
			continue;
		default:
			break;
		}
		assert(!strcmp(render(&snap, field), "na\n"));
	}

	/* A failing read clears the value the previous refresh left. */
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SNR_MDB, 0, 33500);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_SNR_MDB), "33500\n"));
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SNR_MDB, -EIO, 0);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_SNR_MDB), "na\n"));

	/* An unknown field is not a name and not a value. */
	assert(cxd2880_sysfs_name((enum cxd2880_sysfs_field)CXD2880_SYSFS_COUNT)
	       == NULL);
	assert(cxd2880_sysfs_format(NULL, 0, &snap,
				    (enum cxd2880_sysfs_field)CXD2880_SYSFS_COUNT)
	       == -EINVAL);
}

static void test_derived_fields(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };
	unsigned int i;

	/* status_version is the ABI version, whatever the snapshot holds. */
	assert(!strcmp(render(&snap, CXD2880_SYSFS_STATUS_VERSION),
		       "1\n"));
	snap.present = ~0u;
	snap.value[CXD2880_SYSFS_STATUS_VERSION] = 99;
	assert(!strcmp(render(&snap, CXD2880_SYSFS_STATUS_VERSION), "1\n"));

	/* snapshot_seq starts at 0 and counts refreshes. */
	assert(!strcmp(render(&snap, CXD2880_SYSFS_SNAPSHOT_SEQ), "0\n"));
	for (i = 1; i <= 3; i++) {
		cxd2880_sysfs_begin(&snap);
		assert(snap.seq == i);
		assert(!strcmp(render(&snap, CXD2880_SYSFS_SNAPSHOT_SEQ),
			       i == 1 ? "1\n" : i == 2 ? "2\n" : "3\n"));
	}

	/* tuning is 0 outside a tune. */
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TUNING), "0\n"));
}

static void test_bandwidth(void)
{
	/* The attribute is in kHz because the enum says 1 for 1.7 MHz. */
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_1_7_MHZ) == 1700);
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_5_MHZ) == 5000);
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_6_MHZ) == 6000);
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_7_MHZ) == 7000);
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_8_MHZ) == 8000);
	/* Unknown travels as "na", not as a bandwidth of zero kHz. */
	assert(cxd2880_sysfs_bandwidth_khz(CXD2880_DTV_BW_UNKNOWN) == 0);
	assert(cxd2880_sysfs_bandwidth_khz(
		       (enum cxd2880_dtv_bandwidth)3) == 0);
}

static void test_refresh_interval(void)
{
	s64 last = 5000;

	/* Inside the window nothing refreshes. */
	assert(!cxd2880_sysfs_should_refresh(4999, &last));
	assert(!cxd2880_sysfs_should_refresh(5000, &last));
	assert(!cxd2880_sysfs_should_refresh(5199, &last));

	/*
	 * The call that wins takes the slot, so the next one is 200 ms away
	 * instead of every read: the caller's value has to move.
	 */
	assert(cxd2880_sysfs_should_refresh(5200, &last));
	assert(last == 5200);
	assert(!cxd2880_sysfs_should_refresh(5300, &last));
	assert(!cxd2880_sysfs_should_refresh(5399, &last));
	assert(cxd2880_sysfs_should_refresh(5400, &last));
	assert(last == 5400);
	/* A clock that goes backwards does not refresh either. */
	assert(!cxd2880_sysfs_should_refresh(5399, &last));
}

static void test_begin_clears(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };

	cxd2880_sysfs_begin(&snap);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_TS_LOCK, 0, 1);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_STATE, 0, 2);
	cxd2880_sysfs_begin(&snap);

	assert(snap.present == 0);
	assert(!snap.tuning);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TS_LOCK), "na\n"));
	/* The values stay behind the present bit; a reader never sees them. */
	assert(snap.value[CXD2880_SYSFS_TS_LOCK] == 1);
}

static void test_tuning(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };
	u32 seq;

	cxd2880_sysfs_begin(&snap);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_STATE, 0, 2);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_TS_LOCK, 0, 1);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_SYNC_STATE, 0, 6);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_UNLOCK_DETECTED, 0, 0);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_PRE_BIT_CNT, 0, 8192);

	/*
	 * A tune invalidates the measurements: the previous mux was locked,
	 * this one is not tuned yet. It is a published change: a reader that
	 * brackets its reads with snapshot_seq sees the sequence move, or it
	 * could accept the old ts_lock together with tuning=1.
	 */
	seq = snap.seq;
	cxd2880_sysfs_set_tuning(&snap, true);
	assert(snap.seq != seq);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TUNING), "1\n"));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TS_LOCK), "0\n"));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_SYNC_STATE), "0\n"));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_UNLOCK_DETECTED), "0\n"));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_PRE_BIT_CNT), "na\n"));
	/* What the tuner is doing (state, frequency) is still the last one. */
	assert(!strcmp(render(&snap, CXD2880_SYSFS_STATE), "2\n"));

	seq = snap.seq;
	cxd2880_sysfs_set_tuning(&snap, false);
	assert(snap.seq != seq);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TUNING), "0\n"));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_TS_LOCK), "0\n"));
}

static void test_buffer_too_small(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };
	char out[8];

	cxd2880_sysfs_begin(&snap);
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_STATE, 0, 2);

	/* "na\n" needs four bytes, counting the terminator. */
	assert(cxd2880_sysfs_format(out, 3, &snap, CXD2880_SYSFS_SNR_MDB) ==
	       -EINVAL);
	/* "2\n" needs three. */
	assert(cxd2880_sysfs_format(out, 2, &snap, CXD2880_SYSFS_STATE) ==
	       -EINVAL);
	assert(cxd2880_sysfs_format(out, 3, &snap, CXD2880_SYSFS_STATE) == 2);

	/* A negative number that only just fits, and one that does not. */
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_RF_LEVEL_MDBM, 0, -42);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_RF_LEVEL_MDBM), "-42\n"));
	assert(cxd2880_sysfs_format(out, 3, &snap,
				    CXD2880_SYSFS_RF_LEVEL_MDBM) == -EINVAL);
	/* Not even room for the sign. */
	assert(cxd2880_sysfs_format(out, 1, &snap,
				    CXD2880_SYSFS_RF_LEVEL_MDBM) == -EINVAL);
}

static void test_extremes(void)
{
	struct cxd2880_sysfs_snap snap = { 0 };
	char out[32];

	cxd2880_sysfs_begin(&snap);

	/* The smallest s64 has no positive counterpart: no overflow here. */
	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ, 0,
			  (s64)(-9223372036854775807LL - 1));
	assert(!strcmp(render(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ),
		       "-9223372036854775808\n"));

	cxd2880_sysfs_set(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ, 0,
			  9223372036854775807LL);
	assert(!strcmp(render(&snap, CXD2880_SYSFS_CARRIER_OFFSET_HZ),
		       "9223372036854775807\n"));
	assert(cxd2880_sysfs_format(out, sizeof(out), &snap,
				    CXD2880_SYSFS_CARRIER_OFFSET_HZ) == 20);
}

int main(void)
{
	test_names_and_values();
	test_missing_values();
	test_derived_fields();
	test_bandwidth();
	test_refresh_interval();
	test_begin_clears();
	test_tuning();
	test_buffer_too_small();
	test_extremes();

	puts("sysfs snapshot tests passed.");
	return 0;
}
