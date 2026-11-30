# CXD2880 for the Raspberry Pi TV HAT

[![ci](https://github.com/enricolorenzoni59/cxd2880/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/enricolorenzoni59/cxd2880/actions/workflows/ci.yml)
[![package](https://github.com/enricolorenzoni59/cxd2880/actions/workflows/package.yml/badge.svg?branch=main)](https://github.com/enricolorenzoni59/cxd2880/actions/workflows/package.yml)
[![license](https://img.shields.io/github/license/enricolorenzoni59/cxd2880?style=flat)](LICENSE)

Out-of-tree, DKMS-packaged build of the Sony CXD2880 DVB-T/T2 driver for the
Raspberry Pi TV HAT. It adds reception diagnostics, fixes for multi-HAT setups
and a packaged, reproducible build.

**Unofficial fork. Not affiliated with Sony or the Raspberry Pi Foundation.**

## Status

`main` is a clean rebuild on top of Linux `e5cdd34b5f74`. The previous
`v1.4.1-azc.N` series has been withdrawn and its tags removed: its packages
predated fixes that were never verified on a board in this tree.

The build, the DKMS package, the CI checks, the host and kernel test suites,
the per-attach state, the device-tree SPI clock, the debugfs diagnostics and
the driver fixes of the previous fork are on `main`; the remaining differences
are the ones listed in [docs/upstream.md](docs/upstream.md), which are still in
review upstream. The first `v1.4.1-rebuild.N` release from `main` will be the
supported one. How a release is built and verified is documented in
[docs/releases.md](docs/releases.md).

## What this fork adds

| Area | Change | Pull requests | State |
|---|---|---|---|
| Build | Both modules out of tree, `modinfo` build stamp, vermagic check before install | [PR #16][pr-16], [PR #17][pr-17] | `main` |
| Packaging | Source-only DKMS package; replaces the kernel's bundled modules on DKMS 3.0 | [PR #12][pr-12] | `main` |
| CI | ARM64 build and staging install, DKMS over bundled modules, `lintian`, `shellcheck`, coverage comment | [PR #12][pr-12], [PR #13][pr-13], [PR #45][pr-45] | `main` |
| Tests | Host suite for the register, SPI, integration and monitor layers under ASan, UBSan and TSan; KUnit under KASAN and KCSAN; more than 80% line coverage per file | [PR #13][pr-13], [PR #42][pr-42], [PR #43][pr-43], [PR #34][pr-34], [PR #41][pr-41] | `main` |
| Attachment | Driver state per attach for multiple HATs, and the SPI clock from the device tree | [PR #18][pr-18] | `main` |
| Monitors | Zero nominal rate, signed 24-bit shifts and `INT_MIN` arithmetic in the DVB-T/T2 decoders | [PR #43][pr-43] | `main` |
| Diagnostics | `chip_id` under debugfs returns the raw chip ID and whether it is supported | [PR #46][pr-46] | `main` |
| Diagnostics | `regs` reads a register bank through the same open file, with a fixed buffer and a per-descriptor request | [PR #47][pr-47] | `main` |
| Diagnostics | `regs` writes up to 16 registers with the `w` prefix | [PR #48][pr-48] | `main` |
| Diagnostics | `lna_thrs` experiments with the terrestrial LNA switch thresholds | [PR #49][pr-49] | `main` |
| Diagnostics | `status` returns a rate-limited key=value snapshot of the tuner state | [PR #50][pr-50] | `main` |
| Diagnostics | `status` reports the DVB-T channel state: sync, mode, guard, offsets, SNR and packet errors | [PR #55][pr-55] | `main` |
| Diagnostics | `status` reports the DVB-T TPS block and signal strength | [PR #56][pr-56] | `main` |
| Diagnostics | `status` reports the pre/post-Viterbi and block error counters | [PR #57][pr-57] | `main` |
| Diagnostics | `status` reports the DVB-T2 fields | [PR #58][pr-58] | `main` |
| Diagnostics | `status_fast` omits the blocks that need a lock or many registers | [PR #59][pr-59] | `main` |
| Diagnostics | `iqcap` captures I/Q samples from the undocumented monitor | [PR #60][pr-60] | `main` |
| Diagnostics | `cpucmd` drives the internal CPU mailbox and returns its 32-byte result | [PR #61][pr-61] | `main` |
| Diagnostics | `ts` reports the TS thread counters and `tsraw` captures the bytes before the demux | [PR #62][pr-62] | `main` |
| Stats | DVBv5 error counters refreshed from `get_frontend()` for clients that only poll `FE_GET_PROPERTY` | [PR #88][pr-88] | `main` |
| Fixes | BER period calculations guarded against reserved metadata and zero rates | [PR #63][pr-63] | `main` |
| Fixes | Carrier offset keeps its sign for negative raw values | [PR #84][pr-84] | `main` |
| Fixes | The TS reader retries SPI errors and cannot outlive its thread | [PR #85][pr-85] | `main` |
| Overlays | `tv-hat-spi1` for a second HAT on SPI1, and an explicit `tv-hat-spi0`; both compiled in CI | [PR #79][pr-79] | `main` |

Every row above is on `main`: the port from the previous fork is complete, and
the changes still under review upstream are listed in
[docs/upstream.md](docs/upstream.md) instead.

## Tested on

The dated, authoritative list lives in [docs/status.md](docs/status.md).

| Hardware | OS / kernel | Package | Result | Date |
|---|---|---|---|---|
| Raspberry Pi 4B Rev 1.5 + TV HAT | Debian 13, `6.18.50+rpt-rpi-v8` | `1.4.1+rebuild.80.g447f505` | DVB-T and DVB-T2 locked; ten-minute capture at 34.8 Mbit/s with no continuity error | 2026-11-27 |

`main` is also validated in CI on Ubuntu 24.04 ARM64: module build, staging
install, and DKMS install over the kernel's bundled modules, plus host tests
and KUnit in QEMU. The ten-minute capture and the DKMS upgrade, rollback and
removal were measured on the board above; the 24-hour soak is still open in
issue #40, so no release is tagged yet. Other boards, the second HAT on SPI1
and 32-bit userlands are not verified. The driver needs Linux 6.6 or newer,
because it uses `linux/int_log.h`.

## Install

No package is published at the moment: the previous `azc` release has been
withdrawn. Until the first `v1.4.1-rebuild.N` release, build and install from
source:

```sh
sudo apt install build-essential git "linux-headers-$(uname -r)"
git clone https://github.com/enricolorenzoni59/cxd2880.git
cd cxd2880
make
sudo make install
sudo reboot
```

The TV HAT EEPROM normally enables the board. To configure it manually, add
`dtoverlay=rpi-tv` to `/boot/firmware/config.txt` and reboot, then check:

```sh
modinfo -F cxd2880_kmod_git cxd2880
ls /dev/dvb/
```

If APT has no headers for the running kernel, boot a kernel with matching
headers before building. Detailed instructions for headers, manual builds,
DKMS packaging and tests are in [docs/install.md](docs/install.md).

## Where to ask

- A reproducible problem in the driver, the package or the debugfs files: open
  an issue, the template asks for the kernel, the module build and the board.
- "Does it work on my board / kernel?", setup photos and configuration
  questions: [Discussions](https://github.com/enricolorenzoni59/cxd2880/discussions).
  The issue tracker stays for things that can be reproduced and fixed.

## Documentation

- [Install, build and test](docs/install.md)
- [Status: what works, what is experimental](docs/status.md)
- [Sysfs attributes and debugfs files](docs/sysfs.md)
- [Architecture: modules, register I/O, transport stream](docs/architecture.md)
- [Feature delta against the in-tree driver](docs/features.md)
- [Upstream status: what was sent and what stays local](docs/upstream.md)
- [Testing: host suite, kernel tests, a board](docs/testing.md)
- [Release qualification checklist](docs/qualification.md)
- [Troubleshooting](docs/troubleshooting.md)
- [Debugfs interface](docs/debugfs.md)
- [Contributing: build, tests, commit style](CONTRIBUTING.md)
- [Changes between releases](CHANGELOG.md)
- [Security policy and private reporting](SECURITY.md)
- [Release provenance and verification](docs/releases.md)
- [Previous fork history and feature inventory](https://github.com/enricolorenzoni59/cxd2880/blob/enrico/README.md)

## License

GPL-2.0. Sony Semiconductor Solutions Corporation holds the copyright of the
driver; the fork's changes are released under the same license. See
[LICENSE](LICENSE) and the SPDX headers in the source files.

[pr-12]: https://github.com/enricolorenzoni59/cxd2880/pull/12
[pr-13]: https://github.com/enricolorenzoni59/cxd2880/pull/13
[pr-16]: https://github.com/enricolorenzoni59/cxd2880/pull/16
[pr-17]: https://github.com/enricolorenzoni59/cxd2880/pull/17
[pr-18]: https://github.com/enricolorenzoni59/cxd2880/pull/18
[pr-34]: https://github.com/enricolorenzoni59/cxd2880/pull/34
[pr-41]: https://github.com/enricolorenzoni59/cxd2880/pull/41
[pr-42]: https://github.com/enricolorenzoni59/cxd2880/pull/42
[pr-43]: https://github.com/enricolorenzoni59/cxd2880/pull/43
[pr-45]: https://github.com/enricolorenzoni59/cxd2880/pull/45
[pr-46]: https://github.com/enricolorenzoni59/cxd2880/pull/46
[pr-47]: https://github.com/enricolorenzoni59/cxd2880/pull/47
[pr-48]: https://github.com/enricolorenzoni59/cxd2880/pull/48
[pr-49]: https://github.com/enricolorenzoni59/cxd2880/pull/49
[pr-50]: https://github.com/enricolorenzoni59/cxd2880/pull/50
[pr-55]: https://github.com/enricolorenzoni59/cxd2880/pull/55
[pr-56]: https://github.com/enricolorenzoni59/cxd2880/pull/56
[pr-57]: https://github.com/enricolorenzoni59/cxd2880/pull/57
[pr-58]: https://github.com/enricolorenzoni59/cxd2880/pull/58
[pr-59]: https://github.com/enricolorenzoni59/cxd2880/pull/59
[pr-60]: https://github.com/enricolorenzoni59/cxd2880/pull/60
[pr-61]: https://github.com/enricolorenzoni59/cxd2880/pull/61
[pr-62]: https://github.com/enricolorenzoni59/cxd2880/pull/62
[pr-63]: https://github.com/enricolorenzoni59/cxd2880/pull/63
[pr-79]: https://github.com/enricolorenzoni59/cxd2880/pull/79
[pr-84]: https://github.com/enricolorenzoni59/cxd2880/pull/84
[pr-85]: https://github.com/enricolorenzoni59/cxd2880/pull/85
[pr-88]: https://github.com/enricolorenzoni59/cxd2880/pull/88
