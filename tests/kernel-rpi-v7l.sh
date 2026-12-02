#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Run in a disposable Debian Bookworm armhf container.
set -euo pipefail
export LC_ALL=C

test "$(dpkg --print-architecture)" = armhf
apt-get update
apt-get install -y --no-install-recommends build-essential ca-certificates curl gnupg kmod
curl -fsSL https://archive.raspberrypi.org/debian/raspberrypi.gpg.key |
	gpg --dearmor -o /usr/share/keyrings/raspberrypi.gpg
echo 'deb [signed-by=/usr/share/keyrings/raspberrypi.gpg] https://archive.raspberrypi.org/debian bookworm main' 	> /etc/apt/sources.list.d/raspi.list
apt-get update
apt-get install -y --no-install-recommends linux-headers-rpi-v7l

headers=(/usr/src/linux-headers-*-rpi-v7l)
test "${#headers[@]}" -eq 1
test -d "${headers[0]}"
release="$(cat "${headers[0]}/include/config/kernel.release")"
make -j"$(nproc)" KDIR="${headers[0]}" CXD2880_KMOD_GIT=matrix

for module in kmod/cxd2880.ko spi/cxd2880-spi.ko; do
	case "$(modinfo -F vermagic "$module")" in
	"$release "*) ;;
	*) echo "$module: expected vermagic for $release" >&2; exit 1 ;;
	esac
	test "$(modinfo -F cxd2880_kmod_git "$module")" = matrix
	elf="$(readelf -h "$module")"
	grep -Eq '^[[:space:]]*Class:[[:space:]]+ELF32$' <<< "$elf"
	grep -Eq '^[[:space:]]*Machine:[[:space:]]+ARM$' <<< "$elf"
done
echo "linux $release (armhf): both modules build as 32-bit ARM and carry the stamp"
