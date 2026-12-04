// SPDX-License-Identifier: GPL-2.0-only
#ifndef CXD2880_TEST_FAKE_IO_H
#define CXD2880_TEST_FAKE_IO_H

#include <string.h>

#include "cxd2880_io.h"

#define CXD2880_TEST_FAKE_BANK 0x100
#define CXD2880_TEST_FAKE_BANK_SLOTS 64

struct fake_bank_value {
	u8 bank;
	u8 addr;
	u8 value;
};

/*
 * A register file behind struct cxd2880_io: reads return what the test
 * programmed, and fail_at makes the n-th transfer fail so error paths are
 * reachable. The flat regs[] keep the old behaviour; use_banks selects a
 * bank-aware view for tests that must distinguish, for example, 0x10 in
 * bank 0x0b from 0x10 in bank 0x04.
 */
struct fake_io {
	struct cxd2880_io io;
	u8 regs[2][CXD2880_TEST_FAKE_BANK];
	u8 bank[2];
	struct fake_bank_value banked[2][CXD2880_TEST_FAKE_BANK_SLOTS];
	unsigned int nbanked[2];
	int use_banks;
	int calls;
	int fail_at;
};

static inline void fake_io_set_banked(struct fake_io *fake,
				      enum cxd2880_io_tgt tgt, u8 bank,
				      u8 addr, const u8 *data, u32 size)
{
	u32 i;

	for (i = 0; i < size; i++) {
		unsigned int j;
		struct fake_bank_value *slot = NULL;

		for (j = 0; j < fake->nbanked[tgt]; j++) {
			if (fake->banked[tgt][j].bank == bank &&
			    fake->banked[tgt][j].addr == (u8)(addr + i)) {
				slot = &fake->banked[tgt][j];
				break;
			}
		}
		if (!slot && fake->nbanked[tgt] < CXD2880_TEST_FAKE_BANK_SLOTS)
			slot = &fake->banked[tgt][fake->nbanked[tgt]++];
		if (!slot)
			continue;
		slot->bank = bank;
		slot->addr = (u8)(addr + i);
		slot->value = data[i];
	}
}

static inline int fake_io_banked_read(struct fake_io *fake,
				      enum cxd2880_io_tgt tgt, u8 bank,
				      u8 addr, u8 *data)
{
	unsigned int j;

	for (j = 0; j < fake->nbanked[tgt]; j++) {
		if (fake->banked[tgt][j].bank == bank &&
		    fake->banked[tgt][j].addr == addr) {
			*data = fake->banked[tgt][j].value;
			return 0;
		}
	}
	*data = 0;
	return 0;
}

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
	if (fake->use_banks) {
		if (addr == 0x00)
			fake->bank[tgt] = data;
		else
			fake_io_set_banked(fake, tgt, fake->bank[tgt], addr,
					   &data, 1);
		return 0;
	}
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
	if (fake->use_banks) {
		fake_io_set_banked(fake, tgt, fake->bank[tgt], addr, data,
				   size);
		return 0;
	}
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
	if (fake->use_banks) {
		u32 i;

		for (i = 0; i < size; i++)
			fake_io_banked_read(fake, tgt, fake->bank[tgt],
					    (u8)(addr + i), &data[i]);
		return 0;
	}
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
