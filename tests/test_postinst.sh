#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# The upgrade path in packaging/debian/postinst restores the previous version
# when the new one does not take over. That decision is restore_needed(), and
# it is the part worth testing: the DKMS calls around it cannot be exercised
# without a build. Source the function and drive it with stubs.
#
#   sh tests/test_postinst.sh

set -eu

here=$(dirname "$0")
repo=$(cd "$here/.." && pwd)
failures=0

fail()
{
	echo "FAIL: $*" >&2
	failures=$((failures + 1))
}

# The primitives restore_needed() talks to.
has_modules()
{
	[ "${STUB_HAS_MODULES}" = yes ]
}

installed_version()
{
	printf '%s\n' "${STUB_INSTALLED}"
}

# Read by the function the test sources below; exported so shellcheck sees a
# reader too.
export VERSION=2.0
export previous=
export DKMS_DIR=

eval "$(sed -n '/^restore_needed()/,/^}/p' "$repo/packaging/debian/postinst")"

expect()
{
	description=$1
	want=$2

	if restore_needed; then got=yes; else got=no; fi
	[ "$got" = "$want" ] ||
		fail "$description: restore_needed returned $got, want $want"
}

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
upgrade_source="$tmp/old/upgrade-source"
mkdir -p "$upgrade_source"
DKMS_DIR=$tmp

previous=
STUB_HAS_MODULES=no
STUB_INSTALLED=
expect "no previous version" no

previous=2.0
DKMS_DIR=$tmp
STUB_HAS_MODULES=no
STUB_INSTALLED=
expect "previous equals the new version" no

previous=1.0
DKMS_DIR=$tmp
STUB_HAS_MODULES=no
STUB_INSTALLED=
expect "previous has no preserved source" no

previous=old
DKMS_DIR=$tmp
STUB_HAS_MODULES=yes
STUB_INSTALLED=old
expect "previous still installed and working" no

# Previous present but not loaded: restore.
STUB_HAS_MODULES=no
STUB_INSTALLED=
expect "previous modules missing" yes

# Previous loaded but DKMS no longer records it as installed.
STUB_HAS_MODULES=yes
STUB_INSTALLED=2.0
expect "previous installed for another version" yes

DKMS_DIR=$tmp/nonexistent
previous=old
STUB_HAS_MODULES=no
expect "upgrade source gone" no

# DKMS refuses to install a version it considers older than the one already in
# the kernel. That is what a rollback to the previous package looks like, and
# the postinst retries those conflicts with --force; anything else must fail
# loudly instead of being force-installed.
eval "$(sed -n '/^version_conflict()/,/^}/p' "$repo/packaging/debian/postinst")"

conflict()
{
	want=$1
	description=$2
	shift 2
	printf '%s\n' "$@" > "$tmp/log"
	if version_conflict "$tmp/log"; then got=yes; else got=no; fi
	[ "$got" = "$want" ] ||
		fail "$description: version_conflict returned $got, want $want"
}

conflict yes "DKMS 3.2 unversioned module" \
	'Error! Module /lib/modules/6.18.50/updates/dkms/cxd2880.ko.xz already installed (unversioned module), override by specifying --force'

conflict yes "DKMS 3.0 equal version" \
	'Module version 1.4.1+azc.35 for cxd2880-spi.ko.xz' \
	'exactly matches what is already found in kernel 6.18.50+rpt-rpi-v8 (1.4.1+azc.35).' \
	'You may override by specifying --force.'

conflict yes "rollback to an older version" \
	'Error! Module version 1.4.1+rebuild.0 for cxd2880.ko.xz' \
	'is not newer than what is already found in kernel 6.18.50+rpt-rpi-v8 (1.4.1+rebuild.80.g447f505).' \
	'You may override by specifying --force.'

conflict no "missing kernel headers" \
	'Error! echo' \
	'Your kernel headers for kernel 6.18.50+rpt-rpi-v8 cannot be found.'

conflict no "another module's conflict" \
	'Error! Module version 2.0 for dvb-usb.ko.xz' \
	'is not newer than what is already found in kernel 6.18.50 (3.0).'

if [ "$failures" -ne 0 ]; then
	echo "$failures failure(s)" >&2
	exit 1
fi

echo "postinst rollback tests passed."
