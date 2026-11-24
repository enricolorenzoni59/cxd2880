# SPDX-License-Identifier: GPL-2.0
#
# Out-of-tree build of the Sony CXD2880 DVB-T2/T driver.
#
#   make                                    build for the running kernel
#   sudo make install                       install for the kernel in KDIR
#   make KDIR=/lib/modules/6.12.47+rpt-rpi-v8/build
#   make DESTDIR=/tmp/stage install         stage instead of installing
#   make check                              run the build tests in tests/
#
# cxd2880-spi needs the symbols of cxd2880, hence the two invocations and
# KBUILD_EXTRA_SYMBOLS. DKMS calls "make" and "make clean" from dkms.conf.

KDIR ?= /lib/modules/$(shell uname -r)/build
# Install under the kernel KDIR points at, not the running one. KVER can
# still be overridden to stage the modules for a different kernel.
KVER ?= $(or $(shell cat $(KDIR)/include/config/kernel.release 2>/dev/null),$(shell uname -r))
INSTALL_MOD_DIR ?= updates/cxd2880-kmod
CXD2880_KMOD_GIT ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo unknown)

export CXD2880_KMOD_GIT

.PHONY: all kmod spi check-kdir check-built install uninstall check clean

all: spi

check-kdir:
	@test -d "$(KDIR)" || { \
		echo "error: $(KDIR) does not exist" >&2; \
		echo "install the headers for the kernel you build for, for example linux-headers-$$(uname -r)" >&2; \
		exit 1; \
	}

kmod: check-kdir
	$(MAKE) -C $(KDIR) M=$(CURDIR)/kmod modules

spi: kmod
	$(MAKE) -C $(KDIR) M=$(CURDIR)/spi \
		KBUILD_EXTRA_SYMBOLS=$(CURDIR)/kmod/Module.symvers modules

check-built:
	@test -f kmod/cxd2880.ko -a -f spi/cxd2880-spi.ko || { \
		echo "error: the modules are not built in this checkout, run make first" >&2; \
		exit 1; \
	}

install: check-built
	install -d $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)
	install -m 0644 kmod/cxd2880.ko    $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880.ko
	install -m 0644 spi/cxd2880-spi.ko $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880-spi.ko
	if [ -z "$(DESTDIR)" ]; then depmod -a $(KVER); fi

uninstall:
	rm -f $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880.ko \
	      $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880-spi.ko
	if [ -z "$(DESTDIR)" ]; then depmod -a $(KVER); fi

check:
	sh tests/test_build.sh

clean:
	@if [ -d "$(KDIR)" ]; then \
		$(MAKE) -C $(KDIR) M=$(CURDIR)/kmod clean && \
		$(MAKE) -C $(KDIR) M=$(CURDIR)/spi clean; \
	else \
		echo "warning: $(KDIR) is missing, removing the build artefacts directly" >&2; \
		rm -rf kmod/.tmp_versions spi/.tmp_versions; \
		rm -f kmod/*.o kmod/*.ko kmod/*.mod kmod/*.mod.c \
		      kmod/.*.cmd kmod/.*.d kmod/modules.order kmod/Module.symvers \
		      spi/*.o spi/*.ko spi/*.mod spi/*.mod.c \
		      spi/.*.cmd spi/.*.d spi/modules.order spi/Module.symvers; \
	fi
