// SPDX-License-Identifier: GPL-2.0-only
#ifndef CXD2880_TEST_MON_FIXTURE_H
#define CXD2880_TEST_MON_FIXTURE_H

#include <string.h>

#include "cxd2880_tnrdmd_mon.h"
#include "fake_io.h"

/*
 * Two devices (main and sub) with their own register files, so the monitor
 * functions and their _sub variants share one setup.
 */
struct mon_fixture {
	struct cxd2880_tnrdmd dmd;
	struct fake_io fake;
};

static inline void mon_reset(struct mon_fixture *mon, enum cxd2880_dtv_sys sys)
{
	memset(mon, 0, sizeof(*mon));
	fake_io_init(&mon->fake);
	mon->dmd.io = &mon->fake.io;
	mon->dmd.state = CXD2880_TNRDMD_STATE_ACTIVE;
	mon->dmd.sys = sys;
	mon->dmd.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	mon->dmd.chip_id = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
	/* Start from a locked tuning state, as a monitor read would. */
	fake_io_set(&mon->fake, CXD2880_IO_TGT_DMD, 0x10,
		    (const u8[]){ 0x26 }, 1);
	fake_io_set(&mon->fake, CXD2880_IO_TGT_DMD, 0x86,
		    (const u8[]){ 0x01 }, 1);
}

static inline void mon_lock(struct mon_fixture *mon)
{
	fake_io_set(&mon->fake, CXD2880_IO_TGT_DMD, 0x10,
		    (const u8[]){ 0x26 }, 1);
	fake_io_set(&mon->fake, CXD2880_IO_TGT_DMD, 0x86,
		    (const u8[]){ 0x01 }, 1);
}

/* Random but deterministic register contents. */
static inline void mon_fill(struct fake_io *fake, unsigned int seed)
{
	unsigned int state = seed * 2654435761U + 1U;
	unsigned int tgt;
	unsigned int i;

	for (tgt = 0; tgt < 2; tgt++) {
		for (i = 0; i < CXD2880_TEST_FAKE_BANK; i++) {
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			fake->regs[tgt][i] = state & 0xff;
		}
	}
}

static inline int mon_ret_ok(int ret)
{
	return ret == 0 || ret == -EINVAL || ret == -EAGAIN ||
	       ret == -EIO || ret == -ENOTTY;
}

/*
 * Fail every transfer in turn until the call succeeds, then drive the call
 * with a structured register sweep: every address in both banks takes each
 * of a few interesting values. The driver is register driven, so this hits
 * the data-dependent branches a random fill mostly misses.
 */
#define MON_VALUES 6

static inline const u8 *mon_values(void)
{
	static const u8 values[MON_VALUES] = {
		0x00, 0x01, 0x06, 0x07, 0x1f, 0xff,
	};

	return values;
}

#define MON_SWEEP(mon, sys, call)						do {										const u8 *mv_ = mon_values();						int ret_;								int i_;									int tgt_;								int addr_;								int v_;									for (i_ = 1; i_ <= 64; i_++) {							mon_reset(&(mon), (sys));						(mon).fake.fail_at = i_;						ret_ = (call);								if (ret_ == 0)									break;								assert(ret_ < 0);						}									for (tgt_ = 0; tgt_ < 2; tgt_++)						for (addr_ = 0; addr_ < CXD2880_TEST_FAKE_BANK; addr_++) 				for (v_ = 0; v_ < MON_VALUES; v_++) {						mon_reset(&(mon), (sys));						(mon).fake.regs[tgt_][addr_] =							mv_[v_];							ret_ = (call);								assert(mon_ret_ok(ret_));					}						} while (0)

#define MON_SWEEP_PAIR(pair, sys, call)						do {										const u8 *mv_ = mon_values();						int ret_;								int i_;									int tgt_;								int addr_;								int v_;									for (i_ = 1; i_ <= 64; i_++) {							mon_pair_reset(&(pair), (sys));						(pair).sub.fake.fail_at = i_;						ret_ = (call);								if (ret_ == 0)									break;								assert(ret_ < 0);						}									for (tgt_ = 0; tgt_ < 2; tgt_++)						for (addr_ = 0; addr_ < CXD2880_TEST_FAKE_BANK; addr_++) 				for (v_ = 0; v_ < MON_VALUES; v_++) {						mon_pair_reset(&(pair), (sys));						(pair).sub.fake.regs[tgt_][addr_] = 						mv_[v_];							ret_ = (call);								assert(mon_ret_ok(ret_));					}						} while (0)

/*
 * A main device with a sub device, both active. Declared after the macros
 * only because the macros expand where both fixtures exist.
 */
struct mon_pair {
	struct mon_fixture main;
	struct mon_fixture sub;
};


static inline void mon_pair_reset(struct mon_pair *pair,
				  enum cxd2880_dtv_sys sys)
{
	mon_reset(&pair->main, sys);
	mon_reset(&pair->sub, sys);
	pair->main.dmd.diver_mode = CXD2880_TNRDMD_DIVERMODE_MAIN;
	pair->main.dmd.diver_sub = &pair->sub.dmd;
	pair->sub.dmd.diver_mode = CXD2880_TNRDMD_DIVERMODE_SUB;
}

#endif /* CXD2880_TEST_MON_FIXTURE_H */
