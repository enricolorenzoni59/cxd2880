#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# The container images a workflow runs in have to be pinned by digest, the
# same way the actions are pinned by commit SHA: `debian:trixie` moves, and a
# job's toolchain would change without a commit. Dependabot does not read
# `container:` images (it only looks at Dockerfiles and compose files), so
# .github/workflows/image-digests.yml reports when a tag has moved, and the
# digest is updated by hand.
#
#   sh tests/test_workflows.sh

set -eu

here=$(dirname "$0")
repo=$(cd "$here/.." && pwd)
failures=0
checked=0

fail()
{
	printf 'FAIL: %s\n' "$1" >&2
	failures=$((failures + 1))
}

# `container: <image>` on the job, or an `image:` key under it.
for file in "$repo"/.github/workflows/*.yml; do
	name=${file#"$repo"/}
	for image in $(sed -n -E \
		's/^[[:space:]]*(container|image):[[:space:]]*([^[:space:]]+)[[:space:]]*$/\2/p' \
		"$file"); do
		checked=$((checked + 1))
		case "$image" in
		*@sha256:*)
			:
			;;
		*)
			fail "$name: container image without a digest: $image"
			continue
			;;
		esac
		printf '%s\n' "$image" |
			grep -Eq '@sha256:[0-9a-f]{64}$' ||
			fail "$name: malformed digest: $image"
		case "$image" in
		*:*@sha256:*) ;;
		*) fail "$name: digest without a tag: $image" ;;
		esac
	done
done

if [ "$checked" -eq 0 ]; then
	fail "no container image found, the search is broken"
fi

checker="$repo/.github/workflows/image-digests.yml"
if [ ! -f "$checker" ]; then
	fail "image-digests.yml is missing: nothing reports when a tag moves"
else
	grep -q 'cron:' "$checker" ||
		fail "image-digests.yml has no schedule"
	grep -Eq 'hub\.docker\.com|registry-1\.docker\.io' "$checker" ||
		fail "image-digests.yml does not ask a registry"
fi

if [ "$failures" -ne 0 ]; then
	printf '%d workflow check(s) failed\n' "$failures" >&2
	exit 1
fi

printf 'all %d container images are pinned by digest\n' "$checked"
