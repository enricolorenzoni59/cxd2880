#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Build a single Linux .deb for the userspace driver.
#
#   ./packaging/build-deb.sh
#   VERSION=1.0.0 OUTDIR=/tmp/debs ./packaging/build-deb.sh
#
# The script stages the tree with the normal `make install` rules and then
# calls dpkg-deb. It does not fetch anything from the network: only make, cc,
# dpkg-deb and (optionally) fakeroot from the local system are used.
#
# The package is intentionally one binary package for now: library, optional
# DVB compatibility layer, CLI, probe, header, pkg-config file, udev rule and
# man page. Splitting the library and the headers into lib/deb-dev packages is
# future work; see docs/abi.md.

set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
top=$(CDPATH='' cd -- "$here/.." && pwd)

if [ "$(uname -s)" != Linux ]; then
	echo "build-deb.sh: a Linux host with dpkg-deb is required" >&2
	exit 1
fi
if ! command -v dpkg-deb >/dev/null 2>&1; then
	echo "build-deb.sh: dpkg-deb not found (install dpkg-dev)" >&2
	exit 1
fi
if ! command -v make >/dev/null 2>&1; then
	echo "build-deb.sh: make not found" >&2
	exit 1
fi

pkg=cxd2880
# The package version follows the public API major version. Override it for a
# release build.
if [ -z "${VERSION:-}" ]; then
	api=$(sed -n 's/^#define CXD2880_API_VERSION[[:space:]]*//p' \
		"$top/include/cxd2880.h")
	VERSION="${api:-1}.0.0"
fi

arch=${ARCH:-$(dpkg --print-architecture)}
multiarch=$(dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null || true)
if [ -n "$multiarch" ]; then
	libdir="/usr/lib/$multiarch"
else
	libdir="/usr/lib"
fi
outdir=${OUTDIR:-"$here/dist"}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT INT TERM
root="$work/root"

echo "==> building userspace ($pkg $VERSION, $arch)"
make -C "$top" clean >/dev/null
make -C "$top" >/dev/null

echo "==> staging install into $root"
make -C "$top" install \
	DESTDIR="$root" \
	PREFIX=/usr \
	LIBDIR="$libdir" \
	BINDIR=/usr/bin \
	INCLUDEDIR=/usr/include \
	PCDIR="$libdir/pkgconfig" \
	MANDIR=/usr/share/man \
	UDEVDIR=/usr/lib/udev/rules.d >/dev/null

# Sanity-check what make install put down before packaging it.
for f in \
	"$libdir/libcxd2880.so.1" \
	"$libdir/libcxd2880.so" \
	"$libdir/libcxd2880-dvb.so" \
	/usr/include/cxd2880.h \
	"$libdir/pkgconfig/cxd2880.pc" \
	/usr/bin/cxd2880 \
	/usr/bin/cxd2880-dvb-probe \
	/usr/share/man/man1/cxd2880.1 \
	/usr/lib/udev/rules.d/99-cxd2880.rules \
	/usr/lib/udev/rules.d/99-cxd2880-ch347.rules
do
	if [ ! -e "$root$f" ]; then
		echo "build-deb.sh: missing $f after install" >&2
		exit 1
	fi
done

depends=libc6
if command -v pkg-config >/dev/null 2>&1 &&
	pkg-config --exists libusb-1.0 2>/dev/null; then
	depends="$depends, libusb-1.0-0"
fi

installed_size=$(du -sk "$root" | cut -f1)
mkdir -p "$root/DEBIAN"
cat >"$root/DEBIAN/control" <<EOF
Package: $pkg
Version: $VERSION
Architecture: $arch
Maintainer: Enrico Lorenzoni <enrico@example.invalid>
Section: misc
Priority: optional
Depends: $depends
Installed-Size: $installed_size
Description: userspace driver for the Sony CXD2880 DVB-T/T2 demodulator
 libcxd2880 drives the demodulator over /dev/spidevB.C or a CH347 USB-SPI
 bridge, without a kernel module or DKMS build. This package contains the
 shared library, the optional DVB compatibility layer, the cxd2880(1) CLI,
 the backend probe, the public header, pkg-config metadata, the udev rules
 and the manual page.
EOF

# Debian md5sums cover regular files; the linker symlink is intentionally not
# listed.
(
	cd "$root"
	find . -path ./DEBIAN -prune -o -type f -print |
		sed 's|^\./||' |
		sort |
		while IFS= read -r f; do
			md5sum "$f"
		done >DEBIAN/md5sums
)

mkdir -p "$outdir"
deb="$outdir/${pkg}_${VERSION}_${arch}.deb"
if dpkg-deb --help 2>&1 | grep -q -- '--root-owner-group'; then
	dpkg-deb --root-owner-group --build "$root" "$deb" >/dev/null
elif command -v fakeroot >/dev/null 2>&1; then
	fakeroot dpkg-deb --build "$root" "$deb" >/dev/null
else
	echo "build-deb.sh: need dpkg-deb --root-owner-group or fakeroot" >&2
	exit 1
fi

echo "==> built $deb"
dpkg-deb --info "$deb"
dpkg-deb --contents "$deb"
