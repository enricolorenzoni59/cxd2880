#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# The kernel ring buffer is shared with every other driver on the host, and
# Tvheadend tunes the frontend continuously while it scans. A message at info
# level on a path that runs per tune, per lock or per status read fills the
# buffer in a few hours and pushes out the errors of other devices. Those
# messages go through cxd2880_op_log() (kmod/cxd2880_log.h): dev_dbg by
# default, info level only while the tune_log module parameter is set.
#
# Info level is kept for the messages a probe, an attach or a remove prints
# once, and for the tnrdmd create failure in cxd2880_init, which only prints
# when the frontend cannot start. They are listed below: a new pr_info or
# dev_info has to be added here deliberately, after checking that it does not
# run per operation. An entry that no longer matches a call fails too, so the
# list cannot keep permissions for messages that are gone.
#
#   sh tests/test_log_levels.sh

set -eu

here=$(dirname "$0")
repo=$(cd "$here/.." && pwd)
failures=0
checked=0

# One entry per line: the file, a colon, then a fixed string matched against
# the line of the call in that file.
allowed='kmod/cxd2880_top.c:"SPI max frequency=%u Hz\n"
kmod/cxd2880_top.c:"chip id register 0xfd raw=0x%02x\n"
kmod/cxd2880_top.c:"CXD2880 driver version: Ver %s\n"
kmod/cxd2880_top.c:"cxd2880 tnrdmd create failed %d\n"
kmod/cxd2880_log.h:dev_info(dev, fmt, ##__VA_ARGS__)
spi/cxd2880-spi.c:"adapter number requested: %d\n"
spi/cxd2880-spi.c:"Sony CXD2880 has successfully attached.\n"
spi/cxd2880-spi.c:"cxd2880_spi remove ok.\n"'

calls=$(cd "$repo" &&
	grep -n -E '(pr_info|dev_info)\(' kmod/*.c kmod/*.h spi/*.c spi/*.h ||
	true)

# matches <call> <entry>: is the call the one the entry allows?
#
# The message has to be the first string argument of the call and the line has
# to continue with ',', ';' or ')' after it. Without that, a different message
# that merely starts with the allowed text ("msg\n" " more") or one passed as
# a later argument ("%s", "msg\n") would pass. The single unquoted entry is
# the dev_info inside cxd2880_op_log(), which is the macro itself.
matches()
{
	file=${2%%:*}
	message=${2#*:}

	case "$1" in
	"$file":*:*) line=${1#*:*:} ;;
	*) return 1 ;;
	esac

	case "$line" in
	*"$message"*) ;;
	*) return 1 ;;
	esac

	prefix=${line%%"$message"*}
	rest=${line#*"$message"}

	# A string before it means the allowed text is not the message but
	# part of another argument.
	case "$prefix" in
	*'"'*) return 1 ;;
	esac

	case "$rest" in
	,*) return 0 ;;
	\;*) return 0 ;;
	')'*) return 0 ;;
	esac

	return 1
}

# The matcher has to reject the two ways a message can look allowed without
# being the one the list permits.
self_test()
{
	entry='kmod/example.c:"msg\n"'
	ok='kmod/example.c:10:	dev_info(dev, "msg\n", 1);'
	concat='kmod/example.c:11:	dev_info(dev, "msg\n" " more", 1);'
	later='kmod/example.c:12:	dev_info(dev, "%s", "msg\n");'
	macro='kmod/cxd2880_log.h:20:		dev_info(dev, fmt, ##__VA_ARGS__);'
	macro_entry='kmod/cxd2880_log.h:dev_info(dev, fmt, ##__VA_ARGS__)'

	if ! matches "$ok" "$entry"; then
		fail "the matcher rejects the message the list allows"
	fi
	if matches "$concat" "$entry"; then
		fail "the matcher accepts a message that only starts with it"
	fi
	if matches "$later" "$entry"; then
		fail "the matcher accepts the message as a later argument"
	fi
	if ! matches "$macro" "$macro_entry"; then
		fail "the matcher rejects the dev_info inside cxd2880_op_log()"
	fi
}

self_test

while IFS= read -r call; do
	[ -n "$call" ] || continue
	checked=$((checked + 1))
	found=no
	while IFS= read -r entry; do
		if matches "$call" "$entry"; then
			found=yes
			break
		fi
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

while IFS= read -r entry; do
	found=no
	while IFS= read -r call; do
		if matches "$call" "$entry"; then
			found=yes
			break
		fi
	done <<EOF
$calls
EOF
	if [ "$found" = no ]; then
		printf 'FAIL: allowed entry matches no call: %s\n' "$entry" >&2
		failures=$((failures + 1))
	fi
done <<EOF
$allowed
EOF

if [ "$checked" -eq 0 ]; then
	echo "FAIL: no pr_info/dev_info found, the search is broken" >&2
	failures=$((failures + 1))
fi

if [ "$failures" -ne 0 ]; then
	echo "$failures log level check(s) failed" >&2
	exit 1
fi

echo "all $checked info-level messages are one-time or gated by tune_log"
