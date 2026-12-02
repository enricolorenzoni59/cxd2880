# SPDX-License-Identifier: GPL-2.0-only
obj-y := cxd2880-monitor-test.o
cxd2880-monitor-test-y := test_monitor.o cxd2880_tnrdmd_mon.o cxd2880_common.o
cxd2880-monitor-test-y += test_frontend_tune.o cxd2880_devio_spi.o \
	cxd2880_integ.o cxd2880_io.o cxd2880_spi_device.o cxd2880_tnrdmd.o \
	cxd2880_tnrdmd_dvbt.o cxd2880_tnrdmd_dvbt2.o cxd2880_tnrdmd_dvbt_mon.o \
	cxd2880_tnrdmd_dvbt2_mon.o
obj-y += test_ts_spi.o

CFLAGS_test_frontend_tune.o += -DCXD2880_EXTERNAL_BUILD
