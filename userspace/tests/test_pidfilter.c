// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the PID filter, including the host-side fallback for more
 * than 16 PIDs.
 *
 * The register transport is an in-memory model and the SPI transport returns
 * synthetic TS packets from a PID sequence. That lets cxd2880_read_ts() run
 * end to end without a tuner and exercises the compaction and the counters.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cxd2880.h"
#include "cxd2880_io.h"
#include "cxd2880_priv.h"
#include "cxd2880_spidev.h"
#include "cxd2880_tnrdmd.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define TGT_COUNT 2
#define MAX_SEQ 1300

static u8 fake_mem[TGT_COUNT][256][256];
static int fake_bank[TGT_COUNT];
static int fake_fail;
static int fake_info_fail;
static int fake_read_fail;
static int fake_status_calls;
static int fake_data_calls;
static size_t fake_data_pkts[8];

static uint16_t seq[MAX_SEQ];
static size_t seq_len;
static size_t seq_pos;

static int tgt_index(enum cxd2880_io_tgt tgt)
{
	return tgt == CXD2880_IO_TGT_DMD ? 1 : 0;
}

static void fake_reset(void)
{
	memset(fake_mem, 0, sizeof(fake_mem));
	memset(fake_bank, 0, sizeof(fake_bank));
	fake_fail = 0;
	fake_info_fail = 0;
	fake_read_fail = 0;
	fake_status_calls = 0;
	fake_data_calls = 0;
	memset(fake_data_pkts, 0, sizeof(fake_data_pkts));
	seq_len = 0;
	seq_pos = 0;
}

static int fake_read_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 *data, u32 size)
{
	int t = tgt_index(tgt);
	u32 i;

	(void)io;
	if (tgt == CXD2880_IO_TGT_SYS && sub == 0xfd && size >= 1) {
		data[0] = CXD2880_TNRDMD_CHIP_ID_CXD2880_ES1_0X;
		return 0;
	}
	for (i = 0; i < size; i++)
		data[i] = fake_mem[t][fake_bank[t]][(u8)(sub + i)];
	return 0;
}

static int fake_write_regs(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			   u8 sub, const u8 *data, u32 size)
{
	int t = tgt_index(tgt);
	u32 i;

	(void)io;
	if (fake_fail)
		return -EIO;
	for (i = 0; i < size; i++)
		fake_mem[t][fake_bank[t]][(u8)(sub + i)] = data[i];
	return 0;
}

static int fake_write_reg(struct cxd2880_io *io, enum cxd2880_io_tgt tgt,
			  u8 sub, u8 data)
{
	int t = tgt_index(tgt);

	(void)io;
	if (fake_fail)
		return -EIO;
	if (sub == 0x00)
		fake_bank[t] = data;
	else
		fake_mem[t][fake_bank[t]][sub] = data;
	return 0;
}

static int fake_spi_write(struct cxd2880_spi *spi, const u8 *data, u32 size)
{
	(void)spi;
	(void)data;
	(void)size;
	return fake_fail ? -EIO : 0;
}

static int fake_spi_write_read(struct cxd2880_spi *spi, const u8 *tx,
			       u32 tx_size, u8 *rx, u32 rx_size)
{
	(void)spi;
	if (fake_info_fail && tx_size == 1 && tx[0] == 0x20)
		return -EIO;
	if (fake_read_fail && tx_size == 3 && tx[0] == 0x10)
		return -EIO;
	if (tx_size == 1 && tx[0] == 0x20) {
		size_t left = seq_len - seq_pos;

		fake_status_calls++;
		if (rx_size < 2)
			return -EINVAL;
		rx[0] = (u8)((left >> 8) & 0x07);
		rx[1] = (u8)(left & 0xff);
		return 0;
	}
	if (tx_size == 3 && tx[0] == 0x10) {
		size_t want = ((size_t)tx[1] << 8) | tx[2];
		size_t i, n = rx_size / 188;

		if (fake_data_calls < 8)
			fake_data_pkts[fake_data_calls] = want;
		fake_data_calls++;
		if (n > want)
			n = want;
		if (n > seq_len - seq_pos)
			n = seq_len - seq_pos;
		for (i = 0; i < n; i++) {
			u8 *pkt = rx + i * 188;
			uint16_t pid = seq[seq_pos + i];

			memset(pkt, 0xff, 188);
			pkt[0] = 0x47;
			pkt[1] = (u8)((pid >> 8) & 0x1f);
			pkt[2] = (u8)(pid & 0xff);
		}
		seq_pos += n;
		return 0;
	}
	return -EINVAL;
}

static void init_dev(struct cxd2880_dev *dev)
{
	memset(dev, 0, sizeof(*dev));
	dev->sp.fd = -1;
	dev->sp.max_xfer = 1u << 18;
	dev->sp.spi.write = fake_spi_write;
	dev->sp.spi.write_read = fake_spi_write_read;
	dev->io.read_regs = fake_read_regs;
	dev->io.write_regs = fake_write_regs;
	dev->io.write_reg = fake_write_reg;
	dev->tnr.io = &dev->io;
	dev->tnr.diver_mode = CXD2880_TNRDMD_DIVERMODE_SINGLE;
	dev->tnr.create_param.ts_output_if = CXD2880_TNRDMD_TSOUT_IF_SPI;
	dev->tnr.state = CXD2880_TNRDMD_STATE_SLEEP;
	dev->ts_started = 1;
}

static const struct cxd2880_pid_count *find_pid(const struct cxd2880_pid_stats *st,
						uint16_t pid)
{
	size_t i;

	for (i = 0; i < st->count; i++) {
		if (st->pid[i].pid == pid)
			return &st->pid[i];
	}
	return NULL;
}

static void fill_pids(uint16_t *pids, size_t count, uint16_t first)
{
	size_t i;

	for (i = 0; i < count; i++)
		pids[i] = (uint16_t)(first + i);
}

static size_t run_read(struct cxd2880_dev *dev, u8 *buf, size_t max_pkts)
{
	ssize_t n = cxd2880_read_ts(dev, buf, max_pkts * 188, 0);

	CHECK(n >= 0);
	if (n < 0)
		return 0;
	CHECK((size_t)n % 188 == 0);
	return (size_t)n / 188;
}

static void check_software_positive(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_pid_stats st;
	uint16_t pids[20];
	u8 buf[64 * 188];
	size_t n, i;

	fake_reset();
	init_dev(&dev);

	/* 20 PIDs, more than the 16 hardware slots. */
	fill_pids(pids, 20, 0x100);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 20, 0) == 0);

	/* The hardware must be in pass-all (negative filter on the null PID). */
	CHECK(fake_mem[1][0][0x50] == 0x01);
	CHECK((fake_mem[1][0][0x51] & 0x20) != 0);
	CHECK((fake_mem[1][0][0x51] & 0x1f) == 0x1f);
	CHECK(fake_mem[1][0][0x52] == 0xff);

	/* Half matching packets, half not. */
	seq[0] = 0x100; seq[1] = 0x200;
	seq[2] = 0x101; seq[3] = 0x201;
	seq[4] = 0x102; seq[5] = 0x202;
	seq[6] = 0x113; seq[7] = 0x300;
	seq_len = 8;
	seq_pos = 0;

	n = run_read(&dev, buf, 64);
	CHECK(n == 4);
	CHECK(((uint16_t)(((buf[0 * 188 + 1] & 0x1f) << 8) |
			 buf[0 * 188 + 2])) == 0x100);
	CHECK(((uint16_t)(((buf[1 * 188 + 1] & 0x1f) << 8) |
			 buf[1 * 188 + 2])) == 0x101);
	CHECK(((uint16_t)(((buf[2 * 188 + 1] & 0x1f) << 8) |
			 buf[2 * 188 + 2])) == 0x102);
	CHECK(((uint16_t)(((buf[3 * 188 + 1] & 0x1f) << 8) |
			 buf[3 * 188 + 2])) == 0x113);

	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.filter_active == 1);
	CHECK(st.negative == 0);
	CHECK(st.software == 1);
	CHECK(st.count == 20);
	CHECK(st.total_packets == 4);
	CHECK(st.total_bytes == 4 * 188);
	CHECK(st.dropped_packets == 4);
	CHECK(st.dropped_bytes == 4 * 188);
	for (i = 0; i < 20; i++) {
		const struct cxd2880_pid_count *c = find_pid(&st, pids[i]);

		CHECK(c != NULL);
		if (i < 3 || i == 19) {
			CHECK(c && c->packets == 1);
			CHECK(c && c->bytes == 188);
		} else {
			CHECK(c && c->packets == 0);
		}
	}

	/* Setting the filter again resets the counters. */
	CHECK(cxd2880_set_pid_filter(&dev, pids, 20, 0) == 0);
	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.total_packets == 0);
	CHECK(st.dropped_packets == 0);
	CHECK(st.pid[0].packets == 0);
}

static void check_software_negative(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_pid_stats st;
	uint16_t pids[17];
	u8 buf[32 * 188];
	size_t n;

	fake_reset();
	init_dev(&dev);

	fill_pids(pids, 17, 0x100);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 17, 1) == 0);

	seq[0] = 0x100;	/* dropped */
	seq[1] = 0x200;	/* kept */
	seq[2] = 0x110;	/* dropped */
	seq[3] = 0x201;	/* kept */
	seq_len = 4;
	seq_pos = 0;

	n = run_read(&dev, buf, 32);
	CHECK(n == 2);
	CHECK(((uint16_t)(((buf[0 * 188 + 1] & 0x1f) << 8) |
			 buf[0 * 188 + 2])) == 0x200);
	CHECK(((uint16_t)(((buf[1 * 188 + 1] & 0x1f) << 8) |
			 buf[1 * 188 + 2])) == 0x201);

	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.negative == 1);
	CHECK(st.software == 1);
	CHECK(st.total_packets == 2);
	CHECK(st.dropped_packets == 2);
	/* The listed PIDs count the packets the host dropped. */
	CHECK(find_pid(&st, 0x100) && find_pid(&st, 0x100)->packets == 1);
	CHECK(find_pid(&st, 0x110) && find_pid(&st, 0x110)->packets == 1);
	CHECK(find_pid(&st, 0x101) && find_pid(&st, 0x101)->packets == 0);
}

static void check_hardware_path(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_pid_stats st;
	struct cxd2880_ts_pid_filter filter;
	uint16_t pids[3];
	u8 buf[16 * 188];
	size_t n;

	fake_reset();
	init_dev(&dev);

	fill_pids(pids, 3, 0x100);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 3, 0) == 0);
	/* Positive hardware filter in the first three slots. */
	CHECK(fake_mem[1][0][0x50] == 0x00);
	CHECK((fake_mem[1][0][0x51] & 0x3f) == 0x21);
	CHECK(fake_mem[1][0][0x52] == 0x00);

	CHECK(cxd2880_get_pid_filter(&dev, &filter) == 0);
	CHECK(filter.negative == 0);
	CHECK(filter.count == 3);
	CHECK(filter.pid[0].pid == 0x100);
	CHECK(filter.pid[2].pid == 0x102);

	seq[0] = 0x100;
	seq[1] = 0x101;
	seq[2] = 0x102;
	seq_len = 3;
	seq_pos = 0;

	n = run_read(&dev, buf, 16);
	CHECK(n == 3);

	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.filter_active == 1);
	CHECK(st.software == 0);
	CHECK(st.total_packets == 3);
	CHECK(st.dropped_packets == 0);
	CHECK(find_pid(&st, 0x100) && find_pid(&st, 0x100)->packets == 1);

	/* Clearing resets the filter and the counters. */
	CHECK(cxd2880_clear_pid_filter(&dev) == 0);
	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.filter_active == 0);
	CHECK(st.total_packets == 0);
}

static void check_rollback(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_pid_stats st;
	uint16_t pids[20];
	uint16_t small[3];

	fake_reset();
	init_dev(&dev);

	fill_pids(pids, 20, 0x100);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 20, 0) == 0);

	/* A failed hardware write must leave the previous filter intact. */
	fake_fail = 1;
	fill_pids(small, 3, 0x300);
	CHECK(cxd2880_set_pid_filter(&dev, small, 3, 0) == -EIO);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 17, 1) == -EIO);
	fake_fail = 0;

	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.filter_active == 1);
	CHECK(st.software == 1);
	CHECK(st.negative == 0);
	CHECK(st.count == 20);
	CHECK(st.pid[0].pid == 0x100);
}

static void check_limits(void)
{
	struct cxd2880_dev dev;
	uint16_t pids[CXD2880_TS_SW_PIDS_MAX + 1];

	fake_reset();
	init_dev(&dev);

	fill_pids(pids, CXD2880_TS_SW_PIDS_MAX, 0);
	CHECK(cxd2880_set_pid_filter(&dev, pids, CXD2880_TS_SW_PIDS_MAX,
				     0) == 0);
	CHECK(cxd2880_set_pid_filter(&dev, pids, CXD2880_TS_SW_PIDS_MAX + 1,
				     0) == -E2BIG);

	pids[0] = 0x2000;
	CHECK(cxd2880_set_pid_filter(&dev, pids, 1, 0) == -ERANGE);
	CHECK(cxd2880_set_pid_filter(NULL, pids, 1, 0) == -EINVAL);
	CHECK(cxd2880_set_pid_filter(&dev, NULL, 1, 0) == -EINVAL);
	CHECK(cxd2880_get_pid_stats(NULL, NULL) == -EINVAL);
}

static void check_cancel(void)
{
	struct cxd2880_dev dev;
	u8 buf[4 * 188];

	fake_reset();
	init_dev(&dev);
	dev.ts_started = 1;

	cxd2880_cancel(&dev);
	CHECK(dev.cancel == 1);
	CHECK(cxd2880_read_ts(&dev, buf, sizeof(buf), 0) == -ECANCELED);

	/* The scan alias drives the same flag. */
	dev.cancel = 0;
	cxd2880_scan_cancel(&dev);
	CHECK(dev.cancel == 1);
	CHECK(cxd2880_read_ts(&dev, buf, sizeof(buf), 0) == -ECANCELED);

	cxd2880_cancel(NULL);
	cxd2880_scan_cancel(NULL);
}

static void check_transfer_errors(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_stats st;
	u8 buf[4 * 188];

	fake_reset();
	init_dev(&dev);
	dev.ts_started = 1;

	/* The info read fails, so the TS info counter moves. */
	fake_info_fail = 1;
	CHECK(cxd2880_read_ts(&dev, buf, sizeof(buf), 0) == -EIO);
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(st.info_errors == 1);
	CHECK(st.read_errors == 0);
	CHECK(dev.bus_error == -EIO);

	/* One packet is advertised, then the data read fails. */
	dev.bus_error = 0;	/* a recovered bus, as recover_bus() clears it */
	fake_info_fail = 0;
	seq[0] = 0x100;
	seq_len = 1;
	seq_pos = 0;
	fake_read_fail = 1;
	CHECK(cxd2880_read_ts(&dev, buf, sizeof(buf), 0) == -EIO);
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(st.info_errors == 1);
	CHECK(st.read_errors == 1);
	CHECK(dev.bus_error == -EIO);
}

/*
 * The spidev buffer is 4 KiB on kernels without SPI_IOC_WR_BUFSIZ, which is
 * 21 packets per transfer. A backlog larger than that must still drain in one
 * call: one status poll, then consecutive transfer-sized blocks.
 */
static void check_drain_blocks(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_ts_stats st;
	u8 buf[100 * 188];
	ssize_t n;
	size_t i;

	fake_reset();
	init_dev(&dev);
	dev.sp.max_xfer = 4096;
	for (i = 0; i < 50; i++)
		seq[i] = (uint16_t)(0x100 + i);
	seq_len = 50;
	seq_pos = 0;

	n = cxd2880_read_ts(&dev, buf, sizeof(buf), 0);
	CHECK(n == (ssize_t)(50 * 188));
	CHECK(seq_pos == 50);
	CHECK(fake_status_calls == 1);
	CHECK(fake_data_calls == 3);
	CHECK(fake_data_pkts[0] == 21);
	CHECK(fake_data_pkts[1] == 21);
	CHECK(fake_data_pkts[2] == 8);
	for (i = 0; i < 50; i++) {
		uint16_t pid = (uint16_t)(((buf[i * 188 + 1] & 0x1f) << 8) |
					  buf[i * 188 + 2]);

		CHECK(pid == (uint16_t)(0x100 + i));
	}
	CHECK(cxd2880_get_ts_stats(&dev, &st) == 0);
	CHECK(st.packets == 50);
	CHECK(st.bytes == 50 * 188);
	CHECK(st.max_backlog == 50);
}

static void check_drain_budget(void)
{
	struct cxd2880_dev dev;
	u8 buf[100 * 188];
	ssize_t n;
	size_t i;

	fake_reset();
	init_dev(&dev);
	dev.sp.max_xfer = 4096;
	for (i = 0; i < 50; i++)
		seq[i] = (uint16_t)(0x100 + i);
	seq_len = 50;
	seq_pos = 0;

	/* The caller's buffer caps the drain, not the transfer size. */
	n = cxd2880_read_ts(&dev, buf, 30 * 188, 0);
	CHECK(n == (ssize_t)(30 * 188));
	CHECK(seq_pos == 30);
	CHECK(fake_status_calls == 1);
	CHECK(fake_data_calls == 2);
	CHECK(fake_data_pkts[0] == 21);
	CHECK(fake_data_pkts[1] == 9);

	n = cxd2880_read_ts(&dev, buf, 30 * 188, 0);
	CHECK(n == (ssize_t)(20 * 188));
	CHECK(seq_pos == 50);
	CHECK(fake_status_calls == 2);
	CHECK(fake_data_calls == 3);
	CHECK(fake_data_pkts[2] == 20);
}

static void check_drain_filtered(void)
{
	struct cxd2880_dev dev;
	struct cxd2880_pid_stats st;
	uint16_t pids[20];
	u8 buf[100 * 188];
	ssize_t n;
	size_t i;

	fake_reset();
	init_dev(&dev);
	dev.sp.max_xfer = 4096;

	fill_pids(pids, 20, 0x100);
	CHECK(cxd2880_set_pid_filter(&dev, pids, 20, 0) == 0);
	for (i = 0; i < 50; i++)
		seq[i] = (i % 2 == 0) ? (uint16_t)(0x100 + (i / 2) % 20) :
					(uint16_t)(0x300 + i);
	seq_len = 50;
	seq_pos = 0;

	n = cxd2880_read_ts(&dev, buf, sizeof(buf), 0);
	CHECK(n == (ssize_t)(25 * 188));
	CHECK(seq_pos == 50);
	CHECK(fake_status_calls == 1);
	CHECK(fake_data_calls == 3);
	for (i = 0; i < 25; i++) {
		uint16_t pid = (uint16_t)(((buf[i * 188 + 1] & 0x1f) << 8) |
					  buf[i * 188 + 2]);

		CHECK(pid == (uint16_t)(0x100 + i % 20));
	}
	CHECK(cxd2880_get_pid_stats(&dev, &st) == 0);
	CHECK(st.total_packets == 25);
	CHECK(st.dropped_packets == 25);
}

static void check_drain_packet_cap(void)
{
	struct cxd2880_dev dev;
	static u8 buf[1200 * 188];
	ssize_t n;
	size_t i;

	fake_reset();
	init_dev(&dev);
	dev.sp.max_xfer = 1u << 18;
	for (i = 0; i < 1200; i++)
		seq[i] = (uint16_t)(i & 0x1fff);
	seq_len = 1200;
	seq_pos = 0;

	/* CXD2880_MAX_TS_PKT still caps one call at 1000 packets. */
	n = cxd2880_read_ts(&dev, buf, sizeof(buf), 0);
	CHECK(n == (ssize_t)(1000 * 188));
	CHECK(seq_pos == 1000);
	CHECK(fake_status_calls == 1);
	CHECK(fake_data_calls == 1);
	CHECK(fake_data_pkts[0] == 1000);
}

int main(void)
{
	check_software_positive();
	check_software_negative();
	check_hardware_path();
	check_rollback();
	check_limits();
	check_cancel();
	check_transfer_errors();
	check_drain_blocks();
	check_drain_budget();
	check_drain_filtered();
	check_drain_packet_cap();

	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("ok: pidfilter\n");
	return 0;
}
