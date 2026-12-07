# Testing

Three layers, none of which needs a TV HAT to run. The board is only required
for the parts that talk to the chip.

## Host tests

```sh
python3 tests/run_coverage.py                 # the whole suite and the table
python3 tests/run_coverage.py --cc clang --sanitize   # ASan + UBSan
python3 tests/run_coverage.py --cc clang --tsan       # ThreadSanitizer
python3 tests/run_coverage.py --report coverage.md    # write the table
```

`--gcov` defaults to the gcov matching `--cc`: `gcc-16` picks `gcov-16`, and
anything else picks plain `gcov`. The selected gcov has to implement
`--json-format`, which GCC 9 and newer do.

### macOS

Apple's `/usr/bin/gcov` and `xcrun llvm-cov gcov` have no `--json-format`.
Without `--gcov`, `run_coverage.py` detects that, prints a note and runs the
whole suite without the coverage gate, so `make check` and the sanitizer
commands work out of the box. For the real gate, install Homebrew GCC and use
the matching gcov:

```sh
brew install gcc
python3 tests/run_coverage.py --cc gcc-16 --gcov gcov-16
```

`--cc gcc-16` alone also finds `gcov-16`. `--no-coverage` runs the suite
without the gate on any host and cannot be combined with `--report`; the Linux
CI never passes it, so the gate stays mandatory there. An explicit `--gcov`
that lacks `--json-format` is an error instead of a silent skip.

Each test links the production objects it drives, against the shims in
`tests/include/`. What is covered:

| Test | Drives |
|---|---|
| `test_register_io.c` | `cxd2880_io.c`, `cxd2880_devio_spi.c`, `cxd2880_common.c` over a fake SPI bus |
| `test_spi_device.c` | `cxd2880_spi_device.c`: clock selection, transfers, error paths |
| `test_integ.c` | `cxd2880_integ.c` with a scripted IO |
| `test_tnrdmd_mon.c`, `test_dvbt_mon.c`, `test_dvbt2_mon.c` | the monitor functions, including the decoders' arithmetic |
| `test_attach.c`, `test_chip_id.c`, `test_regs.c`, `test_lna.c`, `test_status.c`, `test_iqcap.c`, `test_cpucmd.c`, `test_tsraw.c`, `test_ber_period.c` | the inline helpers and the debugfs command formats |

The gate is **80 % lines per production source** and **100 %** for the inline
helpers in `kmod/*.h`: they carry the parsing and formatting, and a mistake
there is silent on hardware. Failures in the gate name the file and the
missing lines.

What the host suite cannot reach: `kmod/cxd2880_top.c` (it needs a
`dvb_frontend`) and `spi/cxd2880-spi.c` (it needs a SPI device and a demux).
Both are exercised by the build, `sparse`/`smatch`/`-fanalyzer` and by the
board test below.

## Kernel tests

`tests/test_monitor.c` is also a KUnit suite: the same assertions run in a
QEMU kernel with KASAN and KCSAN, which is where a shift or an overflow in the
decoders would be reported as a sanitizer hit instead of a wrong number.

```sh
# the CI job does this; locally it needs a kernel tree and QEMU
python3 tools/testing/kunit/kunit.py run --kunitconfig=tests/kernel/monitor.kunitconfig
```

`tests/kernel/monitor.kunitconfig` and `monitor-kcsan.kunitconfig` are the two
configurations the CI runs.

## Kernel matrix

The CI builds against these kernel targets every week (`.github/workflows/kernel-matrix.yml`):

| Entry | How |
|---|---|
| Linux 6.6 LTS | kernel.org tarball, `defconfig` + `modules_prepare`, then both modules |
| Linux 6.12 | same, current stable |
| Raspberry Pi 5 | `linux-headers-rpi-2712` from the Raspberry Pi archive |
| Raspberry Pi OS 32-bit | `linux-headers-rpi-v7l` in an emulated Bookworm armhf userland. The job checks the ELF32 ARM module headers |
| Newest non-LTS (6.18) | same flow as the LTS entries; `continue-on-error`, so a break is visible without failing the run |

Each entry checks the vermagic and the `cxd2880_kmod_git` stamp. Run one
locally with the same script the workflow uses:

```sh
tests/kernel-matrix.sh 6.6.163 \
  https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.6.163.tar.xz \
  08ca57ee614714958ffc6aa6451e34fb96fc398001e7e16ff7fc6dbfccb94688
```

## Static checks

```sh
tests/static-analysis.sh          # sparse, smatch (pinned) and gcc -fanalyzer
make KDIR=... W=1
perl checkpatch.pl --no-tree --strict <diff>
shellcheck packaging/build-deb.sh packaging/debian/postinst packaging/debian/prerm
```

## DKMS package lifecycle

The ARM64 Bookworm job builds a baseline package and the candidate from the
same checkout, then installs the baseline over stock modules, upgrades,
runs DKMS autoinstall, downgrades, and removes the package. It checks both
module paths and stamps, the dpkg version and the DKMS registration. The
downgrade temporarily moves the stock copies aside so DKMS 3.0 compares
the two package versions and takes the version-conflict recovery path.

Run `bash tests/test_dkms_lifecycle.sh <kernel-release>` from the checkout
root inside a disposable ARM64 Bookworm container after preparing the
Raspberry Pi kernel image and matching headers as in the workflow.

## On a board

A behavioural change needs a real tune before the pull request:

```sh
modinfo -F cxd2880_kmod_git cxd2880
dvb-fe-tool -m -d 0                       # lock, SNR, signal, BER
cat /sys/kernel/debug/cxd2880/spi0.0/status
cat /sys/kernel/debug/cxd2880_spi/spi0.0/ts
```

To try a build without installing it, stop whatever holds the frontends
(Tvheadend, dvb-monitor), then:

```sh
sudo modprobe -r cxd2880_spi cxd2880   # also unloads dvb_core when unused
sudo modprobe dvb_core                 # insmod does not resolve dependencies
sudo insmod kmod/cxd2880.ko
sudo insmod spi/cxd2880-spi.ko
```

and `sudo rmmod cxd2880_spi cxd2880 && sudo modprobe cxd2880_spi` to go back
to the installed modules.

Record the board, `uname -r`, the module stamp and the output before and
after; that is what the pull request template asks for, and what
[status](status.md) records per release.
