# Feature delta against the in-tree driver

`main` starts from Sony's 1.4.1 driver as shipped in Linux and adds the
following. The in-tree driver is the reference: nothing here changes DVB-T or
DVB-T2 reception itself.

## Build and packaging

- **Out-of-tree build for 6.6+**: the two modules compile from this tree
  against the headers of any 6.6+ kernel, with the bundled in-tree driver
  either enabled or disabled. The Makefile builds `cxd2880` first and passes
  its symbols to `cxd2880-spi`.
- **Build stamps**: `modinfo -F cxd2880_kmod_git` reports the commit the
  module was built from, and `make install` checks the vermagic before
  copying anything into `/lib/modules`.
- **DKMS package**: `cxd2880-kmod-dkms` is source-only and `Architecture:
  all`; DKMS builds it on the target board. The maintainer scripts handle the
  case where the kernel ships its own `cxd2880` module without a
  `MODULE_VERSION` (Raspberry Pi OS), including the DKMS 3.0 equal-version
  conflict, and keep a recoverable version on failed installs.
- **Reproducible package**: `SOURCE_DATE_EPOCH` comes from the commit
  timestamp; two builds from a tag produce the same `.deb` (checked in CI).

## Driver behaviour

- **Per-attach state**: each SPI device owns its frontend state, so several TV
  HATs run from the same modules.
- **SPI clock from the device tree**: `spi-max-frequency` is used when the DT
  provides it, clamped to the controller's maximum.
- **Decoder fixes**: the DVB-T and DVB-T2 monitors no longer shift signed
  24-bit values, divide by a zero nominal rate, or overflow on `INT_MIN`
  arithmetic.
- **BER period guard**: the period arithmetic validates the decoded TPS and L1
  values against its tables and falls back to a conservative poll when they do
  not fit or when a rate comes out zero.
- **DVBv5 statistics**: `get_frontend()` refreshes the cumulative error counters,
  so a client that only polls `FE_GET_PROPERTY` gets numbers instead of
  `NOT_AVAILABLE`, with the same rate limits as `FE_READ_STATUS`.

## Diagnostics

The values a consumer polls while streaming are also a read-only sysfs
interface: the `cxd2880` group on the SPI device
(`/sys/bus/spi/devices/<dev>/cxd2880/`, also reachable through
`/sys/class/dvb/dvbN.frontendM/device/cxd2880/`) and the `cxd2880_ts` group
with the nine transport-stream counters. Both are `0444` and need no root or
debugfs mount; the status group answers from a snapshot and the counter group
from the adapter's own counters. The attribute names, units and `na`
convention are in [sysfs](sysfs.md).

Debugfs files under `/sys/kernel/debug/cxd2880/<spi device>/`: `chip_id`,
`status`, `status_fast`, `regs` (reads and writes), `lna_thrs`, `iqcap`,
`cpucmd`. The adapter adds `cxd2880_spi/<spi device>/{ts,tsraw}` for the
transport stream. Formats and examples are in [debugfs](debugfs.md); the I/Q,
mailbox and threshold files are experimental and say so there.

## Userspace backend

`userspace/` builds `libcxd2880` from the same `kmod/cxd2880_*.c` core, with a
device lifecycle and a spidev or CH347 USB-SPI transport instead of a kernel
module. On Linux it also builds `libcxd2880-dvb.so`, a DVB compatibility shim
that presents a tuner as a logical adapter (`frontend0`, `demux0`, `dvr0`)
through a `net_*` backend interface, and `cxd2880-dvb-probe`. Linux and macOS
are supported hosts; only the SPI transport-stream output is implemented.
Build and usage are in [userspace/README.md](../userspace/README.md), the
design and API in
[userspace/docs/userspace.md](../userspace/docs/userspace.md), and the
kernel-side status in [status](status.md).

The kernel driver remains the richer path: it owns the DVB adapter and the
debugfs and sysfs diagnostics, and is what the DKMS package installs. The
userspace build is for systems where a kernel module is not an option.

## Tests and CI

- Host suite for the register, SPI, integration and monitor layers, compiled
  from the same headers as the driver, under ASan/UBSan and TSan, with a
  line-coverage gate per file and 100% on the inline helpers.
- KUnit tests for the monitors under KASAN and KCSAN, in a QEMU kernel.
- `W=1`, `sparse`, `smatch` and `gcc -fanalyzer` in CI, plus the DKMS package
  built and installed over a kernel's bundled modules on ARM64.

## Not here (any more)

The previous `v1.4.1-azc.N` series carried AGC and survey readings and several
SFN experiments. The full [debugfs status](debugfs.md) exposes the strongest
echo, its raw words, the DVB-T path spread and the DVB-T2 L1-pre cell, network,
system and TX-ID availability fields. Individual transmitter identity and the
other survey fields remain unavailable.
