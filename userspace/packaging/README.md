# Linux packaging

`build-deb.sh` builds one installable `.deb` for the userspace driver with the
system toolchain and `dpkg-deb`. It does not download or build anything from
the network.

## Build

```sh
cd userspace
./packaging/build-deb.sh
```

The output is `packaging/dist/cxd2880_<version>_<arch>.deb`. The version comes
from `CXD2880_API_VERSION` (`1.0.0` for API v1); override it with `VERSION=`,
and the output directory with `OUTDIR=`:

```sh
VERSION=1.0.1 OUTDIR=/tmp/debs ./packaging/build-deb.sh
```

Requirements: `make`, a C compiler, `dpkg-deb` (`dpkg-dev`) and, for a
root-owned archive, either a `dpkg-deb` with `--root-owner-group` (Debian
bookworm and newer) or `fakeroot`.

## Contents

The package installs under `/usr` and, on a multiarch host, uses the
multiarch library directory (`/usr/lib/<triplet>`):

| Path | File |
|---|---|
| `lib/libcxd2880.so.1` | shared library, soname `libcxd2880.so.1` |
| `lib/libcxd2880.so` | linker symlink to `libcxd2880.so.1` |
| `lib/libcxd2880-dvb.so` | optional DVB compatibility layer (Linux only) |
| `bin/cxd2880` | demo CLI |
| `bin/cxd2880-dvb-probe` | backend probe |
| `include/cxd2880.h` | public header |
| `lib/pkgconfig/cxd2880.pc` | pkg-config metadata |
| `share/man/man1/cxd2880.1` | man page |
| `lib/udev/rules.d/99-cxd2880.rules` | SPI permissions rule |
| `lib/udev/rules.d/99-cxd2880-ch347.rules` | CH347 USB access rule |

The DVB compatibility layer is built and installed only on Linux: it includes
the Linux DVB UAPI headers. macOS builds skip it in `make` and never reach this
script, which refuses to run off Linux. When `libusb-1.0` is available at
build time, the CLI includes the CH347 USB-SPI backend and the package also
installs the CH347 udev rule.

## Inspect and install

```sh
dpkg-deb --info packaging/dist/cxd2880_1.0.0_amd64.deb
dpkg-deb --contents packaging/dist/cxd2880_1.0.0_amd64.deb

sudo apt install ./packaging/dist/cxd2880_1.0.0_amd64.deb
# or, without a package manager:
sudo dpkg -i packaging/dist/cxd2880_1.0.0_amd64.deb
sudo ldconfig
```

`dpkg` runs `ldconfig` through its trigger when the library lands in a standard
directory. A consumer then compiles with `pkg-config --cflags --libs cxd2880`
and links with `-lcxd2880`; the runtime NEEDED entry is
`libcxd2880.so.1`, so updating a rebuilt library does not require relinking.

## Verify in a Debian container

The script itself needs no network. A throwaway Debian container needs the
compiler and `dpkg-dev` from the image's package archive, then the same script:

```sh
docker run --rm -v "$PWD/..:/src" -w /src debian:bookworm sh -c '
  apt-get update &&
  apt-get install -y --no-install-recommends build-essential dpkg-dev &&
  ./packaging/build-deb.sh &&
  dpkg-deb --contents packaging/dist/*.deb
'
```

If Docker is not available, the dry run is:

```sh
sh -n packaging/build-deb.sh
```

and install the staged tree on any Linux host with `make install
DESTDIR=/tmp/stage PREFIX=/usr`, then check the same file list the script
checks before `dpkg-deb` runs.

The script and the resulting contents were verified in a Debian 13 (trixie)
arm64 container: the library soname is `libcxd2880.so.1`, the linker symlink
points at it, `pkg-config --modversion cxd2880` reports `1`, and the example
compiles against the extracted package and records
`NEEDED libcxd2880.so.1`.

## Notes and gaps

- One binary package is built. A Debian policy split (`libcxd2880-1`,
  `libcxd2880-dev`, `cxd2880`) is future work; the file placement already
  matches the split.
- The package is not signed; sign it with `dpkg-sig`/`reprepro` in a release
  pipeline.
- It depends on `libc6`, plus `libusb-1.0-0` when the CH347 backend is built.
  The DVB layer needs no additional runtime libraries; it speaks the Linux DVB
  ioctl ABI over the same SPI transport.
