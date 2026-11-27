#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
#
# Build the source-only .deb twice from the same tree and the same
# SOURCE_DATE_EPOCH, and compare the results byte for byte. Needs dpkg-deb:
# run it on Debian or Ubuntu, or in the package container.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
	epoch="$SOURCE_DATE_EPOCH"
elif git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
	epoch="$(git -C "$root" show -s --format=%ct HEAD)"
else
	printf 'not a git checkout: set SOURCE_DATE_EPOCH\n' >&2
	exit 2
fi

for run in 1 2; do
	mkdir -p "$work/$run"
	(
		cd "$root"
		SOURCE_DATE_EPOCH="$epoch" DISTDIR="$work/$run" \
			packaging/build-deb.sh >/dev/null
	)
done

first="$(printf '%s' "$work/1/"*.deb)"
second="$(printf '%s' "$work/2/"*.deb)"
if ! cmp -s "$first" "$second"; then
	printf 'not reproducible:\n' >&2
	sha256sum "$first" "$second" >&2
	exit 1
fi

printf 'reproducible: %s\n' "$(sha256sum "$first")"
