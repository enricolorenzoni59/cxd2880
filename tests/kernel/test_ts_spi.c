// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/device.h>
#include <kunit/test.h>
#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/sched/task.h>

/* Exercise the adapter's private feed callbacks without exporting test hooks. */
#include "cxd2880-spi.c"

#define TEST_PID 0x123
#define TS_PACKET_SIZE 188

struct ts_fixture {
	struct cxd2880_dvb_spi adapter;
	struct completion delivered;
	atomic_t feed_ready;
	unsigned int attempts;
	unsigned int delivered_packets;
	bool block_sent;
	bool fail_buffer_status;
	u8 packet[TS_PACKET_SIZE];
	u8 received[TS_PACKET_SIZE];
};

/* Advertise one full read block until the first successful transfer. */
static void fake_ts_status(struct ts_fixture *fixture, u8 *bytes)
{
	unsigned int packets = MAX_TRANS_PKT + 1;

	if (!atomic_read(&fixture->feed_ready) || fixture->block_sent)
		packets = 0;
	bytes[0] = packets >> 8;
	bytes[1] = packets;
}

static int fake_ts_block(struct ts_fixture *fixture, u8 *bytes)
{
	unsigned int i;

	fixture->attempts++;
	if (fixture->attempts == 1)
		return -EIO;

	memcpy(bytes, fixture->packet, TS_PACKET_SIZE);
	for (i = 1; i < MAX_TRANS_PKT; i++) {
		u8 *packet = bytes + i * TS_PACKET_SIZE;

		/* Null packets must not be delivered to the selected PID feed. */
		memset(packet, 0xff, TS_PACKET_SIZE);
		packet[0] = 0x47;
		packet[1] = 0x1f;
		packet[3] = 0x10;
	}
	fixture->block_sent = true;
	return 0;
}

static int fake_spi_message(struct spi_controller *controller,
			    struct spi_message *message)
{
	struct ts_fixture *fixture = spi_controller_get_devdata(controller);
	struct spi_transfer *tx, *rx = NULL;
	const u8 *command;
	int ret = -EINVAL;

	tx = list_first_entry(&message->transfers, struct spi_transfer,
			      transfer_list);
	if (!tx->tx_buf || !tx->len)
		goto done;
	command = tx->tx_buf;
	if (!list_is_last(&tx->transfer_list, &message->transfers))
		rx = list_next_entry(tx, transfer_list);

	switch (command[0]) {
	case 0x0e:	/* register write (PID filter) */
	case 0x03:	/* clear TS buffer */
		if (!rx)
			ret = 0;
		break;
	case 0x20:	/* read TS buffer status */
		if (tx->len == 1 && rx && rx->rx_buf && rx->len == 2) {
			if (fixture->fail_buffer_status) {
				fixture->fail_buffer_status = false;
				ret = -EIO;
				break;
			}
			fake_ts_status(fixture, rx->rx_buf);
			ret = 0;
		}
		break;
	case 0x10:	/* read TS packets */
		if (tx->len == 3 && ((command[1] << 8) | command[2]) == MAX_TRANS_PKT &&
		    rx && rx->rx_buf && rx->len == MAX_TRANS_PKT * TS_PACKET_SIZE)
			ret = fake_ts_block(fixture, rx->rx_buf);
		break;
	}

done:
	if (!ret)
		message->actual_length = tx->len + (rx ? rx->len : 0);
	message->status = ret;
	spi_finalize_current_message(controller);
	return 0;
}

static int receive_ts(const u8 *first, size_t first_len,
		      const u8 *second, size_t second_len,
		      struct dmx_ts_feed *feed, u32 *flags)
{
	struct ts_fixture *fixture = feed->priv;

	fixture->delivered_packets++;
	if (first_len == sizeof(fixture->received) && !second_len)
		memcpy(fixture->received, first, first_len);
	complete(&fixture->delivered);
	return 0;
}

KUNIT_DEFINE_ACTION_WRAPPER(unregister_test_spi, spi_unregister_device,
			    struct spi_device *);
KUNIT_DEFINE_ACTION_WRAPPER(release_test_demux, dvb_dmx_release,
			    struct dvb_demux *);

struct ts_counter_reader {
	struct device *dev;
	char *buf;
	struct completion active;
	struct completion idle;
	bool invalid;
};

static int poll_ts_counters(void *arg)
{
	struct ts_counter_reader *reader = arg;
	u64 pkts, last = 0;
	int feeds;

	while (!kthread_should_stop()) {
		if (feed_count_show(reader->dev, &dev_attr_feed_count, reader->buf) <= 0 ||
		    kstrtoint(reader->buf, 10, &feeds) || feeds < 0 || feeds > 1 ||
		    pkts_show(reader->dev, &dev_attr_pkts, reader->buf) <= 0 ||
		    kstrtou64(reader->buf, 10, &pkts) || pkts < last ||
		    pkts > MAX_TRANS_PKT) {
			reader->invalid = true;
			goto wait;
		}

		last = pkts;
		if (feeds)
			complete(&reader->active);
		else if (pkts == MAX_TRANS_PKT)
			complete(&reader->idle);
wait:
		usleep_range(100, 200);
	}

	return 0;
}

static void test_ts_read_recovery(struct kunit *test)
{
	struct spi_board_info info = {
		.modalias = "cxd2880-kunit",
		.max_speed_hz = 1000000,
	};
	struct cxd2880_ts_buf_info buffer_info = { .pkt_num = U16_MAX };
	struct ts_counter_reader reader;
	struct spi_controller *controller;
	struct task_struct *thread, *poller;
	void *storage;
	struct dmx_ts_feed *feed;
	struct ts_fixture *fixture;
	struct dvb_demux *demux;
	struct device *parent;
	bool thread_exited;
	unsigned long received;
	int ret;

	parent = kunit_device_register(test, "cxd2880-test-spi");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, parent);
	controller = devm_spi_alloc_host(parent, sizeof(*fixture));
	KUNIT_ASSERT_NOT_NULL(test, controller);
	fixture = spi_controller_get_devdata(controller);
	init_completion(&fixture->delivered);
	fixture->packet[0] = 0x47;
	fixture->packet[1] = TEST_PID >> 8;
	fixture->packet[2] = TEST_PID & 0xff;
	fixture->packet[3] = 0x10;
	memset(fixture->packet + 4, 0xa5, TS_PACKET_SIZE - 4);

	controller->transfer_one_message = fake_spi_message;
	KUNIT_ASSERT_EQ(test, devm_spi_register_controller(parent, controller), 0);
	fixture->adapter.spi = spi_new_device(controller, &info);
	KUNIT_ASSERT_NOT_NULL(test, fixture->adapter.spi);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, unregister_test_spi,
						       fixture->adapter.spi), 0);
	mutex_init(&fixture->adapter.spi_mutex);
	mutex_init(&fixture->adapter.raw_lock);
	spin_lock_init(&fixture->adapter.ts_stats_lock);

	/* A failed status transfer must leave the output untouched. */
	fixture->fail_buffer_status = true;
	KUNIT_EXPECT_EQ(test, cxd2880_spi_read_ts_buffer_info(fixture->adapter.spi,
							     &buffer_info), -EIO);
	KUNIT_EXPECT_EQ(test, buffer_info.pkt_num, U16_MAX);
	fixture->fail_buffer_status = true;

	storage = kunit_kzalloc(test, 2 * PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, storage);
	reader.dev = &fixture->adapter.spi->dev;
	reader.buf = PTR_ALIGN(storage, PAGE_SIZE);
	reader.invalid = false;
	init_completion(&reader.active);
	init_completion(&reader.idle);
	spi_set_drvdata(fixture->adapter.spi, &fixture->adapter);


	demux = &fixture->adapter.demux;
	demux->dmx.capabilities = DMX_TS_FILTERING;
	demux->priv = &fixture->adapter;
	demux->filternum = 1;
	demux->feednum = 1;
	demux->start_feed = cxd2880_start_feed;
	demux->stop_feed = cxd2880_stop_feed;
	KUNIT_ASSERT_EQ(test, dvb_dmx_init(demux), 0);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, release_test_demux, demux), 0);

	KUNIT_ASSERT_EQ(test, demux->dmx.allocate_ts_feed(&demux->dmx, &feed, receive_ts), 0);
	feed->priv = fixture;
	ret = feed->set(feed, TEST_PID, TS_PACKET, DMX_PES_OTHER, 0);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto release_feed;
	ret = feed->start_filtering(feed);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto release_feed;

	/* Publish input only after the demux has enabled its callback. */
	thread = fixture->adapter.cxd2880_ts_read_thread;
	get_task_struct(thread);
	poller = kthread_run(poll_ts_counters, &reader, "cxd2880-kunit-poll");
	KUNIT_EXPECT_FALSE(test, IS_ERR(poller));
	if (!IS_ERR(poller))
		KUNIT_EXPECT_NE(test, wait_for_completion_timeout(&reader.active,
								 msecs_to_jiffies(2000)), 0UL);
	atomic_set(&fixture->feed_ready, 1);
	received = wait_for_completion_timeout(&fixture->delivered, msecs_to_jiffies(2000));
	KUNIT_EXPECT_EQ(test, feed->stop_filtering(feed), 0);
	if (!IS_ERR(poller)) {
		KUNIT_EXPECT_NE(test, wait_for_completion_timeout(&reader.idle,
								 msecs_to_jiffies(2000)), 0UL);
		kthread_stop(poller);
		KUNIT_EXPECT_FALSE(test, reader.invalid);
	}


	/* Hold a task reference while checking the last feed joined the reader. */
	thread_exited = READ_ONCE(thread->flags) & PF_EXITING;
	KUNIT_EXPECT_TRUE(test, thread_exited);
	if (!thread_exited)
		kthread_stop(thread);
	put_task_struct(thread);

	KUNIT_EXPECT_NE(test, received, 0UL);
	KUNIT_EXPECT_EQ(test, fixture->attempts, 2U);
	KUNIT_EXPECT_EQ(test, fixture->adapter.ts_stats.info_err, 1U);
	KUNIT_EXPECT_EQ(test, fixture->adapter.ts_stats.read_err, 1U);
	KUNIT_EXPECT_EQ(test, fixture->adapter.ts_stats.pkts, (u64)MAX_TRANS_PKT);
	KUNIT_EXPECT_EQ(test, fixture->delivered_packets, 1U);
	KUNIT_EXPECT_MEMEQ(test, fixture->received, fixture->packet, TS_PACKET_SIZE);
	KUNIT_EXPECT_EQ(test, fixture->adapter.feed_count, 0);
	KUNIT_EXPECT_NULL(test, fixture->adapter.ts_buf);

release_feed:
	KUNIT_EXPECT_EQ(test, demux->dmx.release_ts_feed(&demux->dmx, feed), 0);
}

static void remove_ts_groups(void *data)
{
	struct device *dev = data;

	device_remove_groups(dev, cxd2880_spi_driver.driver.dev_groups);
}

static void test_ts_sysfs_counters(struct kunit *test)
{
	static const struct {
		const char *name;
		const char *value;
	} expected[] = {
		{ "feed_count", "2\n" },
		{ "starts", "3\n" },
		{ "pkts", "18446744073709551615\n" },
		{ "clear_err", "4\n" },
		{ "info_err", "5\n" },
		{ "read_err", "6\n" },
		{ "overflow", "7\n" },
		{ "underflow", "8\n" },
		{ "max_backlog", "9\n" },
	};
	const struct attribute_group **groups = cxd2880_spi_driver.driver.dev_groups;
	const struct attribute_group *group = NULL;
	struct cxd2880_dvb_spi *adapter;
	struct attribute **entry;
	struct device *dev;
	unsigned int i, count = 0;
	void *storage;
	char *buf;

	KUNIT_ASSERT_NOT_NULL(test, groups);
	for (; *groups; groups++) {
		if ((*groups)->name && !strcmp((*groups)->name, "cxd2880_ts")) {
			group = *groups;
			break;
		}
	}
	KUNIT_ASSERT_NOT_NULL(test, group);
	adapter = kunit_kzalloc(test, sizeof(*adapter), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, adapter);
	spin_lock_init(&adapter->ts_stats_lock);
	adapter->feed_count = 2;
	adapter->ts_stats.starts = 3;
	adapter->ts_stats.pkts = U64_MAX;
	adapter->ts_stats.clear_err = 4;
	adapter->ts_stats.info_err = 5;
	adapter->ts_stats.read_err = 6;
	adapter->ts_stats.overflow = 7;
	adapter->ts_stats.underflow = 8;
	adapter->ts_stats.max_backlog = 9;

	dev = kunit_device_register(test, "cxd2880-test-ts-sysfs");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, dev);
	dev_set_drvdata(dev, adapter);
	KUNIT_ASSERT_EQ(test, device_add_groups(dev, cxd2880_spi_driver.driver.dev_groups), 0);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, remove_ts_groups, dev), 0);
	/* sysfs_emit requires a page-aligned buffer of at least PAGE_SIZE. */
	storage = kunit_kzalloc(test, 2 * PAGE_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, storage);
	buf = PTR_ALIGN(storage, PAGE_SIZE);

	for (entry = group->attrs; *entry; entry++)
		count++;
	KUNIT_ASSERT_EQ(test, count, (unsigned int)ARRAY_SIZE(expected));
	for (i = 0; i < ARRAY_SIZE(expected); i++) {
		struct device_attribute *attr;

		for (entry = group->attrs; *entry; entry++)
			if (!strcmp((*entry)->name, expected[i].name))
				break;
		KUNIT_ASSERT_NOT_NULL(test, *entry);
		KUNIT_EXPECT_EQ(test, (*entry)->mode, 0444);
		attr = container_of(*entry, struct device_attribute, attr);
		KUNIT_EXPECT_NULL(test, attr->store);
		KUNIT_ASSERT_NOT_NULL(test, attr->show);
		KUNIT_EXPECT_EQ(test, attr->show(dev, attr, buf),
				(ssize_t)strlen(expected[i].value));
		KUNIT_EXPECT_STREQ(test, buf, expected[i].value);
	}
}

static struct kunit_case ts_cases[] = {
	KUNIT_CASE(test_ts_read_recovery),
	KUNIT_CASE(test_ts_sysfs_counters),
	{}
};

static struct kunit_suite ts_suite = {
	.name = "cxd2880-ts-spi",
	.test_cases = ts_cases,
};

kunit_test_suite(ts_suite);
