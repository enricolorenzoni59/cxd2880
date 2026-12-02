// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/test.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/spi/spi.h>
#include <media/dvb_frontend.h>

#include "cxd2880_tnrdmd_dvbt.h"
#include "cxd2880_tnrdmd_dvbt2.h"

struct tune_fixture {
	struct mutex spi_mutex;
	struct spi_device spi;
	struct dvb_frontend fe;
	u32 first_freq[4];
	u32 second_freq[4];
	unsigned long first_at[4];
	unsigned long second_at[4];
	u16 second_plp;
	unsigned int first_calls;
	unsigned int second_calls;
	int first_error;
	int second_error;
};

static int record_phase(struct tune_fixture *fixture, bool first, u32 freq)
{
	unsigned int *calls = first ? &fixture->first_calls : &fixture->second_calls;
	u32 *freqs = first ? fixture->first_freq : fixture->second_freq;
	unsigned long *ticks = first ? fixture->first_at : fixture->second_at;

	if (!mutex_is_locked(&fixture->spi_mutex) ||
	    *calls >= ARRAY_SIZE(fixture->first_freq))
		return -EINVAL;

	ticks[*calls] = jiffies;
	freqs[(*calls)++] = freq;
	return first ? fixture->first_error : fixture->second_error;
}

static int fake_dvbt_tune1(struct cxd2880_tnrdmd *tnr,
			   struct cxd2880_dvbt_tune_param *params)
{
	return record_phase(tnr->io->user, true, params->center_freq_khz);
}

static int fake_dvbt_tune2(struct cxd2880_tnrdmd *tnr,
			   struct cxd2880_dvbt_tune_param *params)
{
	return record_phase(tnr->io->user, false, params->center_freq_khz);
}

static int fake_dvbt2_tune1(struct cxd2880_tnrdmd *tnr,
			    struct cxd2880_dvbt2_tune_param *params)
{
	return record_phase(tnr->io->user, true, params->center_freq_khz);
}

static int fake_dvbt2_tune2(struct cxd2880_tnrdmd *tnr,
			    struct cxd2880_dvbt2_tune_param *params)
{
	struct tune_fixture *fixture = tnr->io->user;

	fixture->second_plp = params->data_plp_id;
	return record_phase(fixture, false, params->center_freq_khz);
}

/* Exercise the real frontend callbacks with deterministic hardware phases. */
#define cxd2880_tnrdmd_dvbt_tune1 fake_dvbt_tune1
#define cxd2880_tnrdmd_dvbt_tune2 fake_dvbt_tune2
#define cxd2880_tnrdmd_dvbt2_tune1 fake_dvbt2_tune1
#define cxd2880_tnrdmd_dvbt2_tune2 fake_dvbt2_tune2
#include "cxd2880_top.c"

static int tune_fixture_init(struct kunit *test)
{
	struct tune_fixture *fixture;
	struct cxd2880_priv *priv;

	fixture = kunit_kzalloc(test, sizeof(*fixture), GFP_KERNEL);
	priv = kunit_kzalloc(test, sizeof(*priv), GFP_KERNEL);
	if (!fixture || !priv)
		return -ENOMEM;

	fixture->spi.dev.init_name = "cxd2880-kunit";
	mutex_init(&fixture->spi_mutex);
	priv->spi = &fixture->spi;
	priv->spi_mutex = &fixture->spi_mutex;
	priv->regio.user = fixture;
	priv->tnrdmd.io = &priv->regio;
	priv->tnrdmd.state = CXD2880_TNRDMD_STATE_SLEEP;
	seqlock_init(&priv->tune_lock);
	seqlock_init(&priv->sysfs_lock);

	fixture->fe.ops = cxd2880_dvbt_t2_ops;
	fixture->fe.demodulator_priv = priv;
	fixture->fe.dtv_property_cache.delivery_system = SYS_DVBT2;
	fixture->fe.dtv_property_cache.bandwidth_hz = 8000000;
	fixture->fe.dtv_property_cache.frequency = 626000000;
	test->priv = fixture;
	return 0;
}

static void expect_settling(struct kunit *test, struct tune_fixture *fixture)
{
	struct dvb_frontend *fe = &fixture->fe;
	struct dtv_frontend_properties props = {
		.frequency = fe->dtv_property_cache.frequency,
	};
	enum fe_status status = FE_HAS_LOCK;
	u16 snr = 100;

	props.post_bit_count.stat[0].scale = FE_SCALE_COUNTER;
	props.post_bit_count.stat[0].uvalue = 100;

	KUNIT_EXPECT_FALSE(test, mutex_is_locked(&fixture->spi_mutex));
	KUNIT_EXPECT_TRUE(test, cxd2880_tuning(fe->demodulator_priv));
	KUNIT_ASSERT_EQ(test, fe->ops.read_status(fe, &status), 0);
	KUNIT_EXPECT_EQ(test, status, 0);
	KUNIT_ASSERT_EQ(test, fe->ops.get_frontend(fe, &props), 0);
	KUNIT_EXPECT_EQ(test, props.frequency, fe->dtv_property_cache.frequency);
	KUNIT_EXPECT_EQ(test, props.cnr.stat[0].scale, FE_SCALE_NOT_AVAILABLE);
	KUNIT_EXPECT_EQ(test, props.strength.stat[0].scale, FE_SCALE_NOT_AVAILABLE);
	KUNIT_EXPECT_EQ(test, props.post_bit_count.len, 1);
	KUNIT_EXPECT_EQ(test, props.post_bit_count.stat[0].scale, FE_SCALE_NOT_AVAILABLE);
	KUNIT_EXPECT_EQ(test, props.post_bit_count.stat[0].uvalue, 0);
	KUNIT_ASSERT_EQ(test, fe->ops.read_snr(fe, &snr), 0);
	KUNIT_EXPECT_EQ(test, snr, 0);
}

static void tune_yields_during_agc(struct kunit *test)
{
	struct tune_fixture *fixture = test->priv;
	struct dvb_frontend *fe = &fixture->fe;
	enum fe_status status = FE_HAS_LOCK;
	unsigned int delay = 0;

	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	KUNIT_ASSERT_EQ(test, fixture->first_calls, 1);
	KUNIT_ASSERT_EQ(test, fixture->second_calls, 0);
	KUNIT_EXPECT_EQ(test, status, 0);
	KUNIT_EXPECT_GT(test, delay, 0U);
	expect_settling(test, fixture);

	msleep(jiffies_to_msecs(delay) + 20);
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, false, 0, &delay, &status), 0);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_freq[0], 626000);
	KUNIT_EXPECT_GE(test, fixture->second_at[0] - fixture->first_at[0],
			(unsigned long)HZ);
	KUNIT_EXPECT_FALSE(test, cxd2880_tuning(fe->demodulator_priv));
	KUNIT_EXPECT_EQ(test, delay, (unsigned int)HZ / 5);
}

static void tune_keeps_only_latest_request(struct kunit *test)
{
	struct tune_fixture *fixture = test->priv;
	struct dvb_frontend *fe = &fixture->fe;
	enum fe_status status = FE_HAS_LOCK;
	unsigned int delay = 0;

	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	KUNIT_ASSERT_EQ(test, fixture->second_calls, 0);
	fe->dtv_property_cache.frequency = 522000000;
	fe->dtv_property_cache.stream_id = 5;
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	fe->dtv_property_cache.frequency = 602000000;
	fe->dtv_property_cache.delivery_system = SYS_DVBT;
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	KUNIT_EXPECT_EQ(test, fixture->first_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 0);
	expect_settling(test, fixture);

	/* Staging a property without DTV_TUNE cannot replace the queued mux. */
	fe->dtv_property_cache.frequency = 674000000;

	msleep(jiffies_to_msecs(delay) + 20);
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, false, 0, &delay, &status), 0);
	KUNIT_EXPECT_EQ(test, fixture->first_calls, 2);
	KUNIT_EXPECT_EQ(test, fixture->first_freq[1], 602000);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_freq[0], 626000);
	KUNIT_EXPECT_EQ(test, fixture->second_plp, 0);
	expect_settling(test, fixture);

	msleep(jiffies_to_msecs(delay) + 20);
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, false, 0, &delay, &status), 0);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 2);
	KUNIT_EXPECT_EQ(test, fixture->second_freq[1], 602000);
}

static void tune_error_clears_settling(struct kunit *test)
{
	struct tune_fixture *fixture = test->priv;
	struct dvb_frontend *fe = &fixture->fe;
	enum fe_status status = FE_HAS_LOCK;
	unsigned int delay = 0;

	fixture->first_error = -EIO;
	KUNIT_EXPECT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), -EIO);
	KUNIT_EXPECT_EQ(test, status, 0);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 0);
	KUNIT_EXPECT_FALSE(test, cxd2880_tuning(fe->demodulator_priv));

	fixture->first_error = 0;
	fixture->second_error = -EIO;
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	msleep(jiffies_to_msecs(delay) + 20);
	KUNIT_EXPECT_EQ(test, fe->ops.tune(fe, false, 0, &delay, &status), -EIO);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 1);
	KUNIT_EXPECT_FALSE(test, cxd2880_tuning(fe->demodulator_priv));
}

static void tune_sleep_drains_only_started_tune(struct kunit *test)
{
	struct tune_fixture *fixture = test->priv;
	struct dvb_frontend *fe = &fixture->fe;
	enum fe_status status;
	unsigned int delay;

	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);
	KUNIT_ASSERT_EQ(test, fixture->second_calls, 0);
	fe->dtv_property_cache.frequency = 602000000;
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, true, 0, &delay, &status), 0);

	KUNIT_ASSERT_EQ(test, fe->ops.sleep(fe), 0);
	KUNIT_EXPECT_FALSE(test, cxd2880_tuning(fe->demodulator_priv));
	KUNIT_EXPECT_EQ(test, fixture->first_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_freq[0], 626000);
	KUNIT_ASSERT_EQ(test, fe->ops.tune(fe, false, 0, &delay, &status), 0);
	KUNIT_EXPECT_EQ(test, fixture->first_calls, 1);
	KUNIT_EXPECT_EQ(test, fixture->second_calls, 1);
}

static struct kunit_case frontend_tune_cases[] = {
	KUNIT_CASE(tune_yields_during_agc),
	KUNIT_CASE(tune_keeps_only_latest_request),
	KUNIT_CASE(tune_error_clears_settling),
	KUNIT_CASE(tune_sleep_drains_only_started_tune),
	{}
};

static struct kunit_suite frontend_tune_suite = {
	.name = "cxd2880-frontend-tune",
	.init = tune_fixture_init,
	.test_cases = frontend_tune_cases,
};

kunit_test_suite(frontend_tune_suite);
