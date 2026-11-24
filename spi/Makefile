# SPDX-License-Identifier: GPL-2.0

obj-m += cxd2880-spi.o
ccflags-y += -I$(src)/../kmod
ccflags-y += -DCXD2880_EXTERNAL_BUILD
ifdef CXD2880_KMOD_GIT
ccflags-y += -DCXD2880_KMOD_GIT=\"$(CXD2880_KMOD_GIT)\"
endif
