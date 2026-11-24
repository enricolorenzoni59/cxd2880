# SPDX-License-Identifier: GPL-2.0
#
# Host-side tests for the debugfs register command parser and dump formatter.
# They compile kmod/cxd2880_dbg_regs.h for the host and load no module.
#
#   make            run the plain tests
#   make asan       AddressSanitizer and UndefinedBehaviorSanitizer
#   make tsan       ThreadSanitizer
#   make coverage   line and branch coverage, needs gcovr 7 or newer
#   make clean
#
# The sanitizer variants need a compiler with the matching runtime: GCC or
# clang on Linux, Apple clang on macOS.

CC ?= cc

OPT ?= -O2 -g
V ?= plain
BUILD := build/$(V)
OBJ := $(BUILD)/test_regs.o
BIN := $(BUILD)/test_regs
HEADERS := kernel_shim.h ../kmod/cxd2880_dbg_regs.h

CFLAGS ?=
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?= -lpthread

# gcov needs absolute source paths to find a header compiled from ../kmod.
COV_ABS := $(shell $(CC) -fprofile-abs-path -x c -E /dev/null >/dev/null 2>&1 \
	&& echo -fprofile-abs-path)

# gcov reports negative branch counts on some GCC versions; gcovr 7 can skip
# them, older versions cannot parse them at all.
GCOVR_IGNORE := $(shell gcovr --gcov-ignore-parse-errors=negative_hits.warn \
	--version >/dev/null 2>&1 && \
	echo --gcov-ignore-parse-errors=negative_hits.warn)

ifeq ($(V),asan)
SAN := -fsanitize=address,undefined -fno-sanitize-recover=all \
       -fno-omit-frame-pointer
endif
ifeq ($(V),tsan)
SAN := -fsanitize=thread -fno-omit-frame-pointer
endif
ifeq ($(V),cov)
OPT := -O0 -g
COV := --coverage $(COV_ABS)
LDFLAGS += --coverage
endif

WARN := -Wall -Wextra -Werror
DEFS := -D_GNU_SOURCE -DCXD2880_DBG_REGS_HOST -I../kmod
ALL_CFLAGS := $(OPT) $(WARN) $(DEFS) $(CFLAGS) $(CPPFLAGS) $(SAN) $(COV)
GCOVR := gcovr $(GCOVR_IGNORE) --root .. \
	--filter '.*cxd2880_dbg_regs\.h'

.PHONY: all test plain run asan tsan coverage clean

all: test

test:
	$(MAKE) V=plain run

plain: test

asan:
	$(MAKE) V=asan run

tsan:
	$(MAKE) V=tsan run

coverage:
	$(MAKE) V=cov run
	@mkdir -p build/cov
	$(GCOVR) --txt --txt-metric line --fail-under-line 95 > build/cov/coverage.txt
	cat build/cov/coverage.txt
	$(GCOVR) --txt --txt-metric branch
	@mkdir -p build/cov/coverage
	$(GCOVR) --html-details build/cov/coverage/index.html

run: $(BIN)
	./$(BIN)

$(OBJ): test_regs.c $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(ALL_CFLAGS) -c -o $@ test_regs.c

$(BIN): $(OBJ)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

clean:
	rm -rf build
