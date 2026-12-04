# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog][keepachangelog]. Kernel packages are tagged
`v1.4.1-rebuild.N` on top of Sony's 1.4.1 driver; userspace releases are
tagged `v1.x.0`.

## [v1.2.0] - 2026-12-04

### Added

- `cxd2880_recover_bus()` reopens the same spidev or CH347 node at the same
  speed after a removal or transport fault, replays the tuner init, clears
  cancellation and preserves the LNA override. `cxd2880_read_ts()` now marks a
  handle faulted on `-ENODEV`, `-EPIPE` or `-EIO` without reopening the bus
  from the hot path. Host tests inject those errors, partial transfers and
  timeouts, including 1000 repeated read/close and failed-open cycles.
- Scan identification now parses SDT service names and EIT short events.
  `struct cxd2880_scan_service`, `cxd2880_scan_service_count()` and
  `cxd2880_scan_get_services()` expose them additively, and `scan` prints the
  service list in the table, JSON and CSV output.
- Host coverage for DVB-T2 multi-PLP discovery and per-PLP validation with a
  fake register transport (`userspace/tests/test_plp.c`), and
  `userspace/tests/hw/scan_plps.sh` to check a `--plp all` run against a list
  of expected data PLP ids. The hardware check still needs a multi-PLP mux.
- CI adds TUI model checks on Linux, valgrind leak checks, cppcheck on
  `userspace/src`, `test_discover` for transport selection, and a macOS build,
  check and TUI run.

### Fixed

- `cxd2880 scan --plp all` and `--plp LIST` retune and report every data PLP
  instead of stopping at the first one that reaches TS lock.
- The tuner power workaround now reads SYS `0x2b` and forces the rail only for
  the stuck `0x2a=0x03, 0x2b=0x01` state. The normal powered-off
  `0x2a=0x03, 0x2b=0x00` state keeps the core power-on sequence.
- A reused I/Q capture debugfs descriptor restarts at offset 0 after a new
  capture is published.
- `cxd2880_scanout_json()` checks its result pointer before reading it.
- The DVB-T2 sampling-offset zero-denominator test now uses a bank-aware fake
  transport, so it exercises the guard instead of exiting early.

## [v1.4.1-rebuild.7] - 2026-12-02

### Added

- The transport stream counters are in sysfs, in `cxd2880_ts/` on the SPI
  device: `feed_count`, `pkts`, `starts`, `clear_err`, `info_err`, `read_err`,
  `overflow`, `underflow`, `max_backlog`. Same shape as `cxd2880/`, no debugfs
  mount needed.

### Changed

- `set_frontend` yields the frontend thread during the AGC settling sleep, and
  a retune queued while a tune runs keeps the parameters it was asked for.
- Sampling offsets use the kernel's signed division.

### Fixed

- The SPI driver stops decoding the TS buffer status after a failed read.
- The sysfs snapshot publishes its own sequence on a tune transition.

### Fixed

- The v1.4.1-rebuild.4 notes, `docs/status.md` and `docs/troubleshooting.md`
  said every status read answers at once during a tune. Only the debugfs
  `status` and `status_fast` files do. Frontend ioctls (`FE_READ_STATUS`,
  `FE_GET_PROPERTY`, the legacy signal/SNR/UCB reads) still wait for the tune
  in dvb-core: its frontend thread holds `fepriv->sem` across
  `set_frontend`, and every frontend ioctl takes that semaphore first, so
  `FE_READ_STATUS` still waits about a second during a CXD2880 tune. The
  driver's guards on those ops stay as defensive code.

## [v1.4.1-rebuild.6] - 2026-12-01

### Added

- `status` reports the SFN echo spread and the DVB-T2 L1-pre signalling
  fields next to the echo delay, so a single-frequency network can be read
  without a second tool.

## [v1.4.1-rebuild.5] - 2026-11-30

### Added

- The polled status is readable from sysfs as one value per file under
  `cxd2880/` on the SPI device: `state`, `delivery_system`, `frequency_khz`,
  `bandwidth_khz`, the sync and lock fields, RF level, SNR, the offsets, the
  BER/PER counters and `packet_errors`, plus `status_version`, `snapshot_seq`
  and `tuning`. The files are `0444`, so a consumer that is not root reads
  them without a debugfs bind mount. They answer from a snapshot the status
  path refreshes at most every 200 ms, never from an SPI read of their own.
  See `docs/sysfs.md`.
- `tools/qualify_tv_hat.py`: runs the qualification smoke test or a 24-hour
  soak against an installed package and writes a JSON report with the package
  SHA-256, the loaded module versions, bitrate, TS continuity, PCR anomalies
  and the driver counters before and after. See `docs/qualification.md`.

## [v1.4.1-rebuild.4] - 2026-11-30

### Added

- `tune_log` parameter of `cxd2880` (default off, writable at runtime through
  `/sys/module/cxd2880/parameters/tune_log`): prints the per-tune, per-lock
  and status-race messages at info level. Raspberry Pi OS builds its kernel
  without `CONFIG_DYNAMIC_DEBUG`, so this is the only way to see them there.

### Changed

- The per-tune `sys:`/`tune result` lines and the per-lock notes of the BER
  period setup are debug messages on the SPI device unless `tune_log` is set:
  they no longer fill the kernel ring buffer while Tvheadend scans. A failed
  tune is still an error, with the delivery system, frequency and bandwidth.

### Fixed

- A status read that falls between Tvheadend's `DTV_DELIVERY_SYSTEM` and the
  `DTV_TUNE` that follows reports no lock instead of failing with `-EINVAL`
  and logging `cxd2880_read_status: failed. sys = N`. A sync state read that
  fails for any other reason is still an error, now with its return code.
- The debugfs `status` and `status_fast` files no longer wait for a tune. A
  tune holds the SPI lock for about a second (the AGC settling time), and
  they queued behind it. During a tune they now answer at once with a
  snapshot of the parameters being tuned and `tuning=1`. Outside a tune
  nothing changes. (Corrected: these notes first said `FE_READ_STATUS`, the
  DVBv5 statistics and the legacy reads answer at once too. They do not:
  dvb-core holds `fepriv->sem` across `set_frontend` and every frontend
  ioctl takes it first, so they still wait for the tune in dvb-core. The
  driver's guards on those ops are defensive.)

## [v1.4.1-rebuild.3] - 2026-11-29

### Fixed

- `/dev/dvb/adapterN` follows the HAT instead of probe order: each SPI device
  asks the DVB core for a specific number, from `sony,dvb-adapter-nr` in the
  `tv-hat-spiN` overlays and from the SPI bus number otherwise, so two HATs no
  longer swap adapters after a reload. `adapter_nr=` on the module command
  line still wins and brings back the old order;
  `dmesg | grep 'adapter number requested'` says what was asked for.

## [v1.4.1-rebuild.2] - 2026-11-28

### Added

- The debugfs `status` snapshot reports the strongest detected echo for DVB-T
  and DVB-T2: `echo_present`, `echo_delay_samples` (signed, in elementary
  periods of 7/64 us at 8 MHz) and `echo_level_raw`. The registers are read only
  with a TS lock, the three keys are left out of `status_fast`, and they read
  `na` while the demodulator is not locked.

## [v1.4.1-rebuild.1] - 2026-11-28

### Added

- Out-of-tree build of both modules for kernels from 6.6, with a `modinfo`
  build stamp and a vermagic check before install.
- Source-only DKMS package (`cxd2880-kmod-dkms`) that replaces the kernel's
  bundled modules, including the equal-version conflict on DKMS 3.0.
- Per-attach driver state, so several TV HATs can be driven by the same
  modules, and the SPI clock read from the device tree.
- Debugfs interface: `chip_id`, `status`, `status_fast`, `regs` (reads and
  writes), `lna_thrs`, `iqcap`, `cpucmd`, and `cxd2880_spi/<device>/{ts,tsraw}`
  for the transport stream. See `docs/debugfs.md`.
- Host test suite for the register, SPI, integration and monitor layers under
  ASan, UBSan and TSan, with a per-file line coverage gate and dedicated tests
  for every inline helper.
- KUnit monitor tests under KASAN and KCSAN, plus the documented kernel config
  fragments and the `regs` stress script.
- CI building with `W=1` and `sparse`, packaging and installing over the
  kernel's bundled modules, `lintian`, `shellcheck`, and the coverage table
  posted on pull requests.
- The DVBv5 counters are refreshed from `get_frontend()`, so a client that only
  polls `FE_GET_PROPERTY` sees live values instead of the ones cached when the
  frontend was tuned.

### Changed

- The DVB-T/T2 monitoring decoders no longer shift signed 24-bit values or
  divide by a zero nominal rate.

### Fixed

- The BER period arithmetic validates the decoded TPS/L1 values against its
  tables and falls back to a conservative polling interval when they do not
  fit or when a rate is zero.
- `regs` reads belong to the open file: the length cannot change between the
  validation, the read and the dump, and the buffer is fixed.
- `iqcap` publishes a new result at the start of the file and stores a sample
  only after a successful SPI read.
- The carrier offset keeps its sign for negative raw values: the bandwidth is an
  enum, so the scaling promoted the offset to unsigned and wrapped, reporting
  about -17.7 MHz instead of +35 kHz.
- The transport-stream reader retries an SPI error instead of returning from its
  thread, which could leave an already reaped task behind a later
  `kthread_stop()` and stopped the stream for good; each SPI command now holds
  the lock shared with the frontend.
- The demux offers 256 filters, not the 32 slots of the chip's PID table, so a
  scan of a multiplex with many services no longer fails with `EMFILE` and
  leaves the PMTs past the 32nd unread.

[keepachangelog]: https://keepachangelog.com/en/1.1.0/
