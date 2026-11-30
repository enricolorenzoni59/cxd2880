# Contributing

Thanks for taking the time. This is a fork of Sony's CXD2880 driver that builds
out of tree, so a change has to keep working on a stock Raspberry Pi OS kernel
as well as on the CI runners.

## Where things go

A reproducible problem — the driver, the package, a debugfs format — is an
issue. "Does it work on my board?" and setup questions go to
[Discussions](https://github.com/enricolorenzoni59/cxd2880/discussions), so the
issue tracker stays actionable. A hardware report is still useful: board,
kernel, module stamp, `dvb-fe-tool -m` and the debugfs output, the same data the
bug template asks for.

## Before you start

- Behaviour changes and new debugfs interfaces start as an issue: the format of
  a debugfs file becomes a user-space interface once it ships.
- A bounded fix can go straight to a pull request, with the test that shows it.

## Prerequisites

- Linux 6.6 or newer headers, with module loading, DVB and SPI enabled.
- `build-essential`, `git`, `kmod`, `shellcheck`, Python 3.
- Optional, for the sanitizers and the static checks: `clang` with its
  sanitizer runtime, and `sparse`.

## Build

The [install guide](docs/install.md) covers the out-of-tree build and the DKMS
package. In short:

```sh
make                                    # running kernel
make KDIR=/lib/modules/<version>/build  # another kernel
sudo make KDIR=/lib/modules/<version>/build install
make DESTDIR=/tmp/stage install         # stage instead of installing
```

Every make invocation starts from the running kernel, so repeat the same
`KDIR` for `install`, `uninstall` and `clean`.

## Test

```sh
make check                               # build tests, no kernel headers needed
python3 tests/run_coverage.py            # host suite and the coverage table
python3 tests/run_coverage.py --report coverage.md
python3 tests/run_coverage.py --cc clang --sanitize   # ASan + UBSan
python3 tests/run_coverage.py --cc clang --tsan       # ThreadSanitizer
```

Each production source has to stay above **80 % line coverage**, and the inline
helpers in `kmod/*.h` have their own tests at **100 %**: they carry the parsing
and formatting logic, and a regression there is silent on hardware.

What the host suite cannot reach: the glue in `kmod/cxd2880_top.c` (it needs a
`dvb_frontend`) and the TS thread in `spi/cxd2880-spi.c` (it needs a SPI
device and a demux). A change there needs the hardware check below.

## Where the checks run

The workflows use GitHub-hosted runners: `ubuntu-latest` for the x64 jobs and
`ubuntu-24.04-arm` for the jobs that need arm64 kernel headers (packaging,
DKMS over the Raspberry Pi kernel, the module build and the static analysis).
Standard runners are free and unlimited on public repositories, and a fresh
machine per job is why none of this depends on a warm cache or on hardware
being free at a particular moment.

The container images a job runs in are pinned by digest, like the actions are
pinned by commit SHA: `debian:trixie` moves, and a job's toolchain would change
without a commit. Dependabot does not read `container:` images, so
`image-digests.yml` checks the tags weekly and opens an issue when one has
moved; update the digest in the workflow files after checking that the new
image still builds and tests the tree. `tests/test_workflows.sh` fails when an
image is left unpinned.

Hardware is the exception. The [qualification](docs/qualification.md) is run by
a maintainer on real boards, outside CI, because the aerial and the tuner are
what a virtual machine cannot provide; the result is the dated row in
[status](docs/status.md).

No workflow runs on a machine we own, so a pull request from outside has
nothing to reach. If one is ever added back, it must refuse pull requests from
other repositories: a guard inside the workflow file is a usage rule, not a
boundary — for a pull request GitHub runs the contributor's copy of the file.

## Test-first

Every change lands as two commits: the test that fails first, then the
implementation that makes it pass. When a change has no host-reachable logic
(pure wiring in `cxd2880_top.c`), say so in the commit message instead of
adding a test that only restates the code.

## Static checks

```sh
make KDIR=/lib/modules/<version>/build W=1
tests/static-analysis.sh           # sparse, smatch (pinned) and gcc -fanalyzer
perl checkpatch.pl --no-tree --strict <diff>
shellcheck packaging/build-deb.sh packaging/debian/postinst packaging/debian/prerm
```

`tests/static-analysis.sh` needs a 6.6+ kernel tree (`KDIR`), `sparse`, `git`
and the smatch build dependencies (`libssl-dev`, `libsqlite3-dev`); it builds
smatch at a pinned commit and prints one line per checker. Findings that are
not real go to `tests/static-analysis.allow`, one regex per line.

`W=1` and `sparse` must be silent, and `checkpatch` must report no errors. The
only accepted warnings are the ones checkpatch emits for new files.

## Packaging

`packaging/build-deb.sh` writes the source-only package into `dist/`, and
`lintian --fail-on error` has to stay clean. The package is
`Architecture: all`: nothing is compiled until DKMS runs on the target, against
the headers of the kernel it is installed for.

## Commit style

- `subsystem: imperative summary`, at most 72 characters, no trailing period.
  The subsystems in use are `cxd2880`, `ci`, `docs`, `packaging` and `tests`.
- One logical change per commit, and no unrelated reformatting.
- The body explains why; name the debugfs file or the kernel interface the
  change touches.
- No `Signed-off-by` is required for this fork's history. If you also send the
  patch upstream to linux-media, add the DCO trailer there.

## Hardware validation

Anything that changes tuning, monitoring or the debugfs files has to be
checked on a TV HAT before the pull request, and the pull request lists:

- board and kernel (`uname -r`), plus `modinfo -F cxd2880_kmod_git`;
- `dvb-fe-tool -m` on a live multiplex, before and after;
- for a debugfs change, the file listing and the new output.

A change that only touches docs, packaging or CI does not need a board.

## Issues and pull requests that go quiet

No stale bot: the rules are written down and applied by hand, so a ping always
comes before a close.

- an issue waiting for data from a board gets the `needs-hardware` label and a
  ping after four weeks;
- an issue with no answer after eight weeks is closed with a note saying it can
  be reopened with the missing data;
- a pull request waiting on the author for more than four weeks gets the same
  ping, and is closed after eight with the branch kept for reference.

## Pull requests

CI runs the host tests under ASan/UBSan and TSan, the coverage gate, `W=1` and
`sparse` builds, the DKMS package on ARM64 and KUnit under KASAN and KCSAN.
All of them must pass, and the coverage table is posted on the pull request.
