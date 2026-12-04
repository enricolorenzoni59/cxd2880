// SPDX-License-Identifier: GPL-2.0
/*
 * Recovery from a tuner left off by a failed power-on.
 *
 * The fake transport reports SYS 0x2b=1 (power requested) and SYS 0x2a=3
 * (still off), the state seen on rpi251 after a failed power-on. The helper
 * must write 0x2b=1 and then 0x2a=0, which makes the tuner lock again.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_priv.h"

static int failures;
static int power_reg = 0x03;
static int request_reg = 0x01;
static int wrote_power_on;
static int wrote_request_on;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	(void)io;
	memset(data, 0, size);
	if (tgt != CXD2880_IO_TGT_SYS || size < 1)
		return 0;
	if (sub == 0x2a)
		data[0] = (u8)power_reg;
	else if (sub == 0x2b)
		data[0] = (u8)request_reg;
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	(void)io;
	if (tgt != CXD2880_IO_TGT_SYS)
		return 0;
	if (sub == 0x2a) {
		power_reg = data;
		wrote_power_on = (data == 0x00);
	} else if (sub == 0x2b) {
		request_reg = data;
		wrote_request_on = (data == 0x01);
	}
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	if (size == 1)
		return fake_write_reg(io, tgt, sub, data[0]);
	return 0;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->io.read_regs = fake_read_regs;
	dev->io.write_reg = fake_write_reg;
	dev->io.write_regs = fake_write_regs;
}

int main(void)
{
	struct cxd2880_dev dev;

	/* Stuck off: 0x2b requests power, 0x2a still says off. */
	init_dev(&dev);
	power_reg = 0x03;
	request_reg = 0x01;
	wrote_power_on = wrote_request_on = 0;
	CHECK(cxd2880_fix_tuner_power(&dev) == 0);
	CHECK(wrote_power_on);
	CHECK(wrote_request_on);
	CHECK(power_reg == 0x00);
	CHECK(request_reg == 0x01);

	/* Already on: no writes at all. */
	init_dev(&dev);
	power_reg = 0x00;
	request_reg = 0x01;
	wrote_power_on = wrote_request_on = 0;
	CHECK(cxd2880_fix_tuner_power(&dev) == 0);
	CHECK(!wrote_power_on);
	CHECK(!wrote_request_on);
	CHECK(power_reg == 0x00);
	CHECK(request_reg == 0x01);

	/*
	 * Legitimately powered off: 0x2a=0x03 and 0x2b=0x00. Let the core
	 * perform its normal power-on sequence instead of forcing the rail.
	 */
	init_dev(&dev);
	power_reg = 0x03;
	request_reg = 0x00;
	wrote_power_on = wrote_request_on = 0;
	CHECK(cxd2880_fix_tuner_power(&dev) == 0);
	CHECK(!wrote_power_on);
	CHECK(!wrote_request_on);
	CHECK(power_reg == 0x03);
	CHECK(request_reg == 0x00);

	if (failures) {
		fprintf(stderr, "power: %d failure(s)\n", failures);
		return 1;
	}
	printf("ok: power\n");
	return 0;
}
