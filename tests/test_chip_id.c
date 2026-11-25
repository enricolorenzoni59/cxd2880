// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880_dbg_chip_id.h"

int main(void)
{
	char line[32];

	assert(cxd2880_dbg_chip_id_valid(
		CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X));
	assert(cxd2880_dbg_chip_id_valid(
		CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11));
	assert(!cxd2880_dbg_chip_id_valid(CXD2880_TNRDMD_CHIP_ID_UNKNOWN));
	assert(!cxd2880_dbg_chip_id_valid(0x61));
	assert(!cxd2880_dbg_chip_id_valid(0xff));

	assert(cxd2880_dbg_chip_id_format(
		       line, sizeof(line),
		       CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X) == 17);
	assert(!strcmp(line, "raw=0x62 valid=1\n"));

	assert(cxd2880_dbg_chip_id_format(
		       line, sizeof(line),
		       CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_11) == 17);
	assert(!strcmp(line, "raw=0x6a valid=1\n"));

	assert(cxd2880_dbg_chip_id_format(line, sizeof(line), 0x0f) == 17);
	assert(!strcmp(line, "raw=0x0f valid=0\n"));

	/* The output must fit with the trailing NUL. */
	assert(cxd2880_dbg_chip_id_format(line, 17, 0x62) == -EINVAL);

	puts("chip_id formatting tests passed.");
	return 0;
}
