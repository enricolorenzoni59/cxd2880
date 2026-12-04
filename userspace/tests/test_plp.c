// SPDX-License-Identifier: GPL-2.0
/*
 * DVB-T2 multi-PLP discovery and per-PLP validation, without a mux.
 *
 * The discovery half drives the real Sony monitor entry point through a fake
 * register transport: the L1-post-ok bit, the data-PLP count and the PLP id
 * arrays come from the fake, including the split read above 62 PLPs.
 *
 * The validation half drives cxd2880_plp_walk(), the helper the scan engine
 * uses for every data PLP. It checks that an empty list reports nothing, that
 * a PLP failing its TS-lock check is skipped while the rest are still visited,
 * and that `--plp all` reports every PLP rather than stopping at the first.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_plp.h"
#include "cxd2880_priv.h"
#include "cxd2880_tnrdmd_dvbt2_mon.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define MAX_IDS 128

struct fake_regs {
	u8 l1_post_ok;
	u8 count;
	u8 ids[MAX_IDS];
	u8 bank;
	unsigned int plp_reads;
};

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	struct fake_regs *f = io->user;

	memset(data, 0, size);
	if (tgt != CXD2880_IO_TGT_DMD || size == 0)
		return 0;

	switch (sub) {
	case 0x86:
		data[0] = f->l1_post_ok;
		break;
	case 0xc1:
		data[0] = f->count;
		break;
	case 0xc2: {
		u32 n = f->count > 62 ? 62 : f->count;
		u32 i;

		if (n > size)
			n = size;
		for (i = 0; i < n; i++)
			data[i] = f->ids[i];
		f->plp_reads++;
		break;
	}
	case 0x10:
		if (f->bank == 0x0c && f->count > 62) {
			u32 n = f->count - 62;
			u32 i;

			if (n > size)
				n = size;
			for (i = 0; i < n; i++)
				data[i] = f->ids[62 + i];
			f->plp_reads++;
		}
		break;
	default:
		break;
	}
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	struct fake_regs *f = io->user;

	if (tgt == CXD2880_IO_TGT_DMD && sub == 0x00)
		f->bank = data;
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	(void)io;
	(void)tgt;
	(void)sub;
	(void)data;
	(void)size;
	return 0;
}

static void init_tnr(struct cxd2880_tnrdmd *tnr, struct cxd2880_io *io,
		     struct fake_regs *f)
{
	memset(tnr, 0, sizeof(*tnr));
	memset(io, 0, sizeof(*io));
	memset(f, 0, sizeof(*f));
	io->read_regs = fake_read_regs;
	io->write_reg = fake_write_reg;
	io->write_regs = fake_write_regs;
	io->user = f;
	tnr->io = io;
	tnr->state = CXD2880_TNRDMD_STATE_ACTIVE;
	tnr->sys = CXD2880_DTV_SYS_DVBT2;
	tnr->diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
}

/* Walk callbacks. */
struct probe_log {
	uint16_t plps[16];
	size_t n;
	uint16_t fail_plp;
	uint16_t cancel_plp;
	uint16_t stop_at;
};

struct report_log {
	uint16_t plps[16];
	int locks[16];
	size_t n;
};

struct walk_ctx {
	struct probe_log probe;
	struct report_log report;
};

static int log_probe(void *opaque, uint16_t plp, int *ts_lock)
{
	struct walk_ctx *ctx = opaque;

	if (ctx->probe.n < 16)
		ctx->probe.plps[ctx->probe.n++] = plp;
	if (plp == ctx->probe.cancel_plp)
		return -ECANCELED;
	if (plp == ctx->probe.fail_plp)
		return -EIO;
	*ts_lock = 1;
	return 0;
}

static int log_report(void *opaque, uint16_t plp, int ts_lock)
{
	struct walk_ctx *ctx = opaque;

	if (ctx->report.n < 16) {
		ctx->report.plps[ctx->report.n] = plp;
		ctx->report.locks[ctx->report.n] = ts_lock;
		ctx->report.n++;
	}
	return plp == ctx->probe.stop_at ? 1 : 0;
}

static void test_discovery_multiple(void)
{
	struct cxd2880_tnrdmd tnr;
	struct cxd2880_io io;
	struct fake_regs f;
	u8 ids[256];
	u8 n = 0;

	init_tnr(&tnr, &io, &f);
	f.l1_post_ok = 1;
	f.count = 3;
	f.ids[0] = 0;
	f.ids[1] = 1;
	f.ids[2] = 7;
	memset(ids, 0xaa, sizeof(ids));

	CHECK(cxd2880_tnrdmd_dvbt2_mon_data_plps(&tnr, ids, &n) == 0);
	CHECK(n == 3);
	CHECK(ids[0] == 0 && ids[1] == 1 && ids[2] == 7);
}

static void test_discovery_split(void)
{
	struct cxd2880_tnrdmd tnr;
	struct cxd2880_io io;
	struct fake_regs f;
	u8 ids[256];
	u8 n = 0;
	unsigned int i;

	init_tnr(&tnr, &io, &f);
	f.l1_post_ok = 1;
	f.count = 64;
	for (i = 0; i < f.count; i++)
		f.ids[i] = (u8)(i + 1);

	CHECK(cxd2880_tnrdmd_dvbt2_mon_data_plps(&tnr, ids, &n) == 0);
	CHECK(n == 64);
	for (i = 0; i < 64; i++)
		CHECK(ids[i] == i + 1);
	CHECK(f.plp_reads == 2);
	CHECK(f.bank == 0x0c);
}

static void test_discovery_empty(void)
{
	struct cxd2880_tnrdmd tnr;
	struct cxd2880_io io;
	struct fake_regs f;
	u8 ids[256];
	u8 n = 0;

	init_tnr(&tnr, &io, &f);
	f.l1_post_ok = 1;
	f.count = 0;

	/* The monitor reports an empty L1-post list as -EINVAL. */
	CHECK(cxd2880_tnrdmd_dvbt2_mon_data_plps(&tnr, ids, &n) == -EINVAL);
}

static void test_walk_empty(void)
{
	struct cxd2880_plp_ops ops = { log_probe, log_report };
	struct walk_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plp = 0;

	memset(&ctx, 0, sizeof(ctx));
	CHECK(cxd2880_plp_walk(NULL, 0, &ops, &ctx, 0, &walk) == 0);
	CHECK(walk.plps == 0 && walk.probed == 0 && walk.reported == 0);
	CHECK(ctx.report.n == 0);

	/* A count without a list is a caller bug. */
	CHECK(cxd2880_plp_walk(NULL, 1, &ops, &ctx, 0, &walk) == -EINVAL);
	CHECK(cxd2880_plp_walk(&plp, 1, NULL, &ctx, 0, &walk) == -EINVAL);
}

static void test_walk_reports_all(void)
{
	struct cxd2880_plp_ops ops = { log_probe, log_report };
	struct walk_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plps[] = { 5, 6, 7, 8 };

	memset(&ctx, 0, sizeof(ctx));
	ctx.probe.fail_plp = 0xffff;
	ctx.probe.cancel_plp = 0xffff;
	ctx.probe.stop_at = 0xffff;
	CHECK(cxd2880_plp_walk(plps, 4, &ops, &ctx, 0, &walk) == 0);
	CHECK(walk.plps == 4 && walk.probed == 4 && walk.locked == 4);
	CHECK(walk.reported == 4 && walk.failed == 0);
	CHECK(ctx.report.n == 4);
	CHECK(ctx.report.plps[0] == 5 && ctx.report.plps[3] == 8);
	CHECK(ctx.report.locks[0] == 1 && ctx.report.locks[3] == 1);
}

struct lock_ctx {
	uint16_t unlocked;
	uint16_t seen[8];
	int locks[8];
	size_t n;
	size_t reported;
};

static int lock_probe(void *opaque, uint16_t plp, int *ts_lock)
{
	struct lock_ctx *ctx = opaque;

	if (ctx->n < 8) {
		ctx->seen[ctx->n++] = plp;
	}
	*ts_lock = plp != ctx->unlocked;
	return 0;
}

static int count_report(void *opaque, uint16_t plp, int ts_lock)
{
	struct lock_ctx *ctx = opaque;

	(void)plp;
	(void)ts_lock;
	ctx->reported++;
	return 0;
}

static void test_walk_no_ts_lock(void)
{
	struct cxd2880_plp_ops ops = { lock_probe, count_report };
	struct lock_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plps[] = { 0, 1, 2 };

	memset(&ctx, 0, sizeof(ctx));
	ctx.unlocked = 1;
	CHECK(cxd2880_plp_walk(plps, 3, &ops, &ctx, 1, &walk) == 0);
	CHECK(ctx.n == 3); /* every PLP was tried */
	CHECK(ctx.reported == 2); /* PLP 1 failed the TS-lock check */
	CHECK(walk.locked == 2);
	CHECK(walk.skipped_unlocked == 1);
	CHECK(walk.reported == 2);
}

static void test_walk_probe_failure(void)
{
	struct cxd2880_plp_ops ops = { log_probe, log_report };
	struct walk_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plps[] = { 0, 1, 2 };

	memset(&ctx, 0, sizeof(ctx));
	ctx.probe.fail_plp = 1;
	ctx.probe.cancel_plp = 0xffff;
	ctx.probe.stop_at = 0xffff;
	CHECK(cxd2880_plp_walk(plps, 3, &ops, &ctx, 0, &walk) == 0);
	CHECK(walk.failed == 1);
	CHECK(ctx.report.n == 2);
	CHECK(ctx.report.plps[0] == 0 && ctx.report.plps[1] == 2);
}

static void test_walk_cancel(void)
{
	struct cxd2880_plp_ops ops = { log_probe, log_report };
	struct walk_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plps[] = { 0, 1, 2 };

	memset(&ctx, 0, sizeof(ctx));
	ctx.probe.fail_plp = 0xffff;
	ctx.probe.cancel_plp = 1;
	ctx.probe.stop_at = 0xffff;
	CHECK(cxd2880_plp_walk(plps, 3, &ops, &ctx, 0, &walk) == -ECANCELED);
}

static void test_walk_report_stops(void)
{
	struct cxd2880_plp_ops ops = { log_probe, log_report };
	struct walk_ctx ctx;
	struct cxd2880_plp_walk walk;
	uint16_t plps[] = { 0, 1, 2 };

	memset(&ctx, 0, sizeof(ctx));
	ctx.probe.fail_plp = 0xffff;
	ctx.probe.cancel_plp = 0xffff;
	ctx.probe.stop_at = 1;
	CHECK(cxd2880_plp_walk(plps, 3, &ops, &ctx, 0, &walk) == 0);
	CHECK(walk.stopped == 1);
	CHECK(walk.reported == 2);
	CHECK(ctx.report.n == 2);
}

int main(void)
{
	test_discovery_multiple();
	test_discovery_split();
	test_discovery_empty();
	test_walk_empty();
	test_walk_reports_all();
	test_walk_no_ts_lock();
	test_walk_probe_failure();
	test_walk_cancel();
	test_walk_report_stops();

	if (failures) {
		fprintf(stderr, "plp: %d failure(s)\n", failures);
		return 1;
	}
	printf("ok: plp\n");
	return 0;
}
