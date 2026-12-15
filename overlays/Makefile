# SPDX-License-Identifier: GPL-2.0

DTC ?= dtc
OVERLAY_DIR ?= /boot/firmware/overlays
OVERLAYS := tv-hat-spi0 tv-hat-spi1 tv-hat-spi6 spi6-dma

.PHONY: all install clean

all: $(addsuffix .dtbo,$(OVERLAYS))

%.dtbo: %.dts
	$(DTC) -@ -I dts -O dtb -o $@ $<

install: all
	install -d $(DESTDIR)$(OVERLAY_DIR)
	install -m 0644 $(addsuffix .dtbo,$(OVERLAYS)) $(DESTDIR)$(OVERLAY_DIR)/

clean:
	rm -f *.dtbo
