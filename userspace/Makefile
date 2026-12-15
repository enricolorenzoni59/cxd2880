# SPDX-License-Identifier: GPL-2.0
#
# Userspace CXD2880 driver.
#
#   make            build the library and tools; on macOS build a dylib
#                   and skip the Linux DVB compatibility layer and probe
#   make check      parse and core tests, no tuner needed
#   make check-valgrind  run the host tests under valgrind
#   sudo make install

PREFIX ?= /usr/local
LIBDIR ?= $(PREFIX)/lib
BINDIR ?= $(PREFIX)/bin
INCLUDEDIR ?= $(PREFIX)/include
PCDIR ?= $(LIBDIR)/pkgconfig
MANDIR ?= $(PREFIX)/share/man
UDEVDIR ?= $(PREFIX)/lib/udev/rules.d
BUILD ?= build

# The ABI version is the major component of the shared library name. It is
# bumped only for an incompatible change; see docs/abi.md. Keep it in step with
# CXD2880_API_VERSION in include/cxd2880.h.
ABI_VERSION ?= 1

# Version advertised through pkg-config. It tracks the public API, not the
# kernel package version.
PC_VERSION ?= $(ABI_VERSION)
PC = cxd2880.pc

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
LIB = libcxd2880.dylib
# macOS records the install name in the Mach-O load command, so the plain
# .dylib is both the real file and the link target.
LIB_LINK =
DVB_LIB = libcxd2880-dvb.so
ALL_TARGETS = lib cli pc
# The DVB shim is Linux-only (pipe2, F_SETPIPE_SZ), and so is its test.
DVB_TESTS =
INSTALL_LIBS = $(LIB)
INSTALL_BINS = $(CLI)
SHARED_LDFLAGS = -dynamiclib -Wl,-install_name,@rpath/$(LIB) \
	-Wl,-compatibility_version,$(ABI_VERSION).0.0 \
	-Wl,-current_version,$(ABI_VERSION).0.0
RPATH = -Wl,-rpath,@loader_path -Wl,-rpath,@loader_path/../lib
INSTALL_UDEV = 0
else
LIB = libcxd2880.so.$(ABI_VERSION)
# Linker name, what -lcxd2880 resolves to. It points at the real soname file.
LIB_LINK = libcxd2880.so
DVB_LIB = libcxd2880-dvb.so
ALL_TARGETS = lib dvb cli probe pc
DVB_TESTS = $(BUILD)/test_dvb_pids $(BUILD)/test_dvb_loss
INSTALL_LIBS = $(LIB) $(DVB_LIB)
INSTALL_BINS = $(CLI) $(PROBE)
SHARED_LDFLAGS = -shared -Wl,-soname,$(LIB)
RPATH = -Wl,-rpath,'$$ORIGIN'
INSTALL_UDEV = 1
endif

# The CH347 USB-SPI transport is portable libusb. Build it when the headers
# and library are available on either platform; otherwise keep the core and
# the spidev backend.
PKG_CONFIG ?= pkg-config
USB_OK := $(shell $(PKG_CONFIG) --exists libusb-1.0 2>/dev/null && echo yes)
ifeq ($(USB_OK),yes)
USB_CPPFLAGS := $(shell $(PKG_CONFIG) --cflags libusb-1.0)
USB_LDLIBS := $(shell $(PKG_CONFIG) --libs libusb-1.0)
USB_OBJS = $(BUILD)/cxd2880_ch347.o
USB_TESTS = $(BUILD)/test_ch347 $(BUILD)/test_ch347_recover
CPPFLAGS += -DCXD2880_HAVE_CH347 $(USB_CPPFLAGS)
else
$(warning libusb-1.0 not found; building without CH347 USB-SPI support)
endif

CC ?= cc
PYTHON ?= python3
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -fPIC -pthread
CPPFLAGS += -Iinclude -Icompat -I../kmod -Isrc
LDFLAGS ?=

CORE_SRCS = \
	../kmod/cxd2880_common.c \
	../kmod/cxd2880_io.c \
	../kmod/cxd2880_devio_spi.c \
	../kmod/cxd2880_integ.c \
	../kmod/cxd2880_tnrdmd.c \
	../kmod/cxd2880_tnrdmd_mon.c \
	../kmod/cxd2880_tnrdmd_dvbt.c \
	../kmod/cxd2880_tnrdmd_dvbt_mon.c \
	../kmod/cxd2880_tnrdmd_dvbt2.c \
	../kmod/cxd2880_tnrdmd_dvbt2_mon.c

CORE_OBJS = $(addprefix $(BUILD)/,$(notdir $(CORE_SRCS:.c=.o)))
SPI_OBJS = $(BUILD)/cxd2880_spidev.o $(USB_OBJS)
LIB_OBJS = $(BUILD)/libcxd2880.o $(SPI_OBJS) \
	$(BUILD)/cxd2880_psi.o $(BUILD)/cxd2880_checkpoint.o \
	$(BUILD)/cxd2880_stats.o $(BUILD)/cxd2880_err.o \
	$(BUILD)/cxd2880_diag.o $(BUILD)/cxd2880_tscfg.o \
	$(BUILD)/cxd2880_iqcap.o $(BUILD)/cxd2880_log.o \
	$(BUILD)/cxd2880_recover.o $(BUILD)/cxd2880_plp.o \
	$(BUILD)/cxd2880_monitor.o $(BUILD)/cxd2880_rt.o $(CORE_OBJS)
DVB_OBJS = $(BUILD)/cxd2880_dvb.o $(BUILD)/cxd2880_dvb_speed.o \
	$(BUILD)/cxd2880_dvb_pids.o $(BUILD)/cxd2880_dvb_loss.o

CLI_SRCS = src/cxd2880_cli.c src/cli_parse.c src/cxd2880_scanout.c \
	src/cli_runtime.c
CLI = cxd2880
TUI = cxd2880-tui
TUI_SRCS = tui/cxd2880_tui.c tui/tui_model.c
PROBE = cxd2880-dvb-probe

.PHONY: all lib dvb cli tui check-tui probe pc check check-valgrind \
	install uninstall clean FORCE

all: $(ALL_TARGETS)

lib: $(LIB) $(LIB_LINK)

dvb: $(DVB_LIB)

$(LIB): $(LIB_OBJS)
	$(CC) $(SHARED_LDFLAGS) $(LDFLAGS) -o $@ $^ $(USB_LDLIBS)

ifneq ($(LIB_LINK),)
$(LIB_LINK): $(LIB)
	ln -sfn $(LIB) $@
endif

$(DVB_LIB): $(DVB_OBJS) $(LIB) $(LIB_LINK)
	$(CC) -shared -Wl,-soname,$(DVB_LIB) $(LDFLAGS) -o $@ $(DVB_OBJS) \
		-L. -lcxd2880 $(RPATH)

cli: $(CLI)

$(CLI): $(CLI_SRCS) $(LIB) $(LIB_LINK)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(CLI_SRCS) \
		-L. -lcxd2880 $(RPATH)

tui: $(TUI)

$(TUI): $(TUI_SRCS) tui/tui_model.h $(CLI)
	$(CC) $(CFLAGS) $(CPPFLAGS) -D_GNU_SOURCE `$(PKG_CONFIG) --cflags json-c` \
		-o $@ $(TUI_SRCS) `$(PKG_CONFIG) --libs json-c`

check-tui: $(BUILD)/test_tui
	./$(BUILD)/test_tui

$(BUILD)/test_tui: tests/test_tui.c tui/tui_model.c tui/tui_model.h | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -D_GNU_SOURCE -Itui `$(PKG_CONFIG) --cflags json-c` \
		-o $@ tests/test_tui.c tui/tui_model.c `$(PKG_CONFIG) --libs json-c`

probe: $(PROBE)

$(PROBE): tests/dvb_probe.c $(DVB_LIB)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< -ldl \
		-L. -lcxd2880-dvb $(RPATH)

pc: $(PC)

$(PC): cxd2880.pc.in Makefile FORCE
	sed -e 's|@PREFIX@|$(PREFIX)|g' \
		-e 's|@LIBDIR@|$(LIBDIR)|g' \
		-e 's|@INCLUDEDIR@|$(INCLUDEDIR)|g' \
		-e 's|@VERSION@|$(PC_VERSION)|g' $< > $@

# The pkg-config file embeds make variables, so it must be regenerated even
# when the template has not changed.
FORCE:

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(BUILD)/%.o: ../kmod/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

check: $(BUILD)/test_cli_parse $(BUILD)/test_cli_runtime \
	$(BUILD)/test_rt $(BUILD)/test_psi $(BUILD)/test_scanout \
	$(BUILD)/test_checkpoint \
	$(BUILD)/test_stats $(BUILD)/test_err $(BUILD)/test_lifecycle \
	$(BUILD)/test_diag $(BUILD)/test_tscfg $(BUILD)/test_iqcap \
	$(BUILD)/test_pidfilter $(BUILD)/test_spi_retry \
	$(BUILD)/test_spidev_bufsiz \
	$(BUILD)/test_spidev_lock $(BUILD)/test_multidev \
	$(BUILD)/test_bus_recover $(BUILD)/test_discover \
	$(BUILD)/test_power $(BUILD)/test_plp $(BUILD)/test_monitor \
	$(BUILD)/test_identify $(BUILD)/test_ts_overflow $(BUILD)/test_dvb_speed \
	$(DVB_TESTS) \
	$(USB_TESTS)
	./$(BUILD)/test_cli_parse
	./$(BUILD)/test_cli_runtime
	./$(BUILD)/test_rt
	./$(BUILD)/test_psi
	./$(BUILD)/test_scanout
	./$(BUILD)/test_checkpoint
	./$(BUILD)/test_stats
	./$(BUILD)/test_err
	./$(BUILD)/test_lifecycle
	./$(BUILD)/test_diag
	./$(BUILD)/test_tscfg
	./$(BUILD)/test_iqcap
	./$(BUILD)/test_pidfilter
	./$(BUILD)/test_spi_retry
	./$(BUILD)/test_spidev_bufsiz
	./$(BUILD)/test_spidev_lock
	./$(BUILD)/test_multidev
	./$(BUILD)/test_bus_recover
	./$(BUILD)/test_discover
ifneq ($(USB_TESTS),)
	./$(BUILD)/test_ch347
	./$(BUILD)/test_ch347_recover
endif
	./$(BUILD)/test_power
	./$(BUILD)/test_plp
	./$(BUILD)/test_monitor
	./$(BUILD)/test_identify
	./$(BUILD)/test_ts_overflow
	./$(BUILD)/test_dvb_speed
	@for t in $(DVB_TESTS); do echo ./$$t; ./$$t || exit 1; done
	$(PYTHON) tests/hw/test_check_stream.py
	$(PYTHON) tests/hw/test_scan_plps.py
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only $(CORE_SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/libcxd2880.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_scanout.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_stats.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_err.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_diag.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_tscfg.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_iqcap.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_log.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_plp.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_monitor.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cxd2880_rt.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -fsyntax-only src/cli_runtime.c

# The whole host suite runs under valgrind. Every binary uses a fake transport,
# makes no real I/O and finishes in well under a second natively, so there is
# no slow or noisy test to exclude. The Python TS checker and the syntax-only
# compiles are not C programs and are not part of this target.
VALGRIND_TESTS = \
	$(BUILD)/test_cli_parse \
	$(BUILD)/test_cli_runtime \
	$(BUILD)/test_rt \
	$(BUILD)/test_psi \
	$(BUILD)/test_checkpoint \
	$(BUILD)/test_stats \
	$(BUILD)/test_err \
	$(BUILD)/test_lifecycle \
	$(BUILD)/test_diag \
	$(BUILD)/test_tscfg \
	$(BUILD)/test_iqcap \
	$(BUILD)/test_pidfilter \
	$(BUILD)/test_spi_retry \
	$(BUILD)/test_spidev_bufsiz \
	$(BUILD)/test_spidev_lock \
	$(BUILD)/test_multidev \
	$(BUILD)/test_discover \
	$(BUILD)/test_power \
	$(BUILD)/test_monitor \
	$(BUILD)/test_identify \
	$(BUILD)/test_ts_overflow \
	$(BUILD)/test_dvb_speed \
	$(DVB_TESTS) \
	$(USB_TESTS)

VALGRIND ?= valgrind
VALGRIND_FLAGS ?= --error-exitcode=1 --leak-check=full --track-origins=yes

check-valgrind: $(VALGRIND_TESTS)
	@for t in $(VALGRIND_TESTS); do \
		echo "valgrind $$t"; \
		$(VALGRIND) $(VALGRIND_FLAGS) ./$$t || exit 1; \
	done

$(BUILD)/test_cli_parse: tests/test_cli_parse.c src/cli_parse.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_cli_runtime: tests/test_cli_runtime.c src/cli_runtime.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_rt: tests/test_rt.c src/cxd2880_rt.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_psi: tests/test_psi.c src/cxd2880_psi.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_scanout: tests/test_scanout.c src/cxd2880_scanout.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_checkpoint: tests/test_checkpoint.c src/cxd2880_checkpoint.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_stats: tests/test_stats.c src/cxd2880_stats.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DCXD2880_STATS_FORMAT_ONLY -o $@ $^

$(BUILD)/test_err: tests/test_err.c src/cxd2880_err.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DCXD2880_ERR_PERIOD_ONLY -o $@ $^

$(BUILD)/test_lifecycle: tests/test_lifecycle.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_diag: tests/test_diag.c src/cxd2880_diag.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_monitor: tests/test_monitor.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_tscfg: tests/test_tscfg.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_iqcap: tests/test_iqcap.c src/cxd2880_iqcap.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_pidfilter: tests/test_pidfilter.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_spi_retry: tests/test_spi_retry.c $(SPI_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_spidev_bufsiz: tests/test_spidev_bufsiz.c $(SPI_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_spidev_lock: tests/test_spidev_lock.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_multidev: tests/test_multidev.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_bus_recover: tests/test_bus_recover.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_discover: tests/test_discover.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_power: tests/test_power.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_plp: tests/test_plp.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_identify: tests/test_identify.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_ts_overflow: tests/test_ts_overflow.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(USB_LDLIBS)

$(BUILD)/test_dvb_speed: tests/test_dvb_speed.c src/cxd2880_dvb_speed.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_dvb_pids: tests/test_dvb_pids.c src/cxd2880_dvb_pids.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_dvb_loss: tests/test_dvb_loss.c src/cxd2880_dvb_loss.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_ch347: tests/test_ch347.c $(SPI_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

$(BUILD)/test_ch347_recover: tests/test_ch347_recover.c $(SPI_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^

# Hardware-only helpers; they need a tuner and are not part of `check`.
HW_TOOLS = $(BUILD)/two_streams $(BUILD)/reconfig $(BUILD)/tscheck
ifeq ($(shell uname -s),Linux)
HW_TOOLS += $(BUILD)/kinfo
endif

hw-tools: $(HW_TOOLS)

$(BUILD)/two_streams: tests/hw/two_streams.c $(LIB) $(LIB_LINK) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< -L. -lcxd2880 $(RPATH)

$(BUILD)/reconfig: tests/hw/reconfig.c $(LIB) $(LIB_LINK) | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< -L. -lcxd2880 $(RPATH)

$(BUILD)/kinfo: tests/hw/kinfo.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $<

$(BUILD)/tscheck: tests/hw/tscheck.c | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $<

install: all
	install -d $(DESTDIR)$(LIBDIR) $(DESTDIR)$(BINDIR) \
		$(DESTDIR)$(INCLUDEDIR) $(DESTDIR)$(PCDIR) \
		$(DESTDIR)$(MANDIR)/man1
	if [ "$(INSTALL_UDEV)" = 1 ]; then \
		install -d $(DESTDIR)$(UDEVDIR); \
	fi
	install -m 0755 $(INSTALL_LIBS) $(DESTDIR)$(LIBDIR)/
	if [ -n "$(LIB_LINK)" ]; then \
		ln -sfn $(LIB) $(DESTDIR)$(LIBDIR)/$(LIB_LINK); \
	fi
	install -m 0755 $(INSTALL_BINS) $(DESTDIR)$(BINDIR)/
	install -m 0644 include/cxd2880.h $(DESTDIR)$(INCLUDEDIR)/
	install -m 0644 $(PC) $(DESTDIR)$(PCDIR)/
	install -m 0644 man/cxd2880.1 $(DESTDIR)$(MANDIR)/man1/
	if [ "$(INSTALL_UDEV)" = 1 ]; then \
		for r in udev/*.rules; do \
			install -m 0644 "$$r" $(DESTDIR)$(UDEVDIR)/; \
		done; \
	fi

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/$(LIB) $(DESTDIR)$(LIBDIR)/$(DVB_LIB)
	if [ -n "$(LIB_LINK)" ]; then \
		rm -f $(DESTDIR)$(LIBDIR)/$(LIB_LINK); \
	fi
	rm -f $(DESTDIR)$(BINDIR)/$(CLI) $(DESTDIR)$(BINDIR)/$(PROBE)
	rm -f $(DESTDIR)$(INCLUDEDIR)/cxd2880.h
	rm -f $(DESTDIR)$(PCDIR)/$(PC)
	rm -f $(DESTDIR)$(MANDIR)/man1/cxd2880.1
	if [ "$(INSTALL_UDEV)" = 1 ]; then \
		rm -f $(DESTDIR)$(UDEVDIR)/99-cxd2880.rules \
			$(DESTDIR)$(UDEVDIR)/99-cxd2880-ch347.rules; \
	fi

clean:
	rm -rf $(BUILD) $(LIB) $(LIB_LINK) $(DVB_LIB) $(CLI) $(TUI) $(PROBE) $(PC)
