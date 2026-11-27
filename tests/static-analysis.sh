#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
#
# Run the semantic checkers over both modules: sparse on every file, then
# smatch at a pinned commit. Needs a 6.6+ kernel tree, sparse, git and the
# smatch build dependencies (libssl-dev, libsqlite3-dev).
#
#   KDIR=/lib/modules/$(uname -r)/build tests/static-analysis.sh
#
# Lines matching tests/static-analysis.allow are ignored; keep it empty
# unless the finding is in code inherited from the vendor driver.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
smatch_commit=5189e3fb018b783a26dcb45c02c114c1d1aad290

if [ -z "${KDIR:-}" ]; then
	for candidate in /usr/src/linux-headers-*-arm64 \
			 /usr/src/linux-headers-*-amd64 \
			 /usr/src/linux-headers-*-generic; do
		if [ -d "$candidate" ]; then
			KDIR="$candidate"
			break
		fi
	done
fi
if [ -z "${KDIR:-}" ] || [ ! -d "$KDIR" ]; then
	printf 'KDIR must point at a 6.6+ kernel tree\n' >&2
	exit 2
fi

smatch="${SMATCH:-}"
if [ -z "$smatch" ]; then
	smatch_dir="$(mktemp -d)"
	trap 'rm -rf "$smatch_dir"' EXIT
	git clone -q https://github.com/error27/smatch "$smatch_dir/smatch"
	git -C "$smatch_dir/smatch" checkout -q "$smatch_commit"
	make -s -j"$(nproc)" -C "$smatch_dir/smatch" smatch >/dev/null 2>&1
	smatch="$smatch_dir/smatch/smatch"
fi

allow="$root/tests/static-analysis.allow"

check()
{
	local name="$1" checker="$2" log rc=0 found
	log="$(mktemp)"
	# shellcheck disable=SC2086 # the checker is a command with arguments
	make -C "$root" KDIR="$KDIR" C=2 CHECK="$checker" \
		kmod spi >"$log" 2>&1 || rc=$?

	found="$(grep -E 'warning:|error:' "$log" || true)"
	if [ -r "$allow" ] && [ -n "$found" ]; then
		found="$(printf '%s\n' "$found" | grep -v -E -f "$allow" || true)"
	fi
	if [ -n "$found" ]; then
		printf '%s:\n%s\n' "$name" "$found" >&2
		return 1
	fi

	# A build that failed without a warning line checked nothing: say so
	# instead of reporting a clean analysis.
	if [ "$rc" -ne 0 ]; then
		printf '%s: the build failed (exit %d):\n' "$name" "$rc" >&2
		tail -n 20 "$log" >&2
		return 1
	fi

	printf '%s: clean\n' "$name"
}

status=0
check sparse sparse || status=1
check smatch "$smatch -p=kernel" || status=1
exit "$status"
