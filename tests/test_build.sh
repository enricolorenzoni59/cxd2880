#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Tests for the top-level build system. They need no kernel headers: the
# install path, the guards and the module stamp flags are all observable
# from the Makefiles alone. A stub modinfo reads the vermagic of the fake
# modules, so the install checks run without kmod.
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

# A tree with built modules. Each fake module records its vermagic, which is
# what install compares with the target release.
built_tree()
{
	make_tree "$1"
	printf 'vermagic=%s SMP preempt mod_unload aarch64\n' "$2" \
		> "$1/kmod/cxd2880.ko"
	printf 'vermagic=%s SMP preempt mod_unload aarch64\n' "$2" \
		> "$1/spi/cxd2880-spi.ko"
}

# A directory that looks like an installed kernel tree.
fake_kernel()
{
	mkdir -p "$1/include/config"
	if [ "$2" != "-" ]; then
		echo "$2" > "$1/include/config/kernel.release"
	else
		rm -f "$1/include/config/kernel.release"
	fi
}

installed_under()
{
	test -f "$1/lib/modules/$2/$3/cxd2880.ko" &&
		test -f "$1/lib/modules/$2/$3/cxd2880-spi.ko"
}

# modinfo stub: print the vermagic line of a fake module.
mkdir -p "$work/bin"
cat > "$work/bin/modinfo" <<'EOF'
#!/bin/sh
if [ "$1" = "-F" ] && [ "$2" = "vermagic" ] && [ -r "$3" ]; then
	sed -n 's/^vermagic=//p' "$3"
	exit 0
fi
exit 1
EOF
chmod +x "$work/bin/modinfo"

release="6.12.99-test+rpt-rpi-v8"
tree="$work/install"
stage="$work/stage"
built_tree "$tree" "$release"
fake_kernel "$work/kernel" "$release"

# install must use the release recorded in KDIR, not the running kernel.
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel" \
	DESTDIR="$stage" install >"$work/install.log" 2>&1; then
	if installed_under "$stage" "$release" "updates/cxd2880-kmod"; then
		pass "install uses the release from KDIR"
	else
		fail "install did not use the release from KDIR: $(find "$stage" -name '*.ko' 2>/dev/null)"
	fi
else
	fail "install failed: $(cat "$work/install.log")"
fi

# uninstall removes the staged modules.
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel" \
	DESTDIR="$stage" uninstall >"$work/uninstall.log" 2>&1; then
	if [ ! -e "$stage/lib/modules/$release/updates/cxd2880-kmod/cxd2880.ko" ] &&
		[ ! -e "$stage/lib/modules/$release/updates/cxd2880-kmod/cxd2880-spi.ko" ]; then
		pass "uninstall removes the staged modules"
	else
		fail "uninstall left the modules behind"
	fi
else
	fail "uninstall failed: $(cat "$work/uninstall.log")"
fi

# install must not compile as root, and must say what is missing.
tree="$work/empty"
make_tree "$tree"
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel" \
	DESTDIR="$work/stage-empty" install \
	>"$work/empty.log" 2>"$work/empty.err"; then
	fail "install accepted a tree without built modules"
elif grep -qi "run make" "$work/empty.err"; then
	pass "install without modules asks for a build first"
else
	fail "install without modules: $(cat "$work/empty.err")"
fi

# Modules without a vermagic cannot be matched to a kernel and are refused.
tree="$work/novermagic"
make_tree "$tree"
: > "$tree/kmod/cxd2880.ko"
: > "$tree/spi/cxd2880-spi.ko"
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel" \
	DESTDIR="$work/stage-novermagic" install \
	>"$work/novermagic.log" 2>"$work/novermagic.err"; then
	fail "install accepted modules without a vermagic"
elif grep -qi "run make" "$work/novermagic.err"; then
	pass "install without a vermagic asks for a build first"
else
	fail "install without a vermagic: $(cat "$work/novermagic.err")"
fi

# The destination must record a release: no silent fallback to uname -r.
tree="$work/norelease"
make_tree "$tree"
built_tree "$tree" "$release"
fake_kernel "$work/kernel-norelease" "-"
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel-norelease" \
	DESTDIR="$work/stage-norelease" install \
	>"$work/norelease.log" 2>"$work/norelease.err"; then
	fail "install accepted a KDIR without a recorded release"
elif grep -qi "does not record a kernel release" "$work/norelease.err"; then
	pass "install requires a release from KDIR"
else
	fail "missing release message: $(cat "$work/norelease.err")"
fi

# Modules built for one kernel must not land under another one.
fake_kernel "$work/kernel-other" "6.12.100-other"
tree="$work/mismatch"
stage="$work/stage-mismatch"
built_tree "$tree" "$release"
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel-other" \
	DESTDIR="$stage" install >"$work/mismatch.log" 2>"$work/mismatch.err"; then
	fail "install accepted modules built for another kernel"
elif grep -qi "built for" "$work/mismatch.err"; then
	if [ ! -e "$stage" ]; then
		pass "install refuses modules built for another kernel"
	else
		fail "refused install still wrote to the staging directory"
	fi
else
	fail "mismatched install: $(cat "$work/mismatch.err")"
fi

# KVER asserts the release for a tree that does not record one.
tree="$work/kver"
stage="$work/stage-kver"
built_tree "$tree" "9.9.9-other"
if PATH="$work/bin:$PATH" make -C "$tree" KDIR="$work/kernel-norelease" \
	KVER="9.9.9-other" DESTDIR="$stage" install \
	>"$work/kver.log" 2>&1; then
	if installed_under "$stage" "9.9.9-other" "updates/cxd2880-kmod"; then
		pass "KVER asserts the install directory"
	else
		fail "KVER ignored: $(find "$stage" -name '*.ko' 2>/dev/null)"
	fi
else
	fail "install with KVER failed: $(cat "$work/kver.log")"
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

# Production objects and tests both include the errno shim, but a test may
# include the host <errno.h> first. The shim must then keep the host values
# instead of redefining them, so both translation units compare the same
# numbers, and -Werror still lets the header compile.
errno_src="$work/errno.c"
cat > "$errno_src" <<'EOF'
#include <errno.h>
static const int host_eagain = EAGAIN;
static const int host_enodata = ENODATA;
static const int host_eopnotsupp = EOPNOTSUPP;
static const int host_etimedout = ETIMEDOUT;
static const int host_ecanceled = ECANCELED;
#include <linux/errno.h>
int main(void)
{
	return EAGAIN != host_eagain || ENODATA != host_enodata ||
	       EOPNOTSUPP != host_eopnotsupp || ETIMEDOUT != host_etimedout ||
	       ECANCELED != host_ecanceled;
}
EOF
if "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -I "$repo/tests/include" \
	"$errno_src" -o "$work/errno" >"$work/errno.log" 2>&1; then
	if "$work/errno"; then
		pass "the errno shim keeps the host errno values"
	else
		fail "the errno shim changed a host errno value"
	fi
else
	fail "the errno shim conflicts with the host errno header: $(cat "$work/errno.log")"
fi

if [ "$failures" -ne 0 ]; then
	echo "$failures test(s) failed" >&2
	exit 1
fi

echo "all build tests passed"
