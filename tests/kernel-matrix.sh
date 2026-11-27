#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
#
# Build both modules against one kernel.org release, prepared from source:
#
#   tests/kernel-matrix.sh 6.6.163 \
#       https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.6.163.tar.xz \
#       08ca57ee614714958ffc6aa6451e34fb96fc398001e7e16ff7fc6dbfccb94688
#
# Needs build-essential, bc, bison, flex, libelf-dev, libssl-dev, kmod and
# curl. Set KERNEL_TARBALL to use a local tarball instead of downloading it.
set -euo pipefail

if [ $# -ne 3 ]; then
	echo "usage: $0 <version> <tarball url> <sha256>" >&2
	exit 2
fi
version="$1"
url="$2"
sha256="$3"

root="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

tarball="${KERNEL_TARBALL:-}"
if [ -z "$tarball" ]; then
	tarball="$work/linux-$version.tar.xz"
	curl -fsSL --retry 3 -o "$tarball" "$url"
fi
printf '%s  %s\n' "$sha256" "$tarball" | sha256sum -c --strict -

mkdir -p "$work/tree"
tar -xf "$tarball" -C "$work/tree"
kd="$work/tree/linux-$version"
make -s -C "$kd" defconfig
make -s -j"$(nproc)" -C "$kd" modules_prepare

cd "$root"
# A prepared tree has no Module.symvers, so module-wide symbol resolution is a
# warning: the kernel symbols live in the running kernel, not in the tree.
KBUILD_MODPOST_WARN=1 make -j"$(nproc)" KDIR="$kd" CXD2880_KMOD_GIT=matrix

for module in kmod/cxd2880.ko spi/cxd2880-spi.ko; do
	vermagic="$(modinfo -F vermagic "$module")"
	case "$vermagic" in
	"$version "*) ;;
	*) echo "$module: vermagic is '$vermagic', want $version" >&2; exit 1 ;;
	esac
	[ "$(modinfo -F cxd2880_kmod_git "$module")" = matrix ] ||
		{ echo "$module: the build stamp is missing" >&2; exit 1; }
done

echo "linux $version: both modules build and carry the stamp"
