# CI notes

The userspace workflow is active at
[`.github/workflows/userspace.yml`](../../.github/workflows/userspace.yml).
It builds and runs `make check` on x86_64 and arm64, runs the TUI model tests
on Linux, runs the host checks under ASan/UBSan and valgrind, runs cppcheck on
`userspace/src`, and builds the third-party example against a staged install.

The earlier draft that lived here (`userspace.yml`) was promoted to the active
workflow in `.github/workflows/`; keeping a second copy would only drift.

Hardware-in-the-loop jobs remain manual: the scripts are in
[`../tests/hw/`](../tests/hw/) and need a Raspberry Pi with a CXD2880 HAT.
