// SPDX-License-Identifier: GPL-2.0-only
#ifdef __KERNEL__
#include <kunit/test.h>
#include <linux/module.h>
#include <linux/slab.h>

typedef struct kunit test_context;
#define EXPECT_EQ(context, actual, expected) \
	KUNIT_EXPECT_EQ(context, actual, expected)
#else
#include <assert.h>
#include <stdbool.h>

typedef void test_context;
#define EXPECT_EQ(context, actual, expected) do { \
	(void)(context); \
	assert((actual) == (expected)); \
} while (0)
#endif

#include "cxd2880_tnrdmd_mon.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

struct monitor_transfer {
	bool read;
	enum cxd2880_io_tgt target;
	u8 address;
	u8 length;
	u8 bytes[2];
};

static const struct monitor_transfer rf_transfers[] = {
	{ false, CXD2880_IO_TGT_DMD, 0x00, 1, { 0x00 } },
	{ false, CXD2880_IO_TGT_DMD, 0x10, 1, { 0x01 } },
	{ false, CXD2880_IO_TGT_SYS, 0x00, 1, { 0x10 } },
	{ false, CXD2880_IO_TGT_SYS, 0x5b, 2, { 0x80, 0x00 } },
	{ false, CXD2880_IO_TGT_SYS, 0x00, 1, { 0x1a } },
	{ true, CXD2880_IO_TGT_SYS, 0x15, 2, { 0x00, 0x00 } },
	{ true, CXD2880_IO_TGT_SYS, 0x11, 2, { 0xd0, 0x00 } },
	{ false, CXD2880_IO_TGT_DMD, 0x00, 1, { 0x00 } },
	{ false, CXD2880_IO_TGT_DMD, 0x10, 1, { 0x00 } },
};

static const struct monitor_transfer cpu_transfers[] = {
	{ false, CXD2880_IO_TGT_SYS, 0x00, 1, { 0x1a } },
	{ true, CXD2880_IO_TGT_SYS, 0x15, 2, { 0x12, 0x34 } },
};

struct monitor_fixture {
	struct cxd2880_tnrdmd device;
	struct cxd2880_io io;
	test_context *test;
	const struct monitor_transfer *script;
	unsigned int transfer_count;
	unsigned int position;
	unsigned int fail_at;
};

static const struct monitor_transfer *
next_transfer(struct monitor_fixture *fixture, bool read,
	      enum cxd2880_io_tgt target, u8 address, u32 length)
{
	const struct monitor_transfer *transfer;

	EXPECT_EQ(fixture->test, fixture->position < fixture->transfer_count, true);
	if (fixture->position >= fixture->transfer_count)
		return NULL;

	transfer = &fixture->script[fixture->position++];
	EXPECT_EQ(fixture->test, transfer->read, read);
	EXPECT_EQ(fixture->test, transfer->target, target);
	EXPECT_EQ(fixture->test, transfer->address, address);
	EXPECT_EQ(fixture->test, transfer->length, length);
	if (transfer->read != read || transfer->target != target ||
	    transfer->address != address || transfer->length != length)
		return NULL;

	return transfer;
}

static int monitor_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt target,
			      u8 address, const u8 *data, u32 length)
{
	struct monitor_fixture *fixture = io->user;
	const struct monitor_transfer *transfer =
		next_transfer(fixture, false, target, address, length);

	if (!transfer)
		return -EINVAL;
	EXPECT_EQ(fixture->test, memcmp(data, transfer->bytes, length), 0);
	return fixture->position == fixture->fail_at ? -EIO : 0;
}

static int monitor_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt target,
			     u8 address, u8 value)
{
	return monitor_write_regs(io, target, address, &value, 1);
}

static int monitor_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt target,
			     u8 address, u8 *data, u32 length)
{
	struct monitor_fixture *fixture = io->user;
	const struct monitor_transfer *transfer =
		next_transfer(fixture, true, target, address, length);

	if (!transfer)
		return -EINVAL;
	if (fixture->position == fixture->fail_at)
		return -EIO;
	memcpy(data, transfer->bytes, length);
	return 0;
}

static void setup_monitor(struct monitor_fixture *fixture, test_context *test,
			  const struct monitor_transfer *script, unsigned int count)
{
	memset(fixture, 0, sizeof(*fixture));
	fixture->test = test;
	fixture->script = script;
	fixture->transfer_count = count;
	fixture->io.user = fixture;
	fixture->io.read_regs = monitor_read_regs;
	fixture->io.write_reg = monitor_write_reg;
	fixture->io.write_regs = monitor_write_regs;
	fixture->device.io = &fixture->io;
	fixture->device.state = CXD2880_TNRDMD_STATE_ACTIVE;
}

static int compensate_rf_level(struct cxd2880_tnrdmd *device, int *level)
{
	(void)device;
	*level += 125;
	return 0;
}

static void test_rf_level(test_context *test)
{
	struct monitor_fixture fixture;
	int level = 0;

	setup_monitor(&fixture, test, rf_transfers, COUNT(rf_transfers));
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(&fixture.device, &level), 0);
	EXPECT_EQ(test, level, -48000);
	EXPECT_EQ(test, fixture.position, fixture.transfer_count);

	fixture.position = 0;
	fixture.device.rf_lvl_cmpstn = compensate_rf_level;
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(&fixture.device, &level), 0);
	EXPECT_EQ(test, level, -47875);
	EXPECT_EQ(test, fixture.position, fixture.transfer_count);
}

static void test_rf_transfer_failures(test_context *test)
{
	struct monitor_fixture fixture;
	struct monitor_transfer busy[6];
	unsigned int i;
	int level = 0;

	for (i = 1; i <= COUNT(rf_transfers); i++) {
		setup_monitor(&fixture, test, rf_transfers, COUNT(rf_transfers));
		fixture.fail_at = i;
		EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(&fixture.device, &level),
			  -EIO);
		EXPECT_EQ(test, fixture.position, i);
	}

	memcpy(busy, rf_transfers, sizeof(busy));
	busy[COUNT(busy) - 1].bytes[1] = 1;
	setup_monitor(&fixture, test, busy, COUNT(busy));
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(&fixture.device, &level), -EINVAL);
	EXPECT_EQ(test, fixture.position, fixture.transfer_count);

	fixture.device.state = CXD2880_TNRDMD_STATE_SLEEP;
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(&fixture.device, &level), -EINVAL);
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl(NULL, &level), -EINVAL);
}

static void test_cpu_status(test_context *test)
{
	struct monitor_fixture fixture;
	unsigned int i;
	u16 status = 0;

	setup_monitor(&fixture, test, cpu_transfers, COUNT(cpu_transfers));
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status(&fixture.device, &status),
		  0);
	EXPECT_EQ(test, status, 0x1234);
	EXPECT_EQ(test, fixture.position, fixture.transfer_count);
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status(&fixture.device, NULL),
		  -EINVAL);

	for (i = 1; i <= COUNT(cpu_transfers); i++) {
		setup_monitor(&fixture, test, cpu_transfers, COUNT(cpu_transfers));
		fixture.fail_at = i;
		EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status(&fixture.device,
								     &status),
			  -EIO);
		EXPECT_EQ(test, fixture.position, i);
	}
}

static void test_monitor_diversity(test_context *test)
{
	struct monitor_fixture secondary;
#ifdef __KERNEL__
	struct cxd2880_tnrdmd *primary = kunit_kzalloc(test, sizeof(*primary), GFP_KERNEL);
#else
	struct cxd2880_tnrdmd primary_storage = { 0 };
	struct cxd2880_tnrdmd *primary = &primary_storage;
#endif
	int level = 0;
	u16 status = 0;

#ifdef __KERNEL__
	KUNIT_ASSERT_NOT_NULL(test, primary);
#endif

	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl_sub(NULL, &level), -EINVAL);
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status_sub(NULL, &status),
		  -EINVAL);
	primary->diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl_sub(primary, &level), -EINVAL);
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status_sub(primary, &status),
		  -EINVAL);

	primary->diver_mode = CXD2880_TNRDMD_DIVERMODE_MAIN;
	primary->diver_sub = &secondary.device;
	setup_monitor(&secondary, test, rf_transfers, COUNT(rf_transfers));
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_rf_lvl_sub(primary, &level), 0);
	EXPECT_EQ(test, level, -48000);
	EXPECT_EQ(test, secondary.position, secondary.transfer_count);

	setup_monitor(&secondary, test, cpu_transfers, COUNT(cpu_transfers));
	EXPECT_EQ(test, cxd2880_tnrdmd_mon_internal_cpu_status_sub(primary, &status),
		  0);
	EXPECT_EQ(test, status, 0x1234);
	EXPECT_EQ(test, secondary.position, secondary.transfer_count);
}

#ifdef __KERNEL__
static struct kunit_case monitor_cases[] = {
	KUNIT_CASE(test_rf_level),
	KUNIT_CASE(test_rf_transfer_failures),
	KUNIT_CASE(test_cpu_status),
	KUNIT_CASE(test_monitor_diversity),
	{}
};

static struct kunit_suite monitor_suite = {
	.name = "cxd2880-monitor",
	.test_cases = monitor_cases,
};

kunit_test_suite(monitor_suite);

MODULE_LICENSE("GPL");
#else
void test_tuner_monitors(void)
{
	test_rf_level(NULL);
	test_rf_transfer_failures(NULL);
	test_cpu_status(NULL);
	test_monitor_diversity(NULL);
}
#endif
