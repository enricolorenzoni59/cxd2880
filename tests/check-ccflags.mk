# SPDX-License-Identifier: GPL-2.0
#
# Included by tests/test_build.sh to inspect the flags the kbuild files add
# to the external build, without needing kernel headers.
#
#   make -s -f check-ccflags.mk MODULE=kmod|spi [CXD2880_KMOD_GIT=...] print

KBUILD_EXTMOD := yes

ifeq ($(MODULE),spi)
include ../spi/Makefile
else
include ../kmod/Makefile
endif

print:
	@printf '%s\n' '$(ccflags-y)'
