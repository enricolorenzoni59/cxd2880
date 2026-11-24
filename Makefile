# SPDX-License-Identifier: GPL-2.0
#
# Out-of-tree build of the Sony CXD2880 DVB-T2/T driver.
#
#   make                                    build for the running kernel
#   sudo make install                       install into /lib/modules/$(uname -r)
#   make KDIR=/lib/modules/6.12.47+rpt-rpi-v8/build
#   make DESTDIR=/tmp/stage install         stage instead of installing
#   make test                               run the host tests in tests/
#
# cxd2880-spi needs the symbols of cxd2880, hence the two invocations and
# KBUILD_EXTRA_SYMBOLS. DKMS calls "make" and "make clean" from dkms.conf.

KDIR ?= /lib/modules/$(shell uname -r)/build
KVER ?= $(shell uname -r)
INSTALL_MOD_DIR ?= updates/cxd2880-kmod
CXD2880_KMOD_GIT ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo unknown)

export CXD2880_KMOD_GIT

.PHONY: all kmod spi install uninstall test clean

all: spi

kmod:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/kmod modules

spi: kmod
	$(MAKE) -C $(KDIR) M=$(CURDIR)/spi \
		KBUILD_EXTRA_SYMBOLS=$(CURDIR)/kmod/Module.symvers modules

install: all
	install -D -m 0644 kmod/cxd2880.ko     $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880.ko
	install -D -m 0644 spi/cxd2880-spi.ko  $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880-spi.ko
	if [ -z "$(DESTDIR)" ]; then depmod -a $(KVER); fi

uninstall:
	rm -f $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880.ko \
	      $(DESTDIR)/lib/modules/$(KVER)/$(INSTALL_MOD_DIR)/cxd2880-spi.ko
	if [ -z "$(DESTDIR)" ]; then depmod -a $(KVER); fi

test:
	$(MAKE) -C tests test

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/kmod clean
	$(MAKE) -C $(KDIR) M=$(CURDIR)/spi clean
