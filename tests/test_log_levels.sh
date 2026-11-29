#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# The kernel ring buffer is shared with every other driver on the host, and
# Tvheadend tunes the frontend continuously while it scans. A message at info
# level on a path that runs per tune, per lock or per status read fills the
# buffer in a few hours and pushes out the errors of other devices. Those
# messages belong to dynamic debug (dev_dbg/pr_debug).
#
# Info level is kept for the messages a probe, an attach or a remove prints
# once, and for the tnrdmd create failure in cxd2880_init, which only prints
# when the frontend cannot start. They are listed below: a new pr_info or
# dev_info has to be added here deliberately, after checking that it does not
# run per operation.
#
#   sh tests/test_log_levels.sh

set -eu

here=$(dirname "$0")
repo=$(cd "$here/.." && pwd)
failures=0
checked=0

# One fixed string per line, matched against the line of the call.
allowed='"SPI max frequency=%u Hz\n"
"chip id register 0xfd raw=0x%02x\n"
"CXD2880 driver version: Ver %s\n"
"cxd2880 tnrdmd create failed %d\n"
"adapter number requested: %d\n"
"Sony CXD2880 has successfully attached.\n"
"cxd2880_spi remove ok.\n"'

calls=$(cd "$repo" && grep -n -E '(pr_info|dev_info)\(' kmod/*.c spi/*.c || true)

while IFS= read -r call; do
	[ -n "$call" ] || continue
	checked=$((checked + 1))
	found=no
	while IFS= read -r message; do
		case "$call" in
		*"$message"*)
			found=yes
			break
			;;
		esac
	done <<EOF
$allowed
EOF
	if [ "$found" = no ]; then
		printf 'FAIL: info-level message outside probe/attach: %s\n' "$call" >&2
		failures=$((failures + 1))
	fi
done <<EOF
$calls
EOF

if [ "$checked" -eq 0 ]; then
	echo "FAIL: no pr_info/dev_info found, the search is broken" >&2
	failures=$((failures + 1))
fi

if [ "$failures" -ne 0 ]; then
	echo "$failures info-level message(s) outside probe/attach" >&2
	exit 1
fi

echo "all $checked info-level messages are one-time messages"
