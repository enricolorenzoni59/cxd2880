# Install, build and test

CXD2880 DVB-T/T2 driver for the Raspberry Pi TV HAT. This page covers the
detailed installation and build paths; see the [README](../README.md) for an
overview and the current project status.

## Install on Raspberry Pi OS

Every `v1.4.1-rebuild.N` tag publishes a source-only DKMS package; the latest
is `v1.4.1-rebuild.7`. Use a Raspberry Pi kernel with module loading and DVB
and SPI support, with CXD2880 built as a module or disabled in its bundled
configuration. Download a `cxd2880-kmod-dkms_*_all.deb` from [Releases][releases].
Rebuild tags use `v1.4.1-rebuild.N` and Debian versions starting with
`1.4.1+rebuild.`, which sort above the withdrawn `v1.4.1+azc.*` series, whose
tags were removed. The package contains the sources; DKMS builds both modules
locally against the headers for your kernel. [Release provenance](releases.md)
lists the assets and shows how to verify `SHA256SUMS` and the cosign signature
before installing.

In a directory containing only the downloaded `.deb`, run the following.

```sh
sudo apt update
sudo apt install dkms "linux-headers-$(uname -r)"
sudo apt install ./cxd2880-kmod-dkms_*_all.deb
```

If APT has no headers for the running kernel, update and boot the matching
Raspberry Pi OS kernel and header packages before installing the driver.
[Raspberry Pi kernel headers][headers]

If the package was installed before the headers, install the headers and run
`sudo dpkg-reconfigure cxd2880-kmod-dkms`. Use `dkms status` to confirm that
`cxd2880-kmod` is installed for the kernel you intend to boot.

A package from the withdrawn `azc` series can remove its modules before the new
build during the first upgrade. Verify the new DKMS installation before
rebooting. Packages from the rebuilt series preserve the previous modules if a
subsequent upgrade fails to build.

To build and install without the package instead, see
[Build without DKMS](#build-without-dkms).

## Enable the TV HAT

The HAT EEPROM can enable the board automatically. To configure one HAT on
SPI0 manually, add the stock overlay to `/boot/firmware/config.txt` and reboot.
[Raspberry Pi TV HAT documentation][rpi]

```ini
dtoverlay=rpi-tv
```

After reboot, verify the modules and frontend:

```sh
dkms status
modinfo -F cxd2880_kmod_git cxd2880
modinfo -F cxd2880_kmod_git cxd2880_spi
ls /dev/dvb/
```

The build stamp identifies the fork modules selected on disk for the running
kernel. A successful hardware probe creates a DVB frontend under
`/dev/dvb/adapterN/`.

## Build without DKMS

Install the headers for a kernel with module loading, DVB and SPI support. The
external build works with the bundled CXD2880 configured as a module or
disabled. The driver needs Linux 6.6 or newer: it uses `linux/int_log.h`, which
older kernels do not ship.

The supported range is tested by the weekly `kernel-matrix` workflow: a 6.6 LTS
tree and a current 6.12 from kernel.org, plus the Raspberry Pi 5 headers
(`rpi-2712`) from the Raspberry Pi archive. The newest non-LTS (6.18 today) is
built too, but its failure does not fail the workflow: it is the canary for an
API change, not a promise. A new kernel is added to the matrix when a release
is cut against it; until then, a newer kernel builds or it does not, but
nothing claims otherwise. 32-bit Raspberry Pi OS (`v7l`) is built too, as a
build-only job in an emulated Bookworm armhf userland; it is not run on a
board.

```sh
sudo apt install build-essential git "linux-headers-$(uname -r)"
git clone https://github.com/enricolorenzoni59/cxd2880.git
cd cxd2880
make
sudo make install
sudo reboot
```

`make KDIR=/lib/modules/<version>/build` builds for a different kernel. Repeat
the same `KDIR` for `install`, `uninstall` and `clean`, because each make
invocation starts from the running kernel. The release comes from the tree
`KDIR` points at, and `make install` refuses modules whose vermagic does not
match it.

```sh
make KDIR=/lib/modules/<version>/build
sudo make KDIR=/lib/modules/<version>/build install
```

`make install` needs `modinfo` from kmod and does not build the modules: run
`make` first. For a tree that does not record `include/config/kernel.release`,
pass `KVER=<version>`; the vermagic check still applies. To stage the modules
without installing them, use `make DESTDIR=/tmp/stage install`.

`make check` runs the build tests in `tests/`; they need no kernel headers.

Use either the DKMS package or manual installation for a given kernel. To
remove the manual installation, run `sudo make uninstall` from the same
checkout and reboot.

## Module signing

Raspberry Pi OS kernels do not enforce module signature verification, so the
modules from this package load as they are: **the package does not sign
anything**. On a kernel that enforces signatures (`CONFIG_MODULE_SIG_FORCE`),
or with Secure Boot active, an unsigned module is refused with "module
verification failed".

If your system enforces signatures:

- enroll a Machine Owner Key (MOK) as the distribution describes, and sign the
  built module with it (`scripts/sign-file` from the kernel tree) after each
  DKMS build, or configure DKMS to sign for you
  (`sign_tool=` and `mok_signing_key=` in `/etc/dkms/framework.conf`);
- the key must be available to root on the board, so a signing setup is a
  local decision, not something a shareable package can carry;
- `dkms autoinstall` runs the same signing step on a kernel upgrade, which is
  why the DKMS configuration, not the package, is the place for it.

## Second HAT on SPI1

Raspberry Pi OS ships `rpi-tv` for one HAT on SPI0. For a second HAT, build and
install the overlay in [overlays](../overlays/README.md) and add the two
configuration lines it documents; each HAT gets its own adapter.

## Build a DKMS package

On Debian or Raspberry Pi OS, run `packaging/build-deb.sh` from the checkout.
It writes the source-only `.deb` to `dist/` without building the modules on the
packaging machine. The build number includes the commit count and short ID.

## Tests and coverage

Run the driver unit tests with GCC, the matching `gcov` and Python 3.

```sh
python3 tests/run_coverage.py
```

To run the same host suite with AddressSanitizer and UndefinedBehaviorSanitizer,
use a Clang installation with its sanitizer runtimes.

```sh
python3 tests/run_coverage.py --cc clang --sanitize
```

Run the suite under ThreadSanitizer with a Clang installation that supports it.

```sh
python3 tests/run_coverage.py --cc clang --tsan
```

The tests compile production files and drive them through a simulated SPI
bus and a programmable register file:

- `kmod/cxd2880_common.c`
- `kmod/cxd2880_devio_spi.c`
- `kmod/cxd2880_integ.c`
- `kmod/cxd2880_io.c`
- `kmod/cxd2880_spi_device.c`
- `kmod/cxd2880_tnrdmd_mon.c`
- `kmod/cxd2880_tnrdmd_dvbt_mon.c`
- `kmod/cxd2880_tnrdmd_dvbt2_mon.c`

The integration layer runs on a controllable clock, so the internal CPU wait
is exercised to completion and to its timeout; the SPI device wrapper uses
stubbed `spi_setup()`, `spi_sync()` and `spi_write_then_read()`; the common
monitors read a programmable register file that can fail any transfer; the
DVB-T and DVB-T2 monitors also sweep every register with a few interesting
values, which is how the sanitizer run caught a zero division and two signed
shift overflows in the code they check.

The SPI clock choice lives in an inline helper, `kmod/cxd2880_attach.h`, and
the suite requires it to stay at **100%** line coverage.

The CI job requires **more than 80% executable line coverage in each file**.
It lists covered and uncovered lines in the job summary. Missing execution
data also fails the check. The ARM64 build and DKMS installation run as a
separate check. Frontend tuning and reception require a real TV HAT.

The Kernel tests workflow runs the tuner monitor cases with KUnit in QEMU,
with separate KASAN/UBSAN and KCSAN kernels. A concurrent case starts two
monitor workers at the same register operation and checks that each tuner
keeps its own RF level. The host and kernel tests both use scripted register
replies. The line coverage report still comes from the host run above.

[releases]: https://github.com/enricolorenzoni59/cxd2880/releases
[rpi]: https://www.raspberrypi.com/documentation/accessories/tv-hat.html
[headers]: https://www.raspberrypi.com/documentation/computers/linux_kernel.html#kernel-headers
