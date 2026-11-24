# Testing

Three layers, cheapest first. The host tests and the static checks run on
every pull request, the kernel sanitizers need a Raspberry Pi and a rebuilt
kernel.

## Host tests

The command parser and the dump formatter of the debugfs `regs` file live in
`kmod/cxd2880_dbg_regs.h` with no kernel dependency, so the same code builds
for the host and runs under the userspace sanitizers.

| Command | What it runs |
|---|---|
| `make -C tests test` | Cases for every command form, plus a deterministic fuzz loop. |
| `make -C tests asan` | The same, with `-fsanitize=address,undefined`. |
| `make -C tests tsan` | The same, with `-fsanitize=thread` on a model of the file protocol. |
| `make -C tests coverage` | Line and branch coverage of the header, needs `gcovr` 7. |

The cases cover the documented syntax (`sys|dmd bank addr len`,
`w sys|dmd bank addr byte...`), the bounds of a bank, the 16 byte limit of a
write, malformed numbers, extra tokens and the line breaks of the dump. The
fuzz loop feeds random strings and checks that a parsed request always fits
`CXD2880_REG_BANK_SIZE` and that a poke never leaves the selected bank.

These are host tests: they check the logic that handles a write to the file,
not the SPI transfers, the locking or the seq_file integration. They are also
the regression test for the race fixed in #1: the request is parsed into a
caller-owned structure, so a reader can never see a length that does not
match its buffer.

`tests/kernel_shim.h` supplies `kstrtou8()` and `kstrtou16()` with the kernel
semantics (`0x` prefix, leading zero means octal, full string consumed, range
checked). Keep it in sync with `lib/kstrtox.c` if a test starts to depend on
an edge case.

## Static checks

`.github/workflows/ci.yml` builds both modules on ARM64 against the Ubuntu
generic kernel headers with `W=1`, checks them with `sparse` and runs
`shellcheck` on the scripts. Warnings from `kmod/` and `spi/` fail the job;
the compiler version notices and the missing `vmlinux` BTF notice do not.

The build uses the headers of a kernel with `CONFIG_DVB_CXD2880=m`, which is
what the external module build expects. Clang is not used: the kernel headers
ship the flags of the compiler that built the kernel, so a clang build
against gcc-built headers fails in the kernel Makefiles.

## Kernel sanitizers

`-fsanitize=address`, `-fsanitize=thread` and `-fsanitize=undefined` are
userspace runtimes. A module runs in kernel space without libc, so it cannot
link them; the kernel has its own implementations:

| Userspace | Kernel | Finds |
|---|---|---|
| ASan | KASAN | Heap, stack and vmalloc out-of-bounds, use-after-free. |
| TSan | KCSAN | Data races on plain memory accesses. |
| UBSan | UBSAN | Shifts, bounds, divide by zero, signed overflow, bad enums. |
| — | KFENCE, lockdep, kmemleak, debug objects | Sampling OOB, lock order, leaks, use-after-free of kernel objects. |

KASAN and KCSAN are mutually exclusive (`KCSAN` depends on `!KASAN`), so they
need two kernel builds. UBSAN, KFENCE and the debug checks are in
`tests/kernel/sanitize-common.fragment` and combine with either.

The driver creates its debugfs files only after a successful attach, and an
attach needs a real CXD2880 on the SPI bus, so these runs need the hardware.
Build the kernel with the fragments, then build the modules against that
tree so the sanitizer flags apply:

```sh
git clone --depth 1 -b rpi-6.12.y https://github.com/raspberrypi/linux
cd linux
make bcm2711_defconfig                # bcm2712_defconfig on a Pi 5
scripts/kconfig/merge_config.sh .config \
	../cxd2880/tests/kernel/sanitize-common.fragment \
	../cxd2880/tests/kernel/sanitize-kasan.fragment
make olddefconfig
make -j"$(nproc)" Image modules dtbs
```

Install the kernel and its modules the way Raspberry Pi OS expects, keep the
previous kernel available, and reboot. Then, from the driver checkout:

```sh
make KDIR=../linux
sudo make KDIR=../linux install
sudo modprobe cxd2880_spi
```

`tests/regs-stress.sh` runs the documented protocol from several processes at
once, checks the replies and looks for sanitizer reports in `dmesg`:

```sh
sudo tests/regs-stress.sh /sys/kernel/debug/cxd2880/spi0.0/regs 8 500
```

The fourth argument turns the `dmesg` check off, which helps when the ring
buffer wrapped during boot. KASAN reports only the first error unless
`kasan_multi_shot` is on the kernel command line. Register writes are left
out on purpose, they can require a power cycle to recover.

Repeat with `sanitize-kcsan.fragment` instead of the KASAN one. KCSAN is
noisy by design: it reports every racing access pair it samples, including
the ones the driver already tolerates.

### Kernel coverage

`CONFIG_GCOV_KERNEL=y` instruments the kernel, and `kmod/Makefile` asks for
`cxd2880_top.o` explicitly, so a sanitized build also produces `.gcda` files
under `/sys/kernel/debug/gcov/`. They mirror the path of the `.gcno` in the
build tree; copy them back next to the objects and run `gcovr`:

```sh
sudo find /sys/kernel/debug/gcov -name 'cxd2880_top.gcda' -exec cp {} kmod/ \;
gcovr --root . --filter 'kmod/cxd2880_top.c' kmod/
```

gcov needs the compiler that built the kernel, slows everything down and is
only meaningful after the stress script ran, so treat the numbers as a hint,
not as a gate. The host tests above are the coverage that CI enforces.

## What is not covered

There is no QEMU or fake-SPI setup: `cxd2880_attach()` has to succeed for the
debugfs files to appear, and that needs chip responses a test double does not
provide. Fault injection through `failslab` and `fail_page_alloc` would be
the next step for the allocation error paths, none of which live in the
`regs` file.
