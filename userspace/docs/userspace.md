# Userspace CXD2880 driver

`userspace/` builds a userspace driver for the Sony CXD2880 DVB-T/T2
demodulator. It talks to the chip over `/dev/spidevB.C` and needs no kernel
module, no DKMS build and no reboot. This page describes the design, the API
lifecycle and the limits. Build and hardware results are in the
[userspace README](../README.md); the command-line reference is
[cxd2880(1)](../man/cxd2880.1).

## Architecture

The code is split so that the register-level tuner logic is shared with the
kernel driver and does not fork:

| Layer | Location | Role |
|---|---|---|
| Portable Sony core | `../kmod/cxd2880_*.c` | Register access, integration init, DVB-T/T2 tune and monitor logic. The same files the kernel module compiles. |
| Userspace shims | `compat/`, `src/cxd2880_spidev.c` | Minimal kernel API shims and the SPI transport over spidev. |
| `libcxd2880.so` | `src/libcxd2880.c` | Device lifecycle, tune sequence, TS buffer protocol, PID filter and scan engine. Public header `include/cxd2880.h`. |
| Optional DVB compatibility layer | `src/cxd2880_dvb.c` → `libcxd2880-dvb.so` | Presents tuners as logical DVB adapters through a small `net_*` backend interface. |
| Demo CLI | `src/cxd2880_cli.c`, `src/cli_parse.c` → `cxd2880` | Stream, scan, list and probe modes. Also the reference user of the library. |
| Backend probe | `tests/dvb_probe.c` → `cxd2880-dvb-probe` | Loads the DVB compatibility layer and walks enumerate, tune, status and TS read. |

The portable core is compiled unchanged against the shims. All hardware
knowledge stays in the shared files; the userspace layer only supplies a
transport and a lifecycle. Keeping the core identical makes a fix in `kmod/`
apply to both builds and keeps the two frontends behaviourally comparable.

The SPI transport uses mode 0, 8 bits per word and a 50 MHz clock. A register
read is a command/address write followed immediately by a data read with chip
select held low across both transfers. The TS path uses the demodulator's SPI
TS buffer: the host polls the packet count, reads whole 188-byte packets and
never splits a packet.

`libcxd2880-dvb.so` is optional. It does not add a kernel driver; it maps the
library onto the logical DVB adapter interface understood by some recorders.
It exports `net_open`, `net_ioctl`, `net_close`, `net_dup`, `__net_read`,
`net_connect`, `net_device_enum` and `media_build_version`, and turns one SPI
tuner into `frontend0`, `demux0` and `dvr0` under a logical adapter number.
The CLI and `libcxd2880.so` do not depend on it.

## Host platforms

Linux and macOS are supported hosts. Linux can use `/dev/spidevB.C` or a
CH347 USB-SPI bridge; macOS uses the CH347 (the spidev transport is stubbed
and returns `ENOTSUP`). The same core and public API build on both platforms,
as `libcxd2880.so` and `libcxd2880.dylib`. The DVB compatibility layer and
`cxd2880-dvb-probe` are Linux-only because they include the Linux DVB UAPI.

## API lifecycle

The public header is `include/cxd2880.h`. The intended sequence is:

1. **Find a tuner.** `cxd2880_discover(bus, paths, max)` probes the CH347 when
   available and the existing `/dev/spidev*` nodes, and returns those that
   answer with a CXD2880 chip ID.
   `bus` may be `NULL` for every node, a bus token such as `spi1`, or an exact
   path. `cxd2880_probe(path, &chip_id)` checks one node without opening a
   device. A node owned by the kernel `cxd2880` driver does not appear,
   because spidev cannot bind the same SPI device.
2. **Open.** `cxd2880_open(&dev, path, speed_hz)` opens the node, verifies the
   chip ID, creates the tuner context and runs the integration init. Pass 0
   for the default 50 MHz SPI clock. The call can fail with `-ENODEV` when the
   bus answers but the ID is not a CXD2880.
3. **Tune.** `cxd2880_tune(dev, frequency_hz, bandwidth_hz, standard, plp_id)`
   runs the two-phase tune and leaves the TS flowing. It blocks for roughly a
   second while the AGC settles. `CXD2880_AUTO` tries DVB-T2 first and falls
   back to DVB-T after up to three seconds without a lock.
   `cxd2880_tune_profile()` is the same call with an explicit DVB-T2 profile.
4. **Read state.** `cxd2880_read_status()` fills `struct cxd2880_status`;
   `cxd2880_get_stats()` fills `struct cxd2880_stats` with the common and
   DVB-T/T2 monitor fields, including pre/post BER, block errors and PER
   (integer parts per billion, per measurement period):
   frequency, bandwidth, the system actually tuned, raw sync state, TS lock,
   signal/carrier/lock flags, SNR in millidecibels and chip ID.
   `cxd2880_read_signal()` returns a percentage for a DVBv5-style signal
   scale. `cxd2880_read_carrier_offset()` and `cxd2880_read_rf_level()` expose
   the fine offset and the RF level.
5. **Filter (optional).** `cxd2880_set_pid_filter()` passes up to 16 PIDs
   through the hardware filter, or drops them with `negative` set.
   `cxd2880_clear_pid_filter()` restores all-PID output.
6. **Stream.** `cxd2880_read_ts(dev, buf, buflen, timeout_ms)` returns whole
   188-byte packets, 0 on timeout, or a negative errno. The buffer must hold
   at least one packet. A large buffer reduces the number of SPI round trips.
7. **Close.** `cxd2880_close(dev)` stops the TS path and closes the node.

`cxd2880_strerror()` converts a negative errno returned by the library into a
message. Errors are returned as negative errno values throughout.

A minimal stream loop:

```c
struct cxd2880_dev *dev;
struct cxd2880_status st;

if (cxd2880_open(&dev, "/dev/spidev1.0", 0))
        return 1;
if (cxd2880_tune(dev, 602000000, 8000000, CXD2880_DVBT, 0))
        goto out;
for (;;) {
        unsigned char buf[188 * 100];
        ssize_t n = cxd2880_read_ts(dev, buf, sizeof(buf), 1000);

        if (n < 0)
                break;
        if (n)
                fwrite(buf, 1, (size_t)n, stdout);
}
out:
cxd2880_close(dev);
```

## Thread safety

One `struct cxd2880_dev` is not thread-safe. Serialise calls on a device and
open one device per tuner. One process can drive several handles at once, one
per tuner, each on its own thread; all state lives in the handle
(`tests/test_multidev.c` checks that filters, counters and cancellation do not
leak between handles, and `tests/hw/two_streams.c` runs the hardware case).

Each handle holds an advisory `flock()` on its spidev node for as long as it is
open. A second `cxd2880_open()` on the same node fails immediately with
`-EBUSY`, and the CLI prints `Device or resource busy`, so two recorders
cannot interleave transfers on one tuner. The lock only coordinates userspace
processes: the kernel driver does not take it, so unbind the driver before
opening the node from userspace.

The library does not take an internal lock around SPI transfers, because a
recorder normally owns one tuner per thread and an extra lock would only add
latency to the TS path.

The single exception is `cxd2880_cancel()`, which is safe to call from
another thread or a signal handler: it only sets a per-device flag that the
tune phases, the TS read loop and the scan engine check. A scan holds the device, so the device
cannot stream while a scan is running. To scan and record at the same time,
use two tuners.

The scan callback runs on the thread that called `cxd2880_scan()`. Returning
non-zero from the callback stops the sweep.

## Blind-scan model

`cxd2880 scan` is a **tune-and-lock sweep**, not a spectrum analyser. The
CXD2880 exposes no RF energy measurement that avoids tuning, so the scanner
builds a grid of candidate centre frequencies and, for each one:

1. tunes the demodulator (and runs the AGC settle),
2. optionally reads the RF level and applies the RSSI gate,
3. polls sync and TS lock for the dwell time,
4. optionally retries at fine offsets,
5. optionally reads PSI for identification,
6. reports the candidate and moves on.

A candidate is stopped at the first system/bandwidth/offset that produces a
reportable result, so a DVB-T mux is not retried as DVB-T2 once it has passed
the report thresholds. `--dry-run` prints the grid without touching the tuner.

The cost is therefore one tune per candidate, plus the dwell. A full UHF
channel sweep takes tens of seconds, not the fraction of a second a spectrum
sweep would take. The scan can be split across tuners; each tuner owns its
own device and its own slice of the grid.

`--plp all` is a second dimension: after a DVB-T2 acquisition the scanner
reads the L1 post, retunes every data PLP and reports each one that passes the
thresholds (with `--require-ts-lock`, each one with a TS lock). A multi-PLP
mux therefore yields one result per PLP, so identification is per PLP.

`--channels` accepts a range or a comma-separated list (`21-24,30,36-38`).
`--checkpoint FILE` appends every result as a JSON line with a temp-file and
rename, and `--resume FILE` skips the frequencies already present in that
file. Resume currently keys on frequency only.

## Power and error counters

`cxd2880_sleep()` puts the tuner to sleep through the portable core and
`cxd2880_wake()` re-runs the create/init path; `cxd2880_close()` sleeps the
tuner before closing the SPI descriptor. The BER/PER registers are read as a
snapshot after a successful tune, not accumulated into a frontend-style cache.
DVB-T measurement periods are ported from the kernel driver; DVB-T2 uses the
conservative fallback until the L1-derived periods are ported.

## Recovery

`cxd2880 reset` opens a spidev node and replays the SYS init sequence for the
ES1.11 and ES1.0x variants without trusting the chip ID. It is meant for a
tuner left in an unknown state after a killed stream or an aborted low-speed
SPI experiment. It needs the SPI device bound to spidev; rebind the kernel
driver afterwards, or select the CH347 transport. A successful run reports
the recovered chip ID.

A different stuck state is a failed tuner power-on. SYS `0x2a` is the power
control (0x00 on, 0x03 off) and SYS `0x2b` is the power request. A power-on
attempt can stop after setting `0x2b=0x01` but before setting `0x2a=0x00`,
usually because the power-good bit in SYS bank 0x0a reads low. The DVB-T tune
path sees `0x2b=0x01` and assumes the tuner is already on, so it stays off and
never locks; the chip ID, init registers and RF level still look fine.

Before a DVB-T tune the library reads the two registers and, if the tuner is
off while power was requested, writes `0x2b=0x01` and `0x2a=0x00` directly.
That powers the tuner and restores lock without a reboot. The test is
`tests/test_power.c`.

### Bus removal and transport faults

The library remembers the SPI node and speed used by `cxd2880_open()`. A
transport that disappears or breaks returns `-ENODEV`, `-EPIPE` or `-EIO` from
`cxd2880_read_ts()`; `-EIO` is reported only after the internal transfer
retries are exhausted. Those errors mark the handle as faulted: later reads
return the same errno without touching the bus, and the device is never
reopened inside the hot TS path. A timeout (`-ETIMEDOUT`) or a bad request
(`-EINVAL`) is left as an ordinary error and does not invalidate the bus.

When the device is reachable again, call:

```c
err = cxd2880_recover_bus(dev);
if (err == 0)
    err = cxd2880_tune(dev, frequency_hz, bandwidth_hz,
                       CXD2880_DVBT, 0);
```

`cxd2880_recover_bus()` closes the descriptor and reopens the same node at
the same speed, then replays the tuner init sequence. It clears a pending
cancellation and keeps the diagnostic LNA threshold override. The handle comes
back initialised but not tuned, so a new tune is required before reading TS.
If reopening or init fails, the handle stays closed and the call can be tried
again; it is still safe to pass to `cxd2880_close()`. `tests/test_bus_recover.c`
covers ENODEV, EPIPE, EIO, a partial transfer, a timeout, reopen failures and
1000 repeated read/close and failed-open cycles.

## RSSI gate

The demodulator's RF level is readable after the second tune stage, before a
lock. `--rf-level` reports it for every candidate; `--min-rf DBM` skips the
lock dwell when the level is below the gate. This is a gate on the dwell, not
on the tune: the AGC settle is still paid, so the saving is bounded. On the
reference board a gate around -80 dBm (roughly the noise floor plus 5 dB)
skipped empty channels and cut a UHF sweep from 42 s to 37 s without losing a
mux. The measured levels are in the [README](../README.md#rssi-gate); do not copy
the number to another board without measuring its noise floor.

## Identification

With `--identify`, the scanner reads PAT, SDT, NIT and the EIT
present/following tables after a TS lock and fills:

| Field | Source |
|---|---|
| `cell_id` | DVB-T TPS or DVB-T2 L1 pre-signalling |
| `onid` | SDT original network id |
| `tsid` | PAT or SDT transport stream id |
| `provider` | SDT service provider (first non-empty service) |
| `network` | NIT network name, when the mux carries it |
| `services` | SDT `service_descriptor` list, with EIT short events |

Identification is best effort: a mux with a long PSI repetition period, or a
short `--identify-ms` budget, can produce a lock without identifiers. The
default budget is 3 s. After PAT and SDT arrive, the scan waits at most
500 ms for the optional NIT and 1 s for the optional EIT present/following
table, then exits early, so a mux that omits both does not use the whole
budget.

The `services` array is bounded to `CXD2880_SCAN_MAX_SERVICES` (32) entries.
Each entry carries `service_id`, `service_type`, `name`, `provider` and the
first EIT short event (`event_name`, `event_text`) for that service id. The
EIT scan accepts table ids 0x4e..0x6f on PID 0x12; only `short_event_descriptor`
(0x4d) is decoded. Names are raw DVB text bytes with no character set
conversion.

Some muxes omit fields at the source: a service descriptor can carry an empty
provider name, a mux can omit the NIT entirely, and the EIT may arrive after
the grace period or not at all, so `provider`, `network`, `has_event` or the
event strings stay empty even after a successful read. The 546 MHz DVB-T2 mux
in the CH347 validation is an example: ONID 9018 and TSID 16516 are present,
but every SDT provider name is empty and there is no NIT at all. The fields
are `-1` or empty when they were not read. `cell_id` is available from the
physical layer even when PSI is not.

`cxd2880_scan_service_count()` and `cxd2880_scan_get_services()` expose the
same list to library users. They are new functions and a new struct, so the
existing `cxd2880_scan_result` layout is unchanged; see
[abi.md](abi.md). Read them inside the scan callback: the list describes the
result being delivered and is replaced by the next identification.

## Permissions

The process needs read and write access to `/dev/spidevB.C`. Options, in
order of preference:

- Add the user to the `spi` group and install
  `udev/99-cxd2880.rules`, which sets `GROUP="spi", MODE="0660"` on
  `/dev/spidev*`. The rule matches only the `spidev` subsystem and does not
  replace distribution rules. udev reads `/etc/udev/rules.d` and
  `/usr/lib/udev/rules.d`; the Makefile installs under
  `$(PREFIX)/lib/udev/rules.d` by default, so use
  `make install UDEVDIR=/etc/udev/rules.d` on a system that does not scan the
  prefix path.
- Run the client as root, for a one-off test only.

The kernel `cxd2880` driver and spidev cannot own the same SPI device. If a
tuner is bound to the kernel driver, unbind it or use a device-tree overlay
that describes the HAT as spidev. The unbind/bind sequence is in the
[README](../README.md#freeing-a-tuner-from-the-kernel-driver). Do not load the
kernel driver for a tuner that userspace owns.

## Packaging

`make install` installs:

| Path | File |
|---|---|
| `$(PREFIX)/lib/libcxd2880.so.1` | shared library, soname `libcxd2880.so.1` |
| `$(PREFIX)/lib/libcxd2880.so` | linker symlink to `libcxd2880.so.1` |
| `$(PREFIX)/lib/libcxd2880-dvb.so` | optional DVB compatibility layer |
| `$(PREFIX)/bin/cxd2880` | demo CLI |
| `$(PREFIX)/bin/cxd2880-dvb-probe` | backend probe |
| `$(PREFIX)/include/cxd2880.h` | public header |
| `$(PREFIX)/lib/pkgconfig/cxd2880.pc` | pkg-config metadata |
| `$(PREFIX)/share/man/man1/cxd2880.1` | man page |
| `$(PREFIX)/lib/udev/rules.d/99-cxd2880.rules` | SPI permissions rule |

`PREFIX`, `LIBDIR`, `BINDIR`, `INCLUDEDIR`, `PCDIR`, `MANDIR` and `UDEVDIR`
can be overridden per invocation. `DESTDIR` is honoured, so a package can
stage the tree. `make uninstall` removes the installed files (not the
directories).

Building against the library:

```sh
cc $(pkg-config --cflags cxd2880) tuner.c $(pkg-config --libs cxd2880)
```

The version in `cxd2880.pc` tracks `CXD2880_API_VERSION`, not the kernel
package version. The Linux library is installed as `libcxd2880.so.1` with a
`libcxd2880.so` symlink for the linker, so `-lcxd2880` keeps working while the
runtime dependency stays on the versioned soname. The ABI promise, the soname
rules and the header deprecation policy are in
[abi.md](abi.md). `packaging/build-deb.sh` stages the same install tree into a
Linux `.deb`; see [packaging/README.md](../packaging/README.md).

## Performance and buffers

`cxd2880_read_ts()` copies whole 188-byte packets only. A request is capped by
the caller's buffer, by `CXD2880_MAX_TS_PKT` (1000 packets, 188 kB) and by the
spidev transfer size. At open the library asks the kernel for 256 KiB with
`SPI_IOC_WR_BUFSIZ`; where that ioctl is missing (Raspberry Pi 6.18, for
example) it reads `/sys/module/spidev/parameters/bufsiz` instead of assuming
4 KiB. The default is still 4 KiB, i.e. 21 packets per SPI transfer. When the
status poll reports a backlog larger than one transfer, `cxd2880_read_ts()`
drains all of it up to the caller's buffer in consecutive blocks under that
single poll; the demo CLI reads in 188,000-byte blocks with a 100 ms poll
timeout.

The tuner's TS FIFO holds about 1100 packets, which is only ~68 ms at
24.7 Mbit/s. A stall longer than that in the reader thread loses packets: an
injected 60 ms stall left the backlog at 995 packets with no loss, an 80 ms
one overflowed. On that board `spi0.0` reaches ~48 Mbit/s while `spi1.0`
(auxiliary SPI) tops out at ~30 Mbit/s, so a 24.7 Mbit/s mux on `spi1.0`
already uses 83% of the bus. Under eight CPU load generators and continuous
`fsync` on the SD card, a normal-priority reader overflowed in less than a
minute.

The reader therefore asks for `SCHED_FIFO` priority 10: the CLI does it by
default (`--no-rt` disables it; without CAP_SYS_NICE it prints a warning and
continues at normal priority) and the DVB shim's TS thread does the same
(`CXD2880_DVB_RT_PRIO` overrides the priority, `0`/`off` disables it; the
container needs `SYS_NICE` or an `rtprio` limit for it to take effect). The
CLI also prints `--stats` and `--stats-json` from a separate thread, so a
blocked log cannot stop the SPI reads, and enlarges its stdout pipe to 1 MiB
(best effort) to absorb a pause in a downstream validator. The DVB shim bounds
its wait on a full dvr pipe to `CXD_DVB_PIPE_WAITS` (5 ms), well below the
FIFO, and drops the block instead of starving the tuner. External `chrt -f 10`
still works for processes that set the policy themselves.

Measured on rpi251 at 594 MHz (24.7 Mbit/s) and rpi244 at 626 MHz (DVB-T2,
36.0 Mbit/s):

| Consumer | CPU | Max RSS |
|---|---|---|
| CLI, 30 s stream | 3.51 s (11% of one core) | 10.4 MiB |
| Two streams in one process, 10 s | 3.84 s total (35% of one core) | 10.8 MiB |

The one-hour DVB-T soak stayed at `overflow=0`, `underflow=0`, `read_err=0`
with a peak backlog of 732 packets. The 10-minute DVB-T2 run at 36.0 Mbit/s
also stayed at zero errors with a peak backlog of 833. On that board `spi0.0`
sustained 36 Mbit/s while `spi1.0` (auxiliary SPI) saturated near 27 Mbit/s;
use the main SPI controller for full-mux captures, or a PID filter on the
auxiliary one. A 300 s soak at 594 MHz on `spi1.0` under the same load (eight
`yes` processes plus a 64 MiB `fsync` loop), with `--stats` written to the SD
card, read 4,934,601 packets at 24.74 Mbit/s with `sync=0`, `cc=0`,
`overflow=0` and `max_backlog=286`.

## Limitations

- Only the SPI transport-stream output is implemented. The parallel and
  SDIO output modes and the diversity (two-chip) mode are not.
- One device handle represents one tuner. There is no multi-chip
  coordination in the library.
- The scanner is a tune-and-lock sweep; there is no spectrum or energy scan
  that avoids tuning, and no hardware-assisted blind scan.
- Identification depends on PSI being present and on the read budget.
- The kernel driver's `iqcap`, `cpucmd`, debugfs and sysfs diagnostics are
  not exposed in userspace.
- There is no standard userspace DVB frontend ABI. The optional compatibility
  layer covers the logical-adapter interface used by some recorders; the CLI
  pipe is the simplest integration.
- The code is GPL-2.0-only. A process boundary is the straightforward way to
  combine it with differently licensed software.
- The kernel driver has richer diagnostics and is the better choice when a
  kernel frontend is acceptable. The userspace build exists for systems where
  a kernel module is not.

The plan and the parity matrix against the kernel driver — what is done, what
is intentionally different and what is still missing — are tracked in
[issue #92](https://github.com/enricolorenzoni59/cxd2880/issues/92).
