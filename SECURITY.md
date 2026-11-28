# Security policy

## Supported versions

| Version | Supported |
|---|---|
| `main` | yes |
| the latest `v1.4.1-rebuild.*` tag | yes |
| anything older | no, update first |

The driver ships as a source-only DKMS package: the code running on a board is
whatever `main` or the tagged release you installed.

## Reporting a vulnerability

Use GitHub's **private vulnerability reporting**: *Security* → *Report a
vulnerability* on this repository. Do not open a public issue, and do not send
a pull request with the details.

Please include the kernel version (`uname -r`), the module build
(`modinfo -F cxd2880_kmod_git`), the board, and the steps or the debugfs
command that triggers the problem.

## The CI runners

The checks build and test on maintainer-owned machines rather than GitHub-hosted
runners: the driver needs a real SPI bus, a tuner and a Raspberry Pi kernel. A
workflow from a fork runs there only after a maintainer approves it, and a pull
request can edit the workflow file it runs, so the `if:` guards in
`.github/workflows/` are a usage rule and not a boundary. Report anything that
looks like it can reach a runner without that approval.

## Scope

- the two kernel modules (`kmod/`, `spi/`) and the debugfs file protocol they
  expose: the file formats, the parsing of what user space writes, and the
  buffer handling behind them;
- the packaging scripts under `packaging/`, which run as root on install and
  removal;
- the CI workflows under `.github/workflows/`.

Out of scope: a locally modified kernel or driver, bugs in the in-tree Linux
driver, and anything that requires root on a machine whose root already trusts
the attacker.

The CI runs on self-hosted runners with passwordless sudo, because the jobs
install packages and build modules. Untrusted pull requests from forks are not
run there without review: if you are an external contributor, say so in the
pull request and wait for the maintainer to enable the checks.

## What to expect

- A first answer within about **seven days**. This is a fork maintained in
  spare time, not a vendor.
- A fix, or a decision not to fix with the reasoning, published with the
  advisory.
- Coordinated disclosure: the advisory stays private until a release contains
  the fix, normally within **90 days** of the report.
- No bug bounty.
