# cxd2880

Out-of-tree build of the Sony CXD2880 DVB-T/T2 driver for the **Raspberry Pi TV HAT**.
It adds reception diagnostics, fixes for multi-HAT setups and a DKMS package.

## What this fork adds

Compared with the [Linux driver imported at e5cdd34b5f74][linux]. The upstream
column links to patches submitted to `linux-media`. A dash means no matching
submission was found.

| Feature | Upstream patch | Fork commits | Documentation |
|---|---|---|---|
| Correct carrier frequency offset for negative raw values in DVB-T/T2 | [Carrier offset][patch-offset] | [1bb043f] | [Monitors](#monitors) |
| Independent frontend attachment for multiple HATs | [Attach state][patch-attach] | [9ed06ea] | [Device tree overlays](overlays/README.md) |
| Keep the TS reader alive through SPI errors and serialize its transfers with frontend I/O | [Thread lifetime][patch-ts] | [ad5ae03] | [TS monitor](#transport-stream) |
| Reduce routine tuning log messages | [Logging, partial overlap][patch-log] | [1cf7854], [b0e5a92] | — |
| Honor the device-tree SPI clock and provide overlays for SPI0 and SPI1 | — | [9ed06ea], [e6de3b2] | [Device tree overlays](overlays/README.md) |
| Prefer the SPI bus number for the DVB adapter, with fallback if it is taken | — | [f980526] | [Device tree overlays](overlays/README.md) |
| Try smaller TS buffers if the default allocation fails | — | [1cf7854], [ad5ae03] | [TS monitor](#transport-stream) |
| Refresh DVBv5 error counters for clients that only poll `FE_GET_PROPERTY` | — | [de33a4f] | [Monitors](#monitors) |
| Expose RF level, SNR, offset, BER/PER, TPS/L1/PLP and TS counters, with a lighter polling endpoint | — | [b0e5a92], [ad5ae03], [46227f8] | [Monitors](#monitors) |
| Inspect raw registers and adjust terrestrial LNA thresholds | — | [b0e5a92], [2e4b435] | [Register reference][registers] |
| Surface DVB-T channel state and variation, DVB-T/T2 echo delay and level, and experimental quality/AGC values | — | [aa2f8e3], [e29b399], [0a104cf], [526553d] | [Measured registers][registers] |
| Capture experimental I/Q snapshots and inspect the tuner CPU mailbox with per-device buffers | — | [86b9f95], [b4ba050], [3b6f2c6] | [Monitors](#monitors), [register reference][registers] |
| Capture raw transport-stream bytes before the DVB demux | — | [9fcc5bf] | [TS monitor](#transport-stream) |
| Build both modules out of tree, identify the build with `modinfo`, and install from a DKMS release package | — | [1cf7854], [662b53c], [6949921], [61c2c7f], [e5f193f] | [Installation](#install-on-raspberry-pi-os), [manual build](#build-without-the-package) |
| Recover stale DKMS state during package upgrades | — | [6770915], [fd8d0a6], [efd0745], [49546c4] | [Installation](#install-on-raspberry-pi-os) |

Unofficial fork. See [NOTICE](NOTICE) for attribution and project history.

## Install on Raspberry Pi OS

Download the `.deb` from [Releases][releases]. The package ships both module
sources. DKMS builds them against the installed kernel headers.

```sh
sudo apt update
sudo apt install dkms "linux-headers-$(uname -r)"
sudo apt install ./cxd2880-kmod-dkms_*_all.deb
```

Release tags use `v1.4.1-azc.N`. Debian versions identify the source commit and
increase with the commit count on the main branch. If the package was installed
before the headers, install the headers and run
`sudo dpkg-reconfigure cxd2880-kmod-dkms`. Check the result with `dkms status`.

The TV HAT EEPROM can load the device tree overlay automatically. If you need
to enable SPI0 manually, add the following to `/boot/firmware/config.txt` and
reboot.

```ini
dtoverlay=rpi-tv
```

For the custom SPI0 overlay or a second HAT on SPI1, see the
[overlay installation instructions](overlays/README.md).

```sh
modinfo -F cxd2880_kmod_git cxd2880
modinfo -F cxd2880_kmod_git cxd2880_spi
dkms status
ls /dev/dvb/
```

After reboot, a non-empty build stamp from `modinfo` identifies the fork
selected on disk for the running kernel. An adapter appears only after probe
succeeds.

## Build without the package

Use Linux kernel headers with `CONFIG_DVB_CXD2880=m`, as expected by the
external build. The SPI bridge also needs the kernel's DVB and SPI support.

```sh
git clone https://github.com/enricolorenzoni59/cxd2880
cd cxd2880
make
sudo make install
sudo modprobe -r cxd2880_spi cxd2880
sudo modprobe cxd2880_spi
```

`make KDIR=/lib/modules/<version>/build` builds for another kernel. Set
`KVER=<version>` as well if installing for that kernel. Manual installs go
under `/lib/modules/<version>/updates/cxd2880-kmod/`.
`make DESTDIR=/tmp/stage install` stages the files.

## Monitors

The frontend files live under `/sys/kernel/debug/cxd2880/<spi-device>/`, for
example `cxd2880/spi0.0/`. Use the SPI device name even when its DVB adapter
number differs.

| File | Mode | Contents |
|---|---|---|
| `status` | `0444` | Lock, RF level, SNR, offsets, error windows, TPS or L1/PLP and experimental channel values. |
| `status_fast` | `0444` | Shorter snapshot for periodic polling, with RF level, lock, SNR, offsets and error windows. |
| `chip_id` | `0444` | Raw chip ID and whether it matches a supported ID. |
| `regs` | `0600` | Write `<sys\|dmd> <bank> <addr> <len>`, then read the hex dump on the same open file. Prefix with `w` and supply up to 16 bytes in place of the length to write registers. Writes can require a power cycle to recover. |
| `lna_thrs` | `0600` | Write `<off_on> <on_off>` to set the air thresholds or `default` to restore the defaults. |
| `iqcap` | `0600` | Write a sample count (1–262144) for a snapshot capture. Each binary record is eight bytes, little-endian, with a `u32` elapsed timestamp in ns and signed `i16` I and Q. |
| `cpucmd` | `0600` | Experimental CPU mailbox. Write `<byte0> <byte1> [wait_us]` and read the 32-byte result window as hex. |

Open `regs` for reading and writing once and use that descriptor for both
the request and its reply. This example reads the chip ID on `spi0.0`.

```sh
sudo sh -c '
  exec 3<>/sys/kernel/debug/cxd2880/spi0.0/regs
  printf "%s\n" "sys 0x00 0xfd 1" >&3
  cat <&3
'
```

Both status files start with `status_version=1` and use `key=value` lines.
Unavailable values can appear as `na` and some fields are omitted depending on
the delivery system, tuner state or module parameters. The `0444` files also
require permission to traverse the debugfs mount. A container needs access to
the host mount, for example through a read-only bind mount.

The [register reference][registers] gives addresses, decoding and supporting
measurements. The optional `status_gated` module parameter enables
`agc_gain_raw` in the full snapshot and defaults to off. On DVB-T2, reading
`status` also acknowledges the hardware L1-change flag when it is set.

### Transport stream

The SPI bridge files live under `/sys/kernel/debug/cxd2880_spi/<spi-device>/`.

| File | Mode | Contents |
|---|---|---|
| `ts` | `0444` | `ts_version=1` followed by packet, SPI error, overflow and underflow counters, maximum backlog and allocated buffer capacity in packets (`ts_read_pkts`). |
| `tsraw` | `0600` | With an active DVB feed, write a byte count (1–4194304) to arm capture before the demux. Reading returns the bytes captured so far. |

## Testing

`make -C tests test` runs the host tests for the debugfs register command
parser and dump formatter, `asan` and `tsan` repeat them under the userspace
sanitizers and `coverage` measures them. The kernel side (KASAN, KCSAN,
UBSAN, KFENCE and gcov) needs a rebuilt kernel on the Raspberry Pi; see
[testing][testing] for the config fragments, the kernel build and
`tests/regs-stress.sh`.

## License

GPL-2.0. Sony Semiconductor Solutions Corporation holds the copyright of the
driver. The fork's changes are under the same license.

[linux]: https://github.com/torvalds/linux/tree/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880
[releases]: https://github.com/enricolorenzoni59/cxd2880/releases
[registers]: docs/cxd2880-registers.md
[testing]: docs/testing.md
[patch-offset]: https://lore.kernel.org/linux-media/20261118195135.92439-1-enricolorenzoni59@gmail.com/
[patch-attach]: https://lore.kernel.org/linux-media/20261118220732.29246-2-enricolorenzoni59@gmail.com/
[patch-ts]: https://lkml.iu.edu/hypermail/linux/kernel/2611.2/11078.html
[patch-log]: https://lkml.iu.edu/hypermail/linux/kernel/2611.2/11079.html
[1bb043f]: https://github.com/enricolorenzoni59/cxd2880/commit/1bb043ff6a7c1f64ca8a3371a6603ae0c5f396b4
[9ed06ea]: https://github.com/enricolorenzoni59/cxd2880/commit/9ed06eab9bcce3a1226c2519ddf73f2f982896da
[ad5ae03]: https://github.com/enricolorenzoni59/cxd2880/commit/ad5ae03d806a20a41e7a28535d7b3f28f59097e3
[1cf7854]: https://github.com/enricolorenzoni59/cxd2880/commit/1cf7854f08088fed764a9bc8aff8d08940555cdf
[b0e5a92]: https://github.com/enricolorenzoni59/cxd2880/commit/b0e5a922c5f0edb996c839662bd759dd53cc2ae8
[e6de3b2]: https://github.com/enricolorenzoni59/cxd2880/commit/e6de3b267a0d272fb3d8e7d7c79aff5fdfee3e23
[f980526]: https://github.com/enricolorenzoni59/cxd2880/commit/f980526976a23ba8f94823649a0d0ccf34ed9af9
[de33a4f]: https://github.com/enricolorenzoni59/cxd2880/commit/de33a4f81eaadc06bed81ef014b5c98b4fb4bbd7
[46227f8]: https://github.com/enricolorenzoni59/cxd2880/commit/46227f8c33869b81330a2059e3b835f2b2cfbaf6
[2e4b435]: https://github.com/enricolorenzoni59/cxd2880/commit/2e4b435d0853be1c04726ed9183b71ec73b719bb
[aa2f8e3]: https://github.com/enricolorenzoni59/cxd2880/commit/aa2f8e33925ae46d534d7a337cdf59c23287136d
[e29b399]: https://github.com/enricolorenzoni59/cxd2880/commit/e29b3991b0d30b0f069e6bcf21183c48f9185dc8
[0a104cf]: https://github.com/enricolorenzoni59/cxd2880/commit/0a104cf4fa2fae3650eed3995ce623449236b57c
[526553d]: https://github.com/enricolorenzoni59/cxd2880/commit/526553da7816e4143ec3913602c1c5a21e47a0e0
[86b9f95]: https://github.com/enricolorenzoni59/cxd2880/commit/86b9f958c81f87a9e92a736b7d4fe74dced68251
[b4ba050]: https://github.com/enricolorenzoni59/cxd2880/commit/b4ba0505a20193ba86c7a9851bd3e2030ea5dbce
[3b6f2c6]: https://github.com/enricolorenzoni59/cxd2880/commit/3b6f2c6fbaf318982f902146769e09a48c8d0f3b
[9fcc5bf]: https://github.com/enricolorenzoni59/cxd2880/commit/9fcc5bff1b17e82c8893466a7cf6968bcdad6ffc
[662b53c]: https://github.com/enricolorenzoni59/cxd2880/commit/662b53ce196193062d8ada06af1ab7353c7f20a5
[6949921]: https://github.com/enricolorenzoni59/cxd2880/commit/6949921158a01709113f541ba75c4141e587e31c
[61c2c7f]: https://github.com/enricolorenzoni59/cxd2880/commit/61c2c7fb03d557fe43f7ecacabb92249bb20d94a
[e5f193f]: https://github.com/enricolorenzoni59/cxd2880/commit/e5f193f31ba557196947397475d9254886b4716a
[6770915]: https://github.com/enricolorenzoni59/cxd2880/commit/6770915342f389f713a850099f59c52c8042417c
[fd8d0a6]: https://github.com/enricolorenzoni59/cxd2880/commit/fd8d0a665c224aadda39ad9eac52eab8a34503bf
[efd0745]: https://github.com/enricolorenzoni59/cxd2880/commit/efd074552f649fcb56851483d6ff1830253cea06
[49546c4]: https://github.com/enricolorenzoni59/cxd2880/commit/49546c47eab5cf8169829b1a48340f8db27441a3
