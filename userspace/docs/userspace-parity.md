# Kernel parity matrix

This page tracks the userspace driver against the kernel driver. It covers the
MVP items (M0–M8), the kernel-parity items (P1–P14) and the userspace-only
blind scan (B1–B5) from [issue #92](https://github.com/enricolorenzoni59/cxd2880/issues/92).
A row is **done** only when the library API or CLI surface exists and has been
exercised on hardware or by an automated host test. **Partial** means a subset
is implemented; **missing** means no implementation; **blocked** means the
implementation is not the limiting factor (no mux, no second branch, no CI
runner).

The kernel side is the `kmod/` driver: its frontend ioctls and cached monitor
values, the `cxd2880/` sysfs snapshot, and the debugfs files `status`,
`status_fast`, `chip_id`, `regs`, `lna_thrs`, `iqcap`, `cpucmd` and `tsraw`
(`kmod/cxd2880_top.c`, `kmod/cxd2880_dbg_*.h`, `spi/cxd2880-spi.c`).

## Status at a glance

| Area | Status | What is left |
|---|---|---|
| MVP deliverable (library, CLI, install) | done | tagged `v1.2.0` |
| DVB-T monitors | partial | spectrum-sense inversion, noisy-mux comparison |
| DVB-T2 monitors | partial | multi-PLP validation |
| Diagnostics | done | kernel debugfs log-level control is out of scope |
| TS output configuration | done | `cxd2880_ts_config_get/set`, `tsconfig` |
| Performance target | done | 36.0 Mbit/s DVB-T2 on `spi0.0` and 40.21 Mbit/s on a CH347T, 0 CC errors |
| Blind scan | partial | multi-PLP validation and kernel-driver comparison |
| Robustness and CI | partial | automated fault injection, hardware-in-the-loop |
| USB-SPI transport | done | CH347 on Linux and macOS, 40.21 Mbit/s with 0 CC |
| Antenna TUI | done | scan, video preview and live diagnostics; `make check-tui` in CI |

## Measured results

Reference boards: `rpi251` (Raspberry Pi 4B, two TV HATs, no DVB-T2 signal)
and `rpi244` (Raspberry Pi 4B, two TV HATs, antenna towards Monte Venda), both
on kernel `6.12.62+rpt-rpi-v8`. All numbers below are from runs recorded in
the userspace README, the hardware test notes and the issue thread; they are
not extrapolated.

| Check | Result |
|---|---|
| Chip ID | `0x6a` on `/dev/spidev1.0` |
| DVB-T lock at 602 MHz | sync 6, TS lock, 64,820 packets in 5 s, 12,186,160 bytes, 19.5 Mbit/s, 0 sync errors, 0 continuity errors |
| DVB compatibility probe | 12,186,348 bytes, 64,821 packets, 0 bad sync, 0 CC errors, 19.50 Mbit/s |
| `ffprobe` on the capture | `mpegts` with H.264 video and MPEG audio |
| PID filter (`--pid 0`) | only PID 0 packets observed |
| `--system auto` | tried DVB-T2, fell back to DVB-T, locked |
| Ten-minute soak, 594 MHz | 9,870,225 packets, 0 sync errors, 0 CC errors, `overflow=0`, `underflow=0`, `max_backlog=615`; mux rate 24.7 Mbit/s |
| One-hour soak, 594 MHz | 59,241,435 packets, 0 sync errors, 0 CC errors, `overflow=0`, `underflow=0`, `max_backlog=732`; validator exit 0 |
| Two HATs, one process, 10 s | 162,386 and 162,384 packets, `overflow=0`, `read_errors=0` on both handles |
| PID filter change mid-stream | stream continued, `ts_starts` stayed 1, new four-PID filter read back |
| Second open of a busy tuner | fails fast with `-EBUSY` / `Device or resource busy` |
| Userspace vs kernel, 594 MHz | both lock; kernel CNR 27.641 dB vs userspace SNR 28.244 dB; RF level -45.625 vs -45.500 dBm; pre-BER zero on both |
| CPU and RSS | CLI: 3.51 s CPU for a 30 s stream (11%), 10.4 MiB max RSS. Two streams in one process: 3.84 s CPU for 10 s (35% of one core for both), 10.8 MiB max RSS |
| UHF sweep, channels 21–48, DVB-T, 300 ms dwell | 10 muxes in 37 s |
| DVB-T2-only sweeps on rpi251 | UHF 21–48, UHF 49–69 and VHF III: no TS lock; no DVB-T2 signal at that site |
| DVB-T2 on rpi244, 626 MHz | Rai Mux B locks on both HATs: 256-QAM 3/4, one data PLP, ONID 8572, TSID 2, provider Rai, network_id 12289 |
| DVB-T2 10-minute run, 626 MHz, `spi0.0` | 14,364,994 packets, 2,700,618,872 bytes (36.0 Mbit/s), `overflow=0`, `underflow=0`, `max_backlog=833`, validator 0 sync / 0 CC |
| Same mux on `spi1.0` | full passthrough saturates around 27 Mbit/s and overflows; the auxiliary SPI controller is the limit. With a 3-PID hardware filter it passed 375 packets in 15 s with `overflow=0` |
| DVB-T2 SNR | kernel frontend 31–33 dB; userspace `status` 30.9 dB after the lock settles |
| Same sweep with identification | 10 muxes in 42 s |
| Two HATs, 21–34 and 35–48 in parallel | same 10 muxes in 22 s |
| RSSI gate `--min-rf -80` | sweep 42 s → 37 s, same 10 muxes |
| Identification example, 602 MHz | `cell_id=8152`, `onid=8572`, `tsid=163`, provider `Rai` |

The RSSI levels measured for the gate were: 594 MHz -46.0 dBm, 610 MHz
-46.4 dBm and 602 MHz -58.4 dBm (lock); 626 MHz -75.9 dBm (sync only);
586, 578 and 618 MHz -83.8, -91.5 and -92.6 dBm (noise). These are board and
site specific.

A CH347T in bulk SPI mode captured a 546 MHz DVB-T2 mux for 30 seconds at a
60 MHz SPI clock: 40.21 Mbit/s with 0 continuity errors, `overflow=0` and
`underflow=0`. At the default 30 MHz CH347 clock the same transport tops out
around 28 Mbit/s.

Not measured: a DVB-T2 multi-PLP mux. The 35 Mbit/s MVP/P11 criterion is met
on the Rai Mux B (36.0 Mbit/s for 10 minutes, 0 CC) and on the CH347T
(40.21 Mbit/s for 30 s, 0 CC). A 24-hour soak is running on the reference
board with the procedure in `tests/hw/README.md`. The two-HAT parallel run is
10 s; the one-hour run is single-HAT.

## MVP (M0–M8)

| Kernel feature | Userspace API | CLI | Test / status | Notes |
|---|---|---|---|---|
| M0. Design note and API sketch | `userspace/docs/userspace.md`, `include/cxd2880.h` | — | done | Architecture, lifecycle, threading, error model and limits are documented. The promised `struct cxd2880_open_opts`/`struct cxd2880_tune_params` did not survive review: the API uses explicit arguments instead. |
| M1. Portable core and build | `libcxd2880.so`, `cxd2880.pc` | — | done | `make`, `make check`, `make install DESTDIR=…` and `pkg-config` work; the active userspace CI builds and checks with gcc on x86_64 and arm64, runs the host checks under clang ASan/UBSan, builds and inspects the Linux `.deb`, and builds and checks on `macos-latest` with libusb and json-c. |
| M2. SPI transport and lifecycle | `cxd2880_probe()`, `cxd2880_discover()`, `cxd2880_open()`, `cxd2880_close()` | `--probe`, `--scan`, `--bus ch347` | done | Mode 0, 8 bit, 50 MHz default, configurable speed; multi-CS discovery; chip ID `0x62`/`0x6a`; two HATs opened on rpi251. The CH347 USB-SPI transport uses the same lifecycle on Linux and macOS and is discovered by `cxd2880_discover()`. Each open takes an advisory `flock()` and a second open of the same node fails with `-EBUSY`. Repeated open/close is covered by the fake-transport lifecycle test. Device listing is `--scan`; there is no `list` subcommand as sketched in the issue. |
| M3. Tune state machine | `cxd2880_tune()`, `cxd2880_tune_profile()`, `cxd2880_cancel()` | `--system`, `--plp`, `--bw`, `--freq`, SIGINT/SIGTERM | partial | DVB-T, DVB-T2 and `auto` with T2-first fallback; PLP and base/lite profile; phase 1/AGC/phase 2 timing from the kernel core. The TS buffer is cleared and its counters reset on the first read after a tune; the CLI resets the PID filter after tune. Tune, read and scan cancellation are host-tested and SIGINT during a tune exits cleanly. There is still no documented retune-during-tune policy. |
| M4. TS reader and PID filter | `cxd2880_read_ts()`, `cxd2880_set_pid_filter()`, `cxd2880_get_ts_stats()` | default stream mode, `--pid`, `--negative`, `--stats` | partial | Whole 188-byte packets, bounded read, 16 hardware PID slots, positive/negative filters, TS starts/packets/bytes/overflow/underflow/info/read errors/max backlog. Transient SPI transfers are retried with a bounded backoff. 36.0 Mbit/s on `spi0.0` and 40.21 Mbit/s on a CH347T are recorded; see P11. |
| M5. Demo CLI | — | stream, `status`, `scan`, `reset`, `regs`, `cpucmd`, `lna`, `tsconfig`, `tsraw`, `iqcap`, `--probe`, `--check`, `--quiet`, `--version`; `cxd2880-tui` | done | TS on stdout, status on stderr, exit codes 0/1/2. Piped to `ffmpeg`/`ffprobe` and to `check_stream.py` on rpi251. The optional `cxd2880-tui` shares the library for scan, video preview and live diagnostics. |
| M6. Tests and hardware validation | host unit tests, fake register transport, multi-device, lock and power-recovery tests | `tests/hw/*` | partial | Parser, PSI, checkpoint, stats, error-period, lifecycle, diagnostics, retry, multi-device, lock, power-recovery and CH347 fake-transport tests run under `make check`, and the TUI model tests under `make check-tui`; `capture_rate.sh`, `check_stream.py`, `scan_compare.sh`, `two_streams`, `reconfig` and `kinfo` cover hardware. ASan/UBSan, valgrind and cppcheck run in CI; TSan is not part of the userspace checks. |
| M7. Packaging and documentation | install layout, header, `.pc`, udev, man page | — | done | `make install DESTDIR=…` stages library, CLI, probe, header, pkg-config, man page and udev rules. The minimal third-party example is `examples/stream.c` with its own Makefile and README. `packaging/build-deb.sh` builds a single-package Linux `.deb` from the same tree; it installs both udev rules and depends on `libusb-1.0-0` when the CH347 backend is built. |
| M8. MVP release | API version 1 in the header | — | done | Userspace-side MVP checklist has run: DVB-T and DVB-T2 lock, a 10-minute 36 Mbit/s DVB-T2 run with 0 CC, one-hour soak, two HATs in one process, PID filter and kernel comparison. Tagged `v1.0.0`; `v1.1.0` adds the CH347 transport and the antenna TUI; `v1.2.0` adds bus recovery, EIT and service names, multi-PLP coverage and stricter CI. |

## Kernel parity (P1–P14)

| Kernel feature | Userspace API | CLI | Test / status | Notes |
|---|---|---|---|---|
| P1. DVB-T monitors | `cxd2880_get_stats()`, `cxd2880_get_dvbt_info()`, `cxd2880_read_signal()`, `cxd2880_read_carrier_offset()` | status, `--stats`, `--json` | partial | Sync, TS lock, mode/guard, TPS/cell ID, carrier offset, SNR, signal percentage, sampling offset, packet errors, spectrum inversion and pre/post BER are present. Side by side on 594 MHz the kernel reported CNR 27.641 dB and RF -45.625 dBm, the userspace library 28.244 dB and -45.500 dBm; both locked and both had zero pre-BER. A noisy-mux comparison is still missing. |
| P2. DVB-T2 monitors | `cxd2880_get_stats()`, `cxd2880_get_dvbt2_info()` | status, `--json` | partial | L1 pre/post, cell/network ID, version, OFDM, data PLPs, active PLP, PLP error, BB header, QAM, code rate, profile, in-band TS rate, L1 change and spectrum inversion are read. On the Rai Mux B it reports 256-QAM 3/4, one data PLP, network_id 12289, L1 post and BB header valid, PLP error 0 and SNR 30.9 dB (kernel CNR 31–33 dB). The mux is single-PLP, so multi-PLP is still unvalidated. |
| P3. RF, signal and LNA | `cxd2880_read_rf_level()`, `cxd2880_read_signal()`, `cxd2880_set_lna_thresholds()`, `cxd2880_reset_lna_thresholds()` | `lna`, `--rf-level`, `--min-rf` | partial | RF level in 0.001 dBm after tune2, SSI percentage and the LNA air-table override/read/reset match the kernel debugfs intent. RF compensation is not exposed; the RSSI gate is a userspace extension. |
| P4. TS output configuration | `cxd2880_ts_config_get/set()` | `tsconfig` | done | Pin current/pull-up/level, clock mode/frequency, byte clock, packet gap, backwards-compatible mode, PWM, interrupt and buffer thresholds are wired. Parallel pin level returns `ENOTTY` over SPI. |
| P5. PID filter parity | `cxd2880_set_pid_filter()`, `cxd2880_clear_pid_filter()`, `cxd2880_get_pid_filter()`, `cxd2880_get_pid_stats()` | `--pid`, `--negative`, `tsconfig` | done | All 16 hardware slots, positive/negative filters, read-back, per-PID counters and a host-side fallback above 16 PIDs (up to 256) are implemented. The >16 path was validated after a forced chip reset: 17 PIDs kept 63 packets, dropped 82,239, and reported per-PID counters. A filter change during a live stream was validated too: the stream did not restart (`ts_starts` stayed 1) and the new four-PID list was read back. Hardware negative filters cannot count drops because the chip drops them before the host sees them. |
| P6. Power management | `cxd2880_sleep()`, `cxd2880_wake()`, close-time sleep | automatic on close | partial | Sleep, wake, re-init and close behaviour are implemented and covered by lifecycle tests. There is no idle timeout and no CLI flag for a delayed sleep. |
| P7. Error counters and statistics | `struct cxd2880_stats`, `cxd2880_get_stats()` | `--stats`, status JSON | partial | Pre/post BER, block errors, PER, packet errors, SNR and offsets are read on demand with per-field validity. DVB-T periods use the ported kernel values; DVB-T2 uses the conservative fallback until the L1-derived periods are ported. No noisy-mux comparison against the kernel driver is recorded. |
| P8. Diagnostics parity | `cxd2880_chip_id()`, `cxd2880_reg_read/write()`, `cxd2880_cpu_command()`, LNA calls, `cxd2880_ts_config_*`, I/Q capture, `cxd2880_recover()`, `struct cxd2880_ts_stats`, `read_status_fast`, library log level | `regs`, `cpucmd`, `lna`, `tsconfig`, `tsraw`, `iqcap`, `reset`, `status --fast`, `--log-level` | done | Chip ID, bounded register read/write, CPU mailbox, LNA, TS config, raw pre-filter TS, TS buffer counters, bounded I/Q capture, a forced chip re-init, a fast status path and a process-wide library log level exist. Kernel debugfs log-level controls are not emulated. |
| P9. Multi-device / multi-HAT | `cxd2880_discover()`, one handle per tuner, `flock()` on open | one process per tuner or several handles in one process | partial | Every bus/CS is discovered and two HATs scanned the band in parallel on rpi251. Two HATs streamed from one process for 10 s, 162k packets each with no overflow or read errors; `tests/test_multidev.c` covers the per-handle state. A second open of the same node fails with `-EBUSY`. The one-hour two-stream run is still missing. |
| P10. Robustness and recovery | negative errno, TS error counters, `cxd2880_cancel()`, SPI retry, forced chip re-init, tuner power recovery | `--stats` counters, SIGINT/SIGTERM, `reset` | partial | Read/info errors are reported and counted; transient SPI transfers are retried with a bounded backoff; tune/read/scan cancellation is host-tested; a chip left in an unknown state is recovered by `reset`; a tuner left off by a failed power-on (`0x2a=0x03`, `0x2b=0x01`) is powered on before a DVB-T tune (host-tested in `test_power`). `cxd2880_recover_bus()` reopens the same spidev or CH347 node after a removal or transport fault, replays the init and preserves the LNA override; a handle is marked faulted on `-ENODEV`, `-EPIPE` or `-EIO` instead of reopening from the hot path. Host tests inject transport errors, partial transfers and timeouts, including repeated open/stream/close cycles. Manual procedures are in `tests/hw/fault-injection.md`. |
| P11. Performance | TS stats, `check_stream.py`, `two_streams` | `--stats` | done | 19.5 and 24.7 Mbit/s DVB-T runs were clean, and the 626 MHz Rai Mux B ran at 36.0 Mbit/s for 10 minutes with 0 CC errors. `spi0.0` sustained it; `spi1.0` (auxiliary SPI) saturates around 27 Mbit/s. A CH347T captured a 546 MHz DVB-T2 mux at 40.21 Mbit/s for 30 minutes at a 60 MHz SPI clock with 0 CC and no buffer overruns. The CLI used 3.51 s CPU and 10.4 MiB RSS for a 30 s stream; two streams in one process used 3.84 s CPU and 10.8 MiB RSS for 10 s. The 24-hour soak is separate. |
| P12. ABI and packaging | public v1 header, `cxd2880.pc`, install rules | — | done | Header, library, CLI, pkg-config, both udev rules and man page install; the example builds against them. Linux installs `libcxd2880.so.1` with soname `libcxd2880.so.1` and a `libcxd2880.so` linker symlink; macOS keeps `libcxd2880.dylib` with a 1.0.0 compatibility version. `packaging/build-deb.sh` builds a Linux `.deb`, adds a `libusb-1.0-0` dependency when the CH347 backend is present, and `docs/abi.md` records the ABI and deprecation policy. The package is still one binary package, not a lib/dev split. |
| P13. CI and hardware-in-the-loop | — | — | partial | `.github/workflows/userspace.yml` is active: build and `make check` on x86_64 and arm64, TUI model checks on Linux, ASan+UBSan and valgrind host checks, cppcheck on `userspace/src`, a Linux `.deb` build with content checks, a staged install that the third-party example links against, and build, `make check` and `make check-tui` on `macos-latest`. There is still no automated lock/capture/multi-HAT job and no 24-hour job; those remain manual, with the streaming helpers and the 24-hour procedure in `tests/hw/`. |
| P14. Parity matrix and release | this document | — | done | The matrix exists and marks non-applicable kernel items (device nodes, kernel ABI) as out of scope. `v1.0.0`, `v1.1.0` and `v1.2.0` are tagged. The open rows are multi-PLP hardware validation (#131) and TV-service integration (#149). |

## Blind scan (B1–B5)

The kernel driver has no blind scanner; this section is a userspace extension,
not a parity requirement.

| Kernel feature | Userspace API | CLI | Test / status | Notes |
|---|---|---|---|---|
| B1. Scanner engine | `struct cxd2880_scan_params`, `cxd2880_scan()` | `scan` with `--band`, `--start`, `--end`, `--step`, `--channels`, `--bw`, `--offset`, `--retries`, `--dwell`, `--max-seconds` | done | Candidate grid, per-candidate tune/poll, sync/TS-lock/SNR/signal/RF/carrier recording, fine offsets and retry policy. A candidate stops at the first system/bandwidth/offset that reports, so a stronger result is not overwritten. Two HATs can split the grid. |
| B2. DVB-T2 PLP discovery | `CXD2880_SCAN_PLP_AUTO/ALL/LIST`, `cxd2880_tnrdmd_dvbt2_mon_data_plps` | `--profile`, `--plp auto\|all\|LIST` | partial | Profile any/base/lite, PLP auto and the L1-post data-PLP list with a per-PLP retune and TS-lock check are implemented. Every PLP in the list is now reported, not just the first one that locks. `tests/test_plp.c` covers discovery (including the split read above 62 PLPs), an empty list, a PLP that fails its TS-lock check and `--plp all` with a fake register transport. Automatic fallback from a failed PLP auto to an explicit list is manual, and no hardware multi-PLP mux has run `tests/hw/scan_plps.sh` yet. |
| B3. Mux identification | PSI parser; `cell_id/onid/tsid/provider/network` result fields | `--identify`, `--identify-ms` | partial | PAT/SDT/NIT are filtered after a lock and fill ONID, TSID, provider and network; `cell_id` comes from TPS or L1 pre. SDT service names and EIT short events are collected into the scan service list, and a mux without a NIT leaves the network empty. |
| B4. Output, resume and cancellation | scan callback, checkpoint helpers | `--json`, `--csv`, `--out`, `--checkpoint`, `--resume`, `--dry-run`, SIGINT | done | Human table, JSON lines and CSV; progress on stderr and results on stdout; atomic checkpoint append and frequency-keyed resume; dry-run grid; SIGINT cancels between candidates. |
| B5. Acceptance | — | — | partial | On rpi251 the UHF sweep found the 10 local muxes in 37 s (42 s with identification), well under the 3-minute target, and two HATs did it in 22 s. JSON output and resume are documented and exercised. The "same muxes as the kernel driver" run is not recorded. Multi-PLP acceptance has synthetic coverage plus `tests/hw/scan_plps.sh`, but the hardware run needs a multi-PLP mux and is not recorded. |

## USB-SPI transport and antenna TUI (v1.1.0)

These are userspace-only additions, not kernel-parity rows.

| Feature | API | CLI / tool | Status | Notes |
|---|---|---|---|---|
| CH347 USB-SPI transport | `cxd2880_discover()`, `cxd2880_open()` with `"ch347"` | `--bus ch347` | done | libusb backend in bulk SPI mode, CS0 and SPI mode 0; built when `libusb-1.0` is present and skipped with a warning otherwise. Linux installs `99-cxd2880-ch347.rules`; macOS uses the same backend. The `ch341` kernel driver is detached automatically before the interface is claimed. At 30 MHz the transport tops out around 28 Mbit/s; at 60 MHz it captured 40.21 Mbit/s with 0 CC. |
| Antenna TUI | library scan, tune and status | `cxd2880-tui` | done | Native C text UI: scans muxes, merges `${XDG_STATE_HOME:-$HOME/.local/state}/cxd2880/muxes.json`, previews the first video service as grayscale ASCII and shows live RF, SNR, signal, lock, BER/PER, carrier offset and TS counters from the same session. Needs `json-c`, `pkg-config` and `ffmpeg`; `make check-tui` runs in CI. |

## Known gaps and blocked items

- **I/Q capture**, `status_fast` and a library log level are implemented; the
  remaining diagnostic gap is kernel debugfs log-level control.
- **DVB-T2 multi-PLP** discovery exists and is covered on the host by
  `tests/test_plp.c` (fake register transport) and `tests/hw/scan_plps.sh`
  (validator for `--plp all`), but it has not been validated on a multi-PLP
  mux: the Rai Mux B at 626 MHz and the 546 MHz CH347 mux are both
  single-PLP. The procedure is in `tests/hw/README.md` and tracked by #131.
  DVB-T2 itself is validated on `rpi244`; `rpi251` has no DVB-T2 signal.
- **24-hour soak** is running on the reference board after the `v1.1.0` tag;
  the procedure is documented in `tests/hw/README.md`. The recorded soaks are
  10 minutes and 1 hour at 24.7 Mbit/s, a 10-minute 36.0 Mbit/s DVB-T2 run
  and a 30-minute 40.21 Mbit/s CH347 run.
- **Kernel-driver comparison** of lock state, SNR, signal and pre-BER on the
  same mux at 594 MHz is recorded; carrier offset and post-BER are not exposed
  by the kernel frontend for this driver.
- **Hardware-in-the-loop** is not automated: the userspace workflow covers the
  Linux host build, checks, sanitizers, `.deb` and staged install, plus the
  macOS build and TUI checks, while lock, capture, multi-HAT and the 24-hour
  soak stay manual via `tests/hw/`.
- **ABI**: the Linux soname is `libcxd2880.so.1`, the `.deb` is built, and the
  versioning and deprecation rules are written down in `docs/abi.md`. The
  package is still one binary package instead of a lib/dev split.
- **Fault injection** is manual; the procedures are in
  `tests/hw/fault-injection.md`.

## Re-running the checks

```sh
make -C userspace
make -C userspace check
make -C userspace check-tui
sudo make -C userspace install DESTDIR=/tmp/cxd2880-stage
make -C userspace/examples \
  PKG_CONFIG_PATH=/tmp/cxd2880-stage/usr/local/lib/pkgconfig

./userspace/packaging/build-deb.sh
dpkg-deb --contents userspace/packaging/dist/*.deb

CXD2880=userspace/cxd2880 userspace/tests/hw/capture_rate.sh spi1.0 602M t 5
```

The hardware scripts and their expected output are documented in
`userspace/tests/hw/README.md`. The multi-PLP row still needs a multi-PLP mux
that is not available on the reference antenna and must not be marked done on
the strength of the single-PLP runs.
