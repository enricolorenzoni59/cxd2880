// SPDX-License-Identifier: GPL-2.0-only
#ifndef CXD2880_TEST_FAKE_IO_H
#define CXD2880_TEST_FAKE_IO_H

#include <string.h>

#include "cxd2880_io.h"

#define CXD2880_TEST_FAKE_BANK 0x100

/*
 * A register file behind struct cxd2880_io: reads return what the test
 * programmed, and fail_at makes the n-th transfer fail so error paths are
 * reachable.
 */
struct fake_io {
	struct cxd2880_io io;
	u8 regs[2][CXD2880_TEST_FAKE_BANK];
	int calls;
	int fail_at;
};

static inline int fake_io_next(struct fake_io *fake)
{
	fake->calls++;
	if (fake->fail_at && fake->calls >= fake->fail_at)
		return -EIO;
	return 0;
}

static inline int fake_io_write_reg(struct cxd2880_io *io,
				    enum cxd2880_io_tgt tgt, u8 addr, u8 data)
{
	struct fake_io *fake = (struct fake_io *)io;
	int ret = fake_io_next(fake);

	if (ret)
		return ret;
	fake->regs[tgt][addr] = data;
	return 0;
}

static inline int fake_io_write_regs(struct cxd2880_io *io,
				     enum cxd2880_io_tgt tgt, u8 addr,
				     const u8 *data, u32 size)
{
	struct fake_io *fake = (struct fake_io *)io;
	int ret = fake_io_next(fake);

	if (ret)
		return ret;
	if ((u32)addr + size > CXD2880_TEST_FAKE_BANK)
		return -EINVAL;
	memcpy(&fake->regs[tgt][addr], data, size);
	return 0;
}

static inline int fake_io_read_regs(struct cxd2880_io *io,
				    enum cxd2880_io_tgt tgt, u8 addr,
				    u8 *data, u32 size)
{
	struct fake_io *fake = (struct fake_io *)io;
	int ret = fake_io_next(fake);

	if (ret)
		return ret;
	if ((u32)addr + size > CXD2880_TEST_FAKE_BANK)
		return -EINVAL;
	memcpy(data, &fake->regs[tgt][addr], size);
	return 0;
}

static inline void fake_io_init(struct fake_io *fake)
{
	memset(fake, 0, sizeof(*fake));
	fake->io.write_reg = fake_io_write_reg;
	fake->io.write_regs = fake_io_write_regs;
	fake->io.read_regs = fake_io_read_regs;
}

static inline void fake_io_set(struct fake_io *fake, enum cxd2880_io_tgt tgt,
			       u8 addr, const u8 *data, u32 size)
{
	memcpy(&fake->regs[tgt][addr], data, size);
}

#endif /* CXD2880_TEST_FAKE_IO_H */
