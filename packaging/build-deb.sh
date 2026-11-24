#!/bin/bash
# Build cxd2880-kmod-dkms_<version>_all.deb from this checkout.
# Architecture: all - nothing is compiled here, DKMS compiles on the target.
#
#   packaging/build-deb.sh              -> dist/*.deb
#   VERSION=1.4.1+azc.1 packaging/build-deb.sh
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

git_ok() { git -C "$root" rev-parse --git-dir >/dev/null 2>&1; }

# 1.4.1 is CXD2880_TNRDMD_DRIVER_VERSION from the Sony sources; the suffix makes
# every build identifiable and sorts after the upstream version.
# The version is always derived from the commit, never from the tag: a build from
# the tagged commit and a build from the same commit without a tag must produce
# the same version, and a later commit must always compare greater (apt refuses
# what it sees as a downgrade). Releases are tagged v1.4.1-azc.N for humans.
if [ -z "${VERSION:-}" ]; then
	if git_ok; then
		VERSION="1.4.1+azc.$(git rev-list --count HEAD).g$(git rev-parse --short=7 HEAD)"
	else
		VERSION="1.4.1+azc.0"
	fi
fi

pkg=cxd2880-kmod-dkms
work="$(mktemp -d)"
chmod 0755 "$work"
trap 'rm -rf "$work"' EXIT

src="$work/usr/src/cxd2880-kmod-$VERSION"
doc="$work/usr/share/doc/$pkg"
mkdir -p "$src" "$doc" "$work/DEBIAN" "$root/dist"

install -d "$work/usr/src"
cp -a kmod spi Makefile LICENSE README.md NOTICE "$src/"
for dest in "$src" "$doc"; do
	mkdir -p "$dest/docs" "$dest/overlays"
	cp docs/cxd2880-registers.md "$dest/docs/"
	cp overlays/README.md "$dest/overlays/"
done
cp overlays/Makefile overlays/tv-hat-spi0.dts overlays/tv-hat-spi1.dts "$src/overlays/"
sed "s/@VERSION@/$VERSION/" packaging/dkms.conf.in > "$src/dkms.conf"

sed "s/@VERSION@/$VERSION/" packaging/debian/control.in > "$work/DEBIAN/control"
for f in postinst prerm; do
	sed "s/@VERSION@/$VERSION/" "packaging/debian/$f" > "$work/DEBIAN/$f"
	chmod 0755 "$work/DEBIAN/$f"
done

cat > "$doc/copyright" <<'EOF'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: cxd2880
Source: https://github.com/enricolorenzoni59/cxd2880
Comment: Out-of-tree fork of the in-tree Linux CXD2880 driver. Unofficial,
 not affiliated with Sony. Every source file keeps its own SPDX header.

Files: *
Copyright: 2016, 2017, 2018 Sony Semiconductor Solutions Corporation
           2026 Enrico Lorenzoni
License: GPL-2.0

License: GPL-2.0
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.
 .
 On Debian systems the complete text of the GNU General Public License
 version 2 is in /usr/share/common-licenses/GPL-2.
EOF
cp README.md NOTICE "$doc/"
if git_ok; then
	{
		printf '%s (%s) unstable; urgency=medium\n\n' "$pkg" "$VERSION"
		git log --format='  * %s' -20
		printf '\n -- Enrico Lorenzoni <enricolorenzoni59@gmail.com>  %s\n' \
			"$(date -R)"
	} | gzip -9n > "$doc/changelog.Debian.gz"
fi

deb="$root/dist/${pkg}_${VERSION}_all.deb"
dpkg-deb --root-owner-group -Zxz --build "$work" "$deb" >/dev/null
echo "$deb"
