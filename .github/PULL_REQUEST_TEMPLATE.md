## What and why

<!-- One paragraph: the problem and the change. Link the issue, if there is one. -->

## Checks

- [ ] `make check` passes.
- [ ] `python3 tests/run_coverage.py` passes, and every file is above the 80 % gate.
- [ ] `shellcheck packaging/build-deb.sh packaging/debian/*` is clean (if packaging changed).
- [ ] `W=1` and `sparse` are clean against the target kernel (if the modules changed).
- [ ] The pull request has one logical change and no unrelated reformatting.
- [ ] Behaviour changes and new debugfs formats were discussed in an issue first.

## Tested on

- Board and kernel:
- Module build (`modinfo -F cxd2880_kmod_git`):
- What was run (tune, stream, debugfs file, package install):

<!-- For changes that only touch docs, packaging or CI, say so and skip the board details. -->
