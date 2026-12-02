# SPDX-License-Identifier: GPL-2.0
#
# Build the minimal example against an installed libcxd2880.
#
#   make
#   make CXD2880_CFLAGS=-I/tmp/stage/usr/local/include \
#        CXD2880_LIBS="-L/tmp/stage/usr/local/lib -lcxd2880"
#
# The defaults use pkg-config, so a normal install needs no variables:
#
#   make
#   PKG_CONFIG_PATH=/tmp/stage/usr/local/lib/pkgconfig make

CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra

# An explicit CXD2880_CFLAGS/CXD2880_LIBS pair overrides pkg-config, which is
# what a staged install (or a cross build) usually needs.
CXD2880_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags cxd2880 2>/dev/null)
CXD2880_LIBS ?= $(shell $(PKG_CONFIG) --libs cxd2880 2>/dev/null)

.PHONY: all clean

all: stream

stream: stream.c
	$(CC) $(CFLAGS) $(CXD2880_CFLAGS) -o $@ $< $(LDFLAGS) $(CXD2880_LIBS)

clean:
	rm -rf stream stream.dSYM
