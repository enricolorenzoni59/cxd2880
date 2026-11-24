#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Exercise the debugfs regs file with the protocol the README documents: every
# worker keeps one descriptor open and writes a request before each read.
#
#   sudo tests/regs-stress.sh /sys/kernel/debug/cxd2880/spi0.0/regs
#   sudo tests/regs-stress.sh <regs> [workers] [rounds] [check_dmesg]
#
# Run it against a kernel built with KASAN or KCSAN (see docs/testing.md): the
# concurrent workers are what made the old device-wide request race report.
# Register writes are not exercised on purpose, they can require a power
# cycle to recover.
#
# Exit status is non-zero after a wrong reply, a rejected valid command or a
# sanitizer report in dmesg.

set -eu

regs=${1:?usage: regs-stress.sh <regs> [workers] [rounds] [check_dmesg]}
workers=${2:-4}
rounds=${3:-200}
check_dmesg=${4:-1}
fail=0

if [ ! -r "$regs" ] || [ ! -w "$regs" ]; then
	echo "$regs: not readable and writable, run as root" >&2
	exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# One worker: a fresh descriptor must have no request yet, a one byte dump
# must be two hex digits and a four byte dump must be four registers.
worker()
{
	id=$1
	round=0

	while [ "$round" -lt "$rounds" ]; do
		exec 3<>"$regs"

		reply=$(cat <&3)
		if [ -n "$reply" ]; then
			echo "worker $id: fresh descriptor returned '$reply'" >&2
			return 1
		fi

		printf '%s\n' 'sys 0 0xfd 1' >&3
		reply=$(cat <&3)
		case $reply in
		[0-9a-f][0-9a-f])
			;;
		*)
			echo "worker $id: chip id reply '$reply'" >&2
			return 1
			;;
		esac

		printf '%s\n' 'sys 0 0 4' >&3
		reply=$(cat <&3)
		# shellcheck disable=SC2086
		set -- $reply
		if [ $# -ne 4 ]; then
			echo "worker $id: $# registers instead of 4" >&2
			return 1
		fi

		if printf '%s\n' 'sys 0 0 0' >&3 2>/dev/null; then
			echo "worker $id: a zero length request was accepted" >&2
			return 1
		fi

		exec 3<&-
		round=$((round + 1))
	done

	return 0
}

if [ "$check_dmesg" = 1 ]; then
	dmesg > "$work/before" 2>/dev/null || true
	lines=$(wc -l < "$work/before")
fi

pids=
id=0
while [ "$id" -lt "$workers" ]; do
	worker "$id" &
	pids="$pids $!"
	id=$((id + 1))
done
for pid in $pids; do
	wait "$pid" || fail=1
done

if [ "$check_dmesg" = 1 ]; then
	dmesg > "$work/after" 2>/dev/null || true
	after=$(wc -l < "$work/after")
	if [ "$after" -ge "$lines" ]; then
		tail -n "+$((lines + 1))" "$work/after" > "$work/run"
		if grep -Eqi 'KASAN|KCSAN|UBSAN|BUG:|WARNING:|general protection' \
			"$work/run"; then
			echo "sanitizer report in dmesg during the run:" >&2
			cat "$work/run" >&2
			fail=1
		fi
	else
		echo "note: dmesg wrapped, run it again with fewer rounds" >&2
	fi
fi

if [ "$fail" -ne 0 ]; then
	echo "regs stress test failed" >&2
	exit 1
fi

echo "regs stress test passed: $workers worker(s), $rounds round(s)"
