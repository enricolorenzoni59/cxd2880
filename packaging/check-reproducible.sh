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

# Both builds only need the same epoch, so the commit timestamp is a
# convenience, not a requirement: a container may not trust the bind-mounted
# checkout and git refuses to answer, which used to fail the check.
epoch="${SOURCE_DATE_EPOCH:-}"
if [ -z "$epoch" ]; then
	epoch="$(git -C "$root" show -s --format=%ct HEAD 2>/dev/null || true)"
fi
epoch="${epoch:-1}"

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
