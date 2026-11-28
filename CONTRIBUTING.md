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

The [install guide](install.md) covers the out-of-tree build and the DKMS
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

The workflows run on maintainer-owned machines — two x86 hosts and three
Raspberry Pis — because the driver needs real hardware and QEMU for KUnit.
Those machines have passwordless sudo and the boards hold other services.

Pull requests from forks do not start those jobs. Every self-hosted job carries

```yaml
if: >-
  github.event_name != 'pull_request' ||
  github.event.pull_request.head.repo.full_name == github.repository
```

and `tests/test_workflows.py` fails the build if a new one is added without it.

That condition is a **usage rule, not a security boundary**. For a pull request
GitHub runs the workflow file *from the pull request*, so a contributor can edit
`.github/workflows/` and remove it. The boundary that does hold is the
repository setting *Require approval for all outside collaborators*: workflows
from someone else's repository do not start until a maintainer approves the
run. Approval therefore means "this code will execute on the maintainer's
machines", and the practical way to test a contribution is to push its branch
into this repository once it has been read.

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
