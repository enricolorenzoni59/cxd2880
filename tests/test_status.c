// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_status.h"

static void test_sfn_fields(void)
{
	char out[160];
	const struct cxd2880_dvbt2_l1pre l1 = {
		.cell_id = 65535, .network_id = 0x1234, .sys_id = 0xabcd,
		.tx_id_availability = 0,
	};
	const char *ids = "l1pre_cell_id=65535\nl1pre_network_id=4660\n"
			  "l1pre_sys_id=43981\nl1pre_tx_id_availability=0\n";
	const char *unavailable = "l1pre_cell_id=na\nl1pre_network_id=na\n"
				  "l1pre_sys_id=na\nl1pre_tx_id_availability=na\n";
	struct cxd2880_dbg_echo_sample echo = {
		.delay = 0xc1c9, .level = 37, .spread = 460,
	};

	assert(cxd2880_dbg_l1pre_ids_format(out, sizeof(out), 0, &l1) ==
	       (int)strlen(ids));
	assert(!strcmp(out, ids));
	assert(cxd2880_dbg_l1pre_ids_format(out, sizeof(out), -EAGAIN, &l1) ==
	       (int)strlen(unavailable));
	assert(!strcmp(out, unavailable));
	assert(cxd2880_dbg_l1pre_ids_format(out, 16, 0, &l1) == -EINVAL);

	assert(cxd2880_dbg_echo_format(out, sizeof(out), &echo, 0x1fff, true) > 0);
	assert(!strcmp(out, "echo_present=1\necho_delay_samples=457\n"
			    "echo_level_raw=37\necho_delay_raw=49609\n"
			    "echo_spread_samples=460\n"));

	echo.delay = 0x3fff;
	assert(cxd2880_dbg_echo_format(out, sizeof(out), &echo, 0x3fff, false) > 0);
	assert(!strcmp(out, "echo_present=0\necho_delay_samples=na\n"
			    "echo_level_raw=37\necho_delay_raw=16383\n"));

	echo.delay_ret = -EIO;
	assert(cxd2880_dbg_echo_format(out, sizeof(out), &echo, 0x1fff, true) > 0);
	assert(!strcmp(out, "echo_present=na\necho_delay_samples=na\n"
			    "echo_level_raw=37\necho_delay_raw=na\n"
			    "echo_spread_samples=460\n"));

	echo.level_ret = -ENODATA;
	echo.spread_ret = -ENODATA;
	assert(cxd2880_dbg_echo_format(out, sizeof(out), &echo, 0x1fff, true) > 0);
	assert(!strcmp(out, "echo_present=na\necho_delay_samples=na\n"
			    "echo_level_raw=na\necho_delay_raw=na\n"
			    "echo_spread_samples=na\n"));
}

int main(void)
{
	char out[64];
	s64 last;

	/* A failed read prints "na". */
	assert(cxd2880_dbg_kv_format(out, sizeof(out), "cpu_status", -EAGAIN, 0) ==
	       14);
	assert(!strcmp(out, "cpu_status=na\n"));

	assert(cxd2880_dbg_kv_format(out, sizeof(out), "cpu_status", 0, 1234) ==
	       16);
	assert(!strcmp(out, "cpu_status=1234\n"));

	assert(cxd2880_dbg_kv_format(out, sizeof(out), "rf_level_mdbm", 0,
				     -123) == 19);
	assert(!strcmp(out, "rf_level_mdbm=-123\n"));

	assert(cxd2880_dbg_kv_format(out, sizeof(out), "x", 0, 0) == 4);
	assert(!strcmp(out, "x=0\n"));

	assert(cxd2880_dbg_kv_format(out, sizeof(out), "x", 0, LONG_MIN) == 23);
	assert(!strcmp(out, "x=-9223372036854775808\n"));

	assert(cxd2880_dbg_kv_format(out, sizeof(out), "x", 0, LONG_MAX) == 22);
	assert(!strcmp(out, "x=9223372036854775807\n"));

	/* The line must fit with the trailing NUL. */
	assert(cxd2880_dbg_kv_format(out, 17, "cpu_status", 0, 1234) == 16);
	assert(cxd2880_dbg_kv_format(out, 16, "cpu_status", 0, 1234) == -EINVAL);
	assert(cxd2880_dbg_kv_format(out, 0, "x", 0, 0) == -EINVAL);
	assert(cxd2880_dbg_kv_format(out, 2, "x", -1, 0) == -EINVAL);
	assert(cxd2880_dbg_kv_format(out, 3, "x", 0, -5) == -EINVAL);
	assert(cxd2880_dbg_kv_format(out, 2, "x", 0, 5) == -EINVAL);
	assert(cxd2880_dbg_kv_format(out, 4, "x", 0, 1234) == -EINVAL);

	/* A fresh device reads at once and takes the slot. */
	last = 0;
	assert(cxd2880_dbg_status_claim(5000, &last, 200) == 0);
	assert(last == 5000);

	/* Inside the window nothing changes and the caller is told how long. */
	assert(cxd2880_dbg_status_claim(5000, &last, 200) == 200);
	assert(last == 5000);
	assert(cxd2880_dbg_status_claim(5100, &last, 200) == 100);
	assert(last == 5000);
	assert(cxd2880_dbg_status_claim(5199, &last, 200) == 1);
	assert(last == 5000);

	/* The window opening again takes a new slot. */
	assert(cxd2880_dbg_status_claim(5200, &last, 200) == 0);
	assert(last == 5200);
	assert(cxd2880_dbg_status_claim(5201, &last, 200) == 199);

	/* A clock that steps back keeps the slot closed. */
	assert(cxd2880_dbg_status_claim(10, &last, 200) == 200 - (10 - 5200));

	/*
	 * A demodulator that has not locked yet returns -EAGAIN with the
	 * fields filled: it is a reading, not a failure.
	 */
	assert(cxd2880_dbg_status_ret(0) == 0);
	assert(cxd2880_dbg_status_ret(-EAGAIN) == 0);
	assert(cxd2880_dbg_status_ret(-EIO) == -EIO);
	assert(cxd2880_dbg_status_ret(-ETIMEDOUT) == -ETIMEDOUT);

	/* A block is rendered line by line, with "na" for a failed field. */
	{
		const struct cxd2880_dbg_field fields[] = {
			{ "a", 0, 7 },
			{ "b", -EIO, 0 },
		};

		assert(cxd2880_dbg_fields_format(out, sizeof(out), fields,
						 2) == 9);
		assert(!strcmp(out, "a=7\nb=na\n"));
		/* The last line needs its NUL inside the buffer. */
		assert(cxd2880_dbg_fields_format(out, 10, fields, 2) == 9);
		assert(cxd2880_dbg_fields_format(out, 9, fields, 2) == -EINVAL);
		assert(cxd2880_dbg_fields_format(out, sizeof(out), fields, 0) == 0);
	}

	/* Error counters come in pairs, with "na" for both sides. */
	assert(cxd2880_dbg_ratio_format(out, sizeof(out), "pre_bit", 0, 3, 10) ==
	       29);
	assert(!strcmp(out, "pre_bit_err=3\npre_bit_cnt=10\n"));
	assert(cxd2880_dbg_ratio_format(out, sizeof(out), "b", -EIO, 0, 0) ==
	       18);
	assert(!strcmp(out, "b_err=na\nb_cnt=na\n"));

	/* The prefix has to leave room for the suffix and the NUL. */
	assert(cxd2880_dbg_ratio_format(out, sizeof(out),
					"1234567890123456789012345678", 0, 1,
					1) == -EINVAL);

	/* DVB-T and DVB-T2 share four lines: one helper keeps them in step. */
	{
		struct cxd2880_dbg_field f[4];
		const struct cxd2880_dbg_status_common common = {
			.carrier_ret = 0, .carrier_hz = -300,
			.sampling_ret = -EIO, .sampling_ppm = 0,
			.snr_ret = 0, .snr_mdb = 31000,
			.pen_ret = 0, .packet_errors = 12,
		};

		assert(cxd2880_dbg_status_fill_common(f, &common) == 4);
		assert(!strcmp(f[0].key, "carrier_offset_hz"));
		assert(f[0].ret == 0 && f[0].val == -300);
		assert(!strcmp(f[1].key, "sampling_offset"));
		assert(f[1].ret == -EIO);
		assert(!strcmp(f[2].key, "snr_mdb"));
		assert(f[2].val == 31000);
		assert(!strcmp(f[3].key, "packet_errors"));
		assert(f[3].val == 12);
	}

	/* The fast snapshot skips the blocks that need a lock. */
	assert(cxd2880_dbg_status_block_locked(CXD2880_DBG_STATUS_MUX));
	assert(cxd2880_dbg_status_block_locked(CXD2880_DBG_STATUS_QUALITY));
	assert(cxd2880_dbg_status_block_locked(CXD2880_DBG_STATUS_SSI));
	assert(!cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_MUX, true));
	assert(cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_MUX, false));
	assert(!cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_QUALITY, true));
	assert(cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_QUALITY, false));
	assert(!cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_SSI, true));
	assert(cxd2880_dbg_status_wanted(CXD2880_DBG_STATUS_SSI, false));

	/*
	 * Echo diagnostics: a 14 bit two's complement delay in elementary
	 * periods (7/64 us at 8 MHz), masked before the sentinel test because
	 * the upper bits are not part of the sample.
	 */
	assert(cxd2880_dbg_echo_present(0x01c9, 0x1fff));
	assert(cxd2880_dbg_echo_delay(0x01c9) == 457);
	assert(cxd2880_dbg_echo_present(0x3e37, 0x1fff));
	assert(cxd2880_dbg_echo_delay(0x3e37) == -457);
	assert(cxd2880_dbg_echo_present(0x0000, 0x1fff));
	assert(cxd2880_dbg_echo_delay(0x0000) == 0);
	assert(cxd2880_dbg_echo_delay(0xc1c9) == 457);
	assert(cxd2880_dbg_echo_delay(0x2000) == -8192);

	/* No echo: 0x1fff for DVB-T, 0x3fff for DVB-T2. 0x3fff is a valid
	 * -1 sample for DVB-T and 0x1fff is one for DVB-T2. */
	assert(!cxd2880_dbg_echo_present(0x1fff, 0x1fff));
	assert(!cxd2880_dbg_echo_present(0xdfff, 0x1fff));
	assert(cxd2880_dbg_echo_present(0x3fff, 0x1fff));
	assert(cxd2880_dbg_echo_delay(0x3fff) == -1);
	assert(!cxd2880_dbg_echo_present(0x3fff, 0x3fff));
	assert(cxd2880_dbg_echo_present(0x2bff, 0x3fff));
	assert(cxd2880_dbg_echo_delay(0x2bff) == -5121);

	/* Which snapshot may touch the echo registers: a fast snapshot omits
	 * the keys, an unlocked full snapshot prints them as na without
	 * reading, a locked full snapshot reads. */
	assert(cxd2880_dbg_echo_action(true, true) == CXD2880_DBG_ECHO_OMIT);
	assert(cxd2880_dbg_echo_action(true, false) == CXD2880_DBG_ECHO_OMIT);
	assert(cxd2880_dbg_echo_action(false, false) == CXD2880_DBG_ECHO_NA);
	assert(cxd2880_dbg_echo_action(false, true) == CXD2880_DBG_ECHO_READ);

	test_sfn_fields();

	puts("status formatting tests passed.");
	return 0;
}
