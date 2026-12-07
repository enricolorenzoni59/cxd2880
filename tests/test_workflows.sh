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

# Only superseded pull request runs may share a concurrency group.
for workflow in ci package kernel-tests; do
	file="$repo/.github/workflows/$workflow.yml"
	group='  group: ${{ github.workflow }}-${{ github.event_name }}-${{ github.event.pull_request.number || github.run_id }}'
	cancel="  cancel-in-progress: \${{ github.event_name == 'pull_request' }}"
	grep -Fxq "$group" "$file" ||
		fail "$workflow.yml: group by PR and isolate other runs"
	grep -Fxq "$cancel" "$file" ||
		fail "$workflow.yml: cancel superseded PR runs only"
done

# KUnit variants may share compiler outputs only with identical build inputs.
kernel_tests="$repo/.github/workflows/kernel-tests.yml"
cache_key="$(sed -n 's/^          key: \(kunit-ccache-.*\)$/\1/p' "$kernel_tests")"
case "$cache_key" in
	*'runner.arch'*'env.KUNIT_KERNEL_SHA256'*'steps.compiler.outputs.fingerprint'*'hashFiles('*'matrix.config'*) ;;
	*) fail "kernel-tests.yml: scope the ccache key to kernel, compiler and config" ;;
esac

checker="$repo/.github/workflows/image-digests.yml"
if [ ! -f "$checker" ]; then
	fail "image-digests.yml is missing: nothing reports when a tag moves"
else
	grep -q 'cron:' "$checker" ||
		fail "image-digests.yml has no schedule"
	grep -Eq 'hub\.docker\.com|registry-1\.docker\.io' "$checker" ||
		fail "image-digests.yml does not ask a registry"
fi

grep -Fxq '          "$tmp/actionlint" -color=false -oneline' "$repo/.github/workflows/ci.yml" ||
	fail "ci.yml: run actionlint against the repository workflows"

# Upstream watch compares every commit for the path with the SHAs it has
# already inspected. A rolling date window misses a patch forever when it
# spends more than the window in a subsystem tree: merging keeps the original
# commit date, so the timestamp never enters the window.
watch="$repo/.github/workflows/upstream.yml"
state="$repo/.github/upstream-watch.txt"
grep -q 'since=' "$watch" &&
	fail "upstream.yml: query by a date window instead of persisted state"
grep -q 'upstream-watch.txt' "$watch" ||
	fail "upstream.yml: compare against .github/upstream-watch.txt"
known=$(grep -Ec '^[0-9a-f]{40}$' "$state" 2>/dev/null || true)
[ "${known:-0}" -gt 0 ] ||
	fail "upstream-watch.txt is missing or has no commit SHAs"

# A tagged package may publish only after its own compatibility matrix runs.
package_workflow="$repo/.github/workflows/package.yml"
matrix_workflow="$repo/.github/workflows/kernel-matrix.yml"
job_config()
{
	awk -v name="$1" '
		/^  [a-zA-Z0-9_-]+:$/ { selected = ($1 == name ":") }
		selected { print }
	' "$package_workflow"
}

grep -Eq '^  workflow_call:[[:space:]]*$' "$matrix_workflow" ||
	fail "kernel-matrix.yml must support a reusable workflow call"
job_config kernel-compatibility |
	grep -Eq '^    uses: \./\.github/workflows/kernel-matrix\.yml$' ||
	fail "the package workflow must call the kernel matrix from its own ref"
job_config publish |
	sed -n 's/^    needs: \[\(.*\)\]$/\1/p' |
	tr ', ' '\n\n' |
	grep -Fxq 'kernel-compatibility' ||
	fail "publish must depend on kernel compatibility"

grep -Eq '^  rpi-v7l:$' "$matrix_workflow" ||
	fail "kernel-matrix.yml: include a Raspberry Pi ARMv7 build"
grep -Fq -- '--platform linux/arm/v7' "$matrix_workflow" ||
	fail "kernel-matrix.yml: run the v7l build in a 32-bit armhf userland"

if [ "$failures" -ne 0 ]; then
	printf '%d workflow check(s) failed\n' "$failures" >&2
	exit 1
fi

printf 'all %d container images are pinned by digest\n' "$checked"
