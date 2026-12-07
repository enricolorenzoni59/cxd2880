# Releases

Every release is a tag on `main`, built by CI, with a Debian package, a
checksum file and a keyless signature. This page documents the series, what a
tag produces, and how to verify a download.

## Series

| Tag | Built from | Status |
|---|---|---|
| `v1.4.1-rebuild.N` | `main` | current series |

This repository has one series. The `v1.4.1-azc.N` tags of the previous fork
history were withdrawn before the first release here — their packages predated
fixes that were never verified on a board in this tree — and both those tags
and the `enrico` branch that built them have been deleted. Nothing from that
series is installable from this repository.

A machine that still has a `1.4.1+azc.*` package installed upgrades normally:
the `1.4.1+rebuild.*` versions sort above it and replace the modules the same
way.

## When a release is cut

A `v1.4.1-rebuild.N` is cut when a driver change has been merged **and**
verified on a board, with the row added to [status](status.md). Documentation,
packaging and CI changes do not need a release of their own: they ride along
with the next one. If no driver change has landed for three months, the series
is left alone rather than tagged empty.

Two separate things decide what a tag is worth. CI gates publication: the
`publish` job runs only after `coverage`, `package`, `dkms-bundled` and
`kernel-compatibility` pass, so a release is never built from an untested
commit. Hardware is not a CI gate and is recorded rather than enforced: each
release documents the board run behind the build it ships in its notes, and the
dated row in [status](status.md) says what that build was measured on. The
[qualification checklist](qualification.md) is the full matrix, not a
prerequisite for every tag; the items no run has covered yet — the 24–48 h
soak, a DKMS install on a clean Raspberry Pi OS and a kernel upgrade with DKMS
autoinstall — stay open in
[issue #40](https://github.com/enricolorenzoni59/cxd2880/issues/40) and do not
hold back the series.

The `N` increases by one per release; the Debian version inside the package
adds the commit count and the short SHA, so two packages from the same tag can
only differ if the tag moved, which the workflow refuses.

## What a tag produces

A tag matching `^v1\.4\.1-rebuild\.[0-9]+$` whose commit is an ancestor of
`main` runs the package workflow:

1. `coverage` — unit tests and the per-file line coverage gate.
2. `package` — ARM64 module build, source-only `.deb`, `lintian`, install and
   removal against Debian headers.
3. `dkms-bundled` — DKMS install over the modules bundled in a Raspberry Pi
   kernel, then autoinstall on the same kernel.
4. `kernel-compatibility` — builds both modules from the tagged commit against
   Linux 6.6 LTS, Linux 6.12 LTS, Raspberry Pi 5 and Raspberry Pi OS 32-bit headers. The experimental
   kernel remains informational.
5. `publish` — attaches the artifacts after the package, DKMS, coverage and
   required kernel compatibility jobs pass.

A tag that does not match the pattern, or that is not on `main`, fails in the
tag validation step before packaging.

## Artifacts

| Asset | Contents |
|---|---|
| `cxd2880-kmod-dkms_<version>_all.deb` | source-only DKMS package |
| `SHA256SUMS` | SHA-256 of the `.deb` |
| `cxd2880-kmod-dkms_<version>_all.deb.bundle` | keyless cosign signature and certificate |

The Debian version includes the commit count and the short commit ID, so the
asset name identifies the source it was built from.

## Rebuild a release

The `.deb` is reproducible from the tag: the archive metadata and the Debian
changelog use the commit timestamp, and dpkg-deb records a fixed owner.

```sh
git checkout v1.4.1-rebuild.1
export SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD)
packaging/build-deb.sh
sha256sum dist/*.deb      # must match the SHA256SUMS asset
```

`packaging/check-reproducible.sh` (also `make check-deb`) does exactly that
twice and fails if the two archives differ; the package job runs it on every
build, so a change that breaks reproducibility fails before the tag.

Outside a git checkout there is no commit timestamp: `build-deb.sh` falls back
to the current time and the version to `1.4.1+rebuild.0`, so a build from an
unpacked tarball is not bit-identical.

A `git worktree` is not a checkout for this purpose either: its `.git` is a
file pointing into the main repository's `.git/worktrees/<name>`, and that
path does not exist inside a container or a copy of the tree, so the version
falls back the same way. It is easy to miss because everything else about the
package is correct: it installs, DKMS builds and the driver works, only the
stamp and the version are wrong. When building a package by hand, clone from
a `git bundle` (or a plain clone), and check the `.deb` name before
installing it.

## Verify a download

```sh
sha256sum -c SHA256SUMS
cosign verify-blob \
  --bundle cxd2880-kmod-dkms_<version>_all.deb.bundle \
  --certificate-identity-regexp 'https://github.com/enricolorenzoni59/cxd2880/.github/workflows/package.yml@refs/tags/.*' \
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \
  cxd2880-kmod-dkms_<version>_all.deb
```

The signature is keyless: cosign checks the GitHub Actions OIDC identity of the
`package.yml` workflow at the tagged commit and the Rekor transparency log.
Verification needs network access.

## Release notes

Notes are generated from the merged pull requests and grouped by label through
[`.github/release.yml`](../.github/release.yml): driver and diagnostics,
documentation, other changes. Pull requests labelled `duplicate`, `invalid` or
`wontfix` are left out.

## Retiring a release

Never move or delete a tag: the asset name and the checksum refer to it. Mark a
superseded release in its notes instead, for example:

```sh
gh release edit <tag> --notes \
  '**Superseded.** New installations should use a newer `v1.4.1-rebuild.N` package.'
```

## Before tagging

- The candidate commit is green, including `dkms-bundled` and the kernel
  matrix. Run **Build and package** manually on the candidate branch to check
  both in one run without publishing a release. Check that the run used the
  intended commit before tagging it.
- The [qualification checklist](qualification.md) items that apply to the
  driver change are covered for the candidate commit, with the evidence
  attached to the release issue and the row added to [status](status.md). The
  items still tracked in #40 do not block a release.
- The Debian version sorts above the previous release.
- The tag is created on `main` and matches the `rebuild` pattern.
- The notes preview lists the expected pull requests.
