#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Tests for the top-level build system. They need no kernel headers: the
# install path, the guards and the module stamp flags are all observable
# from the Makefiles alone.
#
#   sh tests/test_build.sh

set -eu

here=$(dirname "$0")
repo=$(cd "$here/.." && pwd)
work=$(mktemp -d)
failures=0

cleanup()
{
	rm -rf "$work"
}
trap cleanup EXIT INT TERM

pass()
{
	echo "ok: $*"
}

fail()
{
	echo "FAIL: $*" >&2
	failures=$((failures + 1))
}

# A copy of the build files, so no test writes to the checkout.
make_tree()
{
	mkdir -p "$1/kmod" "$1/spi"
	cp "$repo/Makefile" "$1/Makefile"
	cp "$repo/kmod/Makefile" "$1/kmod/Makefile"
	cp "$repo/spi/Makefile" "$1/spi/Makefile"
}

built_tree()
{
	make_tree "$1"
	: > "$1/kmod/cxd2880.ko"
	: > "$1/spi/cxd2880-spi.ko"
}

# A directory that looks like an installed kernel tree.
fake_kernel()
{
	mkdir -p "$1/include/config"
	echo "$2" > "$1/include/config/kernel.release"
}

installed_under()
{
	test -f "$1/lib/modules/$2/$3/cxd2880.ko" &&
		test -f "$1/lib/modules/$2/$3/cxd2880-spi.ko"
}

# install must use the release recorded in KDIR, not the running kernel.
tree="$work/install"
stage="$work/stage"
built_tree "$tree"
fake_kernel "$work/kernel" "6.12.99-test+rpt-rpi-v8"
if make -C "$tree" KDIR="$work/kernel" DESTDIR="$stage" install \
	>"$work/install.log" 2>&1; then
	if installed_under "$stage" "6.12.99-test+rpt-rpi-v8" \
		"updates/cxd2880-kmod"; then
		pass "install uses the release from KDIR"
	else
		fail "install did not use the release from KDIR: $(find "$stage" -name '*.ko' 2>/dev/null)"
	fi
else
	fail "install failed: $(cat "$work/install.log")"
fi

# uninstall removes the staged modules.
stage="$work/stage"
if make -C "$tree" KDIR="$work/kernel" DESTDIR="$stage" uninstall \
	>"$work/uninstall.log" 2>&1; then
	if [ ! -e "$stage/lib/modules/6.12.99-test+rpt-rpi-v8/updates/cxd2880-kmod/cxd2880.ko" ] &&
		[ ! -e "$stage/lib/modules/6.12.99-test+rpt-rpi-v8/updates/cxd2880-kmod/cxd2880-spi.ko" ]; then
		pass "uninstall removes the staged modules"
	else
		fail "uninstall left the modules behind"
	fi
else
	fail "uninstall failed: $(cat "$work/uninstall.log")"
fi

# KVER still overrides the directory, for staging another kernel.
stage="$work/stage-kver"
if make -C "$tree" KDIR="$work/kernel" KVER="9.9.9-other" \
	DESTDIR="$stage" install >"$work/kver.log" 2>&1; then
	if installed_under "$stage" "9.9.9-other" "updates/cxd2880-kmod"; then
		pass "KVER overrides the install directory"
	else
		fail "KVER override ignored: $(find "$stage" -name '*.ko' 2>/dev/null)"
	fi
else
	fail "install with KVER failed: $(cat "$work/kver.log")"
fi

# install must not compile as root, and must say what is missing.
tree="$work/empty"
make_tree "$tree"
if make -C "$tree" KDIR="$work/kernel" DESTDIR="$work/stage-empty" install \
	>"$work/empty.log" 2>"$work/empty.err"; then
	fail "install accepted a tree without built modules"
elif grep -qi "run make" "$work/empty.err"; then
	pass "install without modules asks for a build first"
else
	fail "install without modules: $(cat "$work/empty.err")"
fi

# A missing KDIR fails with a hint about the header package.
tree="$work/headers"
make_tree "$tree"
if make -C "$tree" KDIR="$work/absent" kmod \
	>"$work/headers.log" 2>"$work/headers.err"; then
	fail "build accepted a missing KDIR"
elif grep -qi "linux-headers" "$work/headers.err"; then
	pass "missing headers explain which package to install"
else
	fail "missing headers message: $(cat "$work/headers.err")"
fi

# clean still works after a kernel upgrade removed the headers.
tree="$work/clean"
make_tree "$tree"
touch "$tree/kmod/cxd2880_top.o" "$tree/kmod/cxd2880.ko" \
	"$tree/kmod/.cxd2880.o.cmd" "$tree/spi/cxd2880-spi.ko"
if make -C "$tree" KDIR="$work/absent" clean \
	>"$work/clean.log" 2>"$work/clean.err"; then
	if [ ! -e "$tree/kmod/cxd2880_top.o" ] &&
		[ ! -e "$tree/kmod/cxd2880.ko" ] &&
		[ ! -e "$tree/kmod/.cxd2880.o.cmd" ] &&
		[ ! -e "$tree/spi/cxd2880-spi.ko" ]; then
		pass "clean removes the artefacts without headers"
	else
		fail "clean left artefacts behind"
	fi
else
	fail "clean failed without headers: $(cat "$work/clean.err")"
fi

# The build stamp flag is only added when there is a value.
module_flags()
{
	(cd "$repo/tests" && make -s -f check-ccflags.mk MODULE="$1" \
		CXD2880_KMOD_GIT="$2" print)
}

for module in kmod spi; do
	flags=$(module_flags "$module" "v1.2.3-4-gabc")
	case $flags in
	*'-DCXD2880_KMOD_GIT=\"v1.2.3-4-gabc\"'*)
		pass "$module carries the build stamp flag"
		;;
	*)
		fail "$module stamp flag missing: $flags"
		;;
	esac

	flags=$(module_flags "$module" "")
	case $flags in
	*CXD2880_KMOD_GIT*)
		fail "$module defines an empty build stamp: $flags"
		;;
	*)
		pass "$module omits the stamp flag when unset"
		;;
	esac
done

if [ "$failures" -ne 0 ]; then
	echo "$failures test(s) failed" >&2
	exit 1
fi

echo "all build tests passed"
