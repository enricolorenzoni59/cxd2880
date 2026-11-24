// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <limits.h>
#include <stdio.h>

#include "cxd2880_devio_spi.h"

struct spi_transfer {
	u8 command[132];
	u32 command_size;
	u32 reply_size;
};

struct spi_fixture {
	struct cxd2880_spi spi;
	struct cxd2880_io io;
	struct spi_transfer transfers[4];
	u32 count;
	u32 failing_transfer;
	u8 reply_value;
};

static int record_transfer(struct cxd2880_spi *spi, const u8 *command,
			   u32 command_size, u32 reply_size)
{
	struct spi_fixture *fixture = spi->user;
	struct spi_transfer *transfer;

	assert(fixture->count < sizeof(fixture->transfers) /
	       sizeof(fixture->transfers[0]));
	transfer = &fixture->transfers[fixture->count++];
	assert(command_size <= sizeof(transfer->command));
	memcpy(transfer->command, command, command_size);
	transfer->command_size = command_size;
	transfer->reply_size = reply_size;

	return fixture->count == fixture->failing_transfer ? -EIO : 0;
}

static int fake_write(struct cxd2880_spi *spi, const u8 *command, u32 size)
{
	return record_transfer(spi, command, size, 0);
}

static int fake_write_read(struct cxd2880_spi *spi, const u8 *command,
			   u32 command_size, u8 *reply, u32 reply_size)
{
	struct spi_fixture *fixture = spi->user;
	int ret = record_transfer(spi, command, command_size, reply_size);

	if (!ret)
		memset(reply, fixture->reply_value, reply_size);
	return ret;
}

static void init_fixture(struct spi_fixture *fixture)
{
	*fixture = (struct spi_fixture) { 0 };
	fixture->spi.write = fake_write;
	fixture->spi.write_read = fake_write_read;
	fixture->spi.user = fixture;
	fixture->reply_value = 0xa5;
	fixture->io.i2c_address_sys = 0xff;
	fixture->io.i2c_address_demod = 0xff;

	assert(cxd2880_io_spi_create(&fixture->io, &fixture->spi, 1) == 0);
	assert(fixture->io.if_object == &fixture->spi);
	assert(fixture->io.i2c_address_sys == 0);
	assert(fixture->io.i2c_address_demod == 0);
	assert(fixture->io.slave_select == 1);
}

static void expect_transfer(const struct spi_fixture *fixture, u32 index,
			    const u8 *command, u32 command_size, u32 reply_size)
{
	const struct spi_transfer *transfer;

	assert(index < fixture->count);
	transfer = &fixture->transfers[index];
	assert(transfer->command_size == command_size);
	assert(transfer->reply_size == reply_size);
	assert(memcmp(transfer->command, command, command_size) == 0);
}

#define EXPECT_TRANSFER(fixture, index, reply_size, ...)			\
	expect_transfer(fixture, index, (const u8[]) { __VA_ARGS__ },	\
			sizeof((const u8[]) { __VA_ARGS__ }), reply_size)

static void test_sign_conversion(void)
{
	assert(cxd2880_convert2s_complement(37, 0) == 37);
	assert(cxd2880_convert2s_complement(0x80000000u, 32) == INT_MIN);
	assert(cxd2880_convert2s_complement(0, 1) == 0);
	assert(cxd2880_convert2s_complement(1, 1) == -1);
	assert(cxd2880_convert2s_complement(0xcf, 5) == 15);
	assert(cxd2880_convert2s_complement(0x10, 5) == -16);
	assert(cxd2880_convert2s_complement(0x1f, 5) == -1);
	assert(cxd2880_convert2s_complement(0x7fffffffu, 31) == -1);
}

static void test_register_reads(void)
{
	struct spi_fixture fixture;
	u8 data[256] = { 0 };

	init_fixture(&fixture);
	assert(fixture.io.read_regs(&fixture.io, CXD2880_IO_TGT_SYS,
				    0x20, data, 2) == 0);
	EXPECT_TRANSFER(&fixture, 0, 2, 0x0b, 0x20, 2, 0, 0, 0);
	assert(data[0] == 0xa5 && data[1] == 0xa5 && data[2] == 0);

	memset(data, 0, sizeof(data));
	assert(fixture.io.read_regs(&fixture.io, CXD2880_IO_TGT_DMD,
				    0, data, sizeof(data)) == 0);
	EXPECT_TRANSFER(&fixture, 1, 255, 0x0a, 0, 255, 0, 0, 0);
	EXPECT_TRANSFER(&fixture, 2, 1, 0x0a, 255, 1, 0, 0, 0);
	assert(fixture.count == 3);
	for (u32 i = 0; i < sizeof(data); i++)
		assert(data[i] == 0xa5);
}

static void test_register_writes(void)
{
	struct spi_fixture fixture;
	const u8 data[] = { 0x12, 0x34 };
	u8 burst[128];

	init_fixture(&fixture);
	assert(fixture.io.write_regs(&fixture.io, CXD2880_IO_TGT_SYS,
				     0xfe, data, sizeof(data)) == 0);
	EXPECT_TRANSFER(&fixture, 0, 0, 0x0f, 0xfe, 2, 0x12, 0x34, 0);

	assert(fixture.io.write_reg(&fixture.io, CXD2880_IO_TGT_DMD,
				    0x2a, 0x56) == 0);
	EXPECT_TRANSFER(&fixture, 1, 0, 0x0e, 0x2a, 1, 0x56);

	memset(burst, 0x5a, sizeof(burst));
	assert(fixture.io.write_regs(&fixture.io, CXD2880_IO_TGT_DMD,
				     0x80, burst, sizeof(burst)) == 0);
	assert(fixture.count == 3);
	assert(fixture.transfers[2].command_size == sizeof(burst) + 3);
	assert(fixture.transfers[2].command[2] == sizeof(burst));
	assert(memcmp(fixture.transfers[2].command + 3, burst, sizeof(burst)) == 0);
}

static void test_invalid_transfers(void)
{
	struct spi_fixture fixture;
	struct cxd2880_io disconnected;
	u8 data[129] = { 0 };
	const enum cxd2880_io_tgt target = CXD2880_IO_TGT_SYS;

	init_fixture(&fixture);
	disconnected = fixture.io;
	disconnected.if_object = NULL;

	assert(cxd2880_io_spi_create(NULL, &fixture.spi, 0) == -EINVAL);
	assert(cxd2880_io_spi_create(&fixture.io, NULL, 0) == -EINVAL);
	assert(fixture.io.read_regs(NULL, target, 0, data, 1) == -EINVAL);
	assert(fixture.io.read_regs(&disconnected, target, 0, data, 1) == -EINVAL);
	assert(fixture.io.read_regs(&fixture.io, target, 0, NULL, 1) == -EINVAL);
	assert(fixture.io.read_regs(&fixture.io, target, 0xff, data, 2) == -EINVAL);
	assert(fixture.io.write_regs(NULL, target, 0, data, 1) == -EINVAL);
	assert(fixture.io.write_regs(&disconnected, target, 0, data, 1) == -EINVAL);
	assert(fixture.io.write_regs(&fixture.io, target, 0, NULL, 1) == -EINVAL);
	assert(fixture.io.write_regs(&fixture.io, target, 0xff, data, 2) == -EINVAL);
	assert(fixture.io.write_regs(&fixture.io, target, 0, data, sizeof(data)) == -EINVAL);
	assert(fixture.io.read_regs(&fixture.io, target, 0, data, 0) == 0);
	assert(fixture.io.write_regs(&fixture.io, target, 0, data, 0) == 0);
	assert(fixture.count == 0);
}

static void test_modify_register(void)
{
	struct spi_fixture fixture;
	const enum cxd2880_io_tgt target = CXD2880_IO_TGT_DMD;

	init_fixture(&fixture);
	assert(cxd2880_io_common_write_one_reg(NULL, target, 0, 0) == -EINVAL);
	assert(cxd2880_io_set_reg_bits(NULL, target, 0, 0, 0) == -EINVAL);
	assert(cxd2880_io_set_reg_bits(&fixture.io, target, 0x20, 0x33, 0) == 0);
	assert(fixture.count == 0);
	assert(cxd2880_io_set_reg_bits(&fixture.io, target, 0x20, 0x33, 0xff) == 0);
	EXPECT_TRANSFER(&fixture, 0, 0, 0x0e, 0x20, 1, 0x33);
	assert(fixture.count == 1);
	assert(cxd2880_io_set_reg_bits(&fixture.io, target, 0x20, 0x33, 0x0f) == 0);
	EXPECT_TRANSFER(&fixture, 1, 1, 0x0a, 0x20, 1, 0, 0, 0);
	EXPECT_TRANSFER(&fixture, 2, 0, 0x0e, 0x20, 1, 0xa3);
	assert(fixture.count == 3);

	fixture.failing_transfer = 4;
	assert(cxd2880_io_set_reg_bits(&fixture.io, target, 0x20, 0x33, 0x0f) == -EIO);
	EXPECT_TRANSFER(&fixture, 3, 1, 0x0a, 0x20, 1, 0, 0, 0);
	assert(fixture.count == 4);
}

static void test_register_sequence(void)
{
	struct spi_fixture fixture;
	const struct cxd2880_reg_value values[] = {
		{ 0x0a, 0x12 }, { 0x0f, 0x34 }, { 0x23, 0x56 },
	};
	const enum cxd2880_io_tgt target = CXD2880_IO_TGT_SYS;
	const u8 count = sizeof(values) / sizeof(values[0]);

	init_fixture(&fixture);
	assert(cxd2880_io_write_multi_regs(NULL, target, values, count) == -EINVAL);
	assert(cxd2880_io_write_multi_regs(&fixture.io, target, values, count) == 0);
	assert(fixture.count == count);
	EXPECT_TRANSFER(&fixture, 0, 0, 0x0f, 0x0a, 1, 0x12, 0);
	EXPECT_TRANSFER(&fixture, 1, 0, 0x0f, 0x0f, 1, 0x34, 0);
	EXPECT_TRANSFER(&fixture, 2, 0, 0x0f, 0x23, 1, 0x56, 0);

	init_fixture(&fixture);
	fixture.failing_transfer = 2;
	assert(cxd2880_io_write_multi_regs(&fixture.io, target, values, count) == -EIO);
	assert(fixture.count == 2);
	EXPECT_TRANSFER(&fixture, 1, 0, 0x0f, 0x0f, 1, 0x34, 0);
}

void test_tuner_monitors(void);

int main(void)
{
	test_sign_conversion();
	test_register_reads();
	test_register_writes();
	test_invalid_transfers();
	test_modify_register();
	test_register_sequence();
	test_tuner_monitors();
	puts("CXD2880 arithmetic, SPI register I/O and monitor tests passed.");
	return 0;
}
