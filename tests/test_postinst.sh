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

if [ "$failures" -ne 0 ]; then
	echo "$failures failure(s)" >&2
	exit 1
fi

echo "postinst rollback tests passed."
