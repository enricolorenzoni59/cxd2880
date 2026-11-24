# Build as external module:
#   make -C /lib/modules/$(uname -r)/build M=$PWD modules
#
# If built separately from cxd2880 frontend objects, pass:
#   KBUILD_EXTRA_SYMBOLS=../kmod/Module.symvers

obj-m += cxd2880-spi.o
ccflags-y += -I$(src)/../kmod -DCXD2880_EXTERNAL_MODULE

CXD2880_KMOD_GIT ?= $(shell git -C $(src)/.. rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
ccflags-y += -DCXD2880_KMOD_GIT=\"$(CXD2880_KMOD_GIT)\"
