# Status

What `main` does, what is experimental, and what is not there. The date and the
commit of the last hardware test are at the bottom; everything above is what the
code contains, not what was measured.

## Features

| Feature | Status | Notes |
|---|---|---|
| DVB-T reception | works | Sony's tuner and demodulator, unchanged |
| DVB-T2 reception | works | one PLP at a time, the one the frontend tunes |
| Multi-PLP streams | not verified | the API selects the active PLP; no test on `main` covers a multi-PLP mux |
| SFN echo diagnostics | works | `status` reports the strongest echo for DVB-T and DVB-T2, DVB-T path spread and DVB-T2 L1-pre cell, network, system and TX-ID availability. Individual transmitter identity is unavailable |
| DVBv5 statistics refresh | works | `get_frontend()` refreshes the counters, so clients that only poll `FE_GET_PROPERTY` see live values |
| Status reads during a tune | works | the frontend thread releases its semaphore between the two tune phases. `FE_READ_STATUS` reports no lock, `FE_GET_PROPERTY` reports statistics unavailable, and debugfs reports `tuning=1` during the ~1 s AGC settling |
| `tune_log` module parameter | works | per-tune, per-lock and status-race messages at info level on demand, off by default |
| Per-attach state, several HATs | works | one driver instance per SPI device |
| SPI clock from the device tree | works | `spi-max-frequency`, clamped to what the controller allows |
| Out-of-tree build, kernel 6.6+ | works | needs `linux/int_log.h` |
| DKMS package | works | source-only, replaces the kernel's bundled modules, including the DKMS 3.0 equal-version conflict |
| `chip_id`, `regs` (`r`/`w`), `status`, `status_fast` | works | documented in [debugfs](debugfs.md) |
| `cxd2880/` sysfs group | works | read-only snapshot of the polled status, at most one refresh every 200 ms; documented in [sysfs](sysfs.md) |
| `cxd2880_ts/` sysfs group | works | nine transport-stream counters, read from the adapter; documented in [sysfs](sysfs.md) |
| `lna_thrs` | measured | one pair for all 24 segments; changes the reported RF level but not lock, SNR or BER in a wired sweep from -10 to -82 dBm. Values are 5-bit (31 is the maximum) |
| `iqcap`, `cpucmd`, `ts`, `tsraw` | experimental | they touch undocumented registers and the TS path; the formats are stable, the meaning of the data is not fully known |

`works` means the code is in `main` and the CI builds, packages and tests it;
it does **not** mean it was measured on a board for this history.

## Example output

Module and package, on a board after a DKMS install:

```console
$ dkms status -m cxd2880-kmod
cxd2880-kmod/1.4.1+rebuild.0, 6.18.50+rpt-rpi-v8, aarch64: installed

$ modinfo -F cxd2880_kmod_git cxd2880
1.4.1+rebuild.0
```

Frontend, on a live multiplex (numbers depend on the multiplex):

```console
$ dvb-fe-tool -m -d 0
Lock   (0x1f) Signal= -42.00dBm C/N= 33.50dB UCB= 0 postBER= 0 preBER= 0
```

Debugfs, one directory per attached HAT:

```console
$ ls /sys/kernel/debug/cxd2880/spi0.0/
chip_id  cpucmd  iqcap  lna_thrs  regs  status  status_fast

$ cat /sys/kernel/debug/cxd2880/spi0.0/status
state=3
sys=1
freq_khz=529833
bw_mhz=8
cpu_status=0
rf_level_mdbm=-410
sync_state=1
ts_lock=1
...
```

The transport-stream counters live in the adapter's own directory:

```console
$ cat /sys/kernel/debug/cxd2880_spi/spi0.0/ts
feed_count=2
starts=1
pkts=918273
clear_err=0
info_err=0
read_err=0
overflow=0
underflow=0
max_backlog=114
```

## Last hardware verification

| Date | Commit | Hardware | Kernel | Package | Result |
|---|---|---|---|---|---|
| 2026-11-24 | `49546c4` (previous history) | Raspberry Pi 4B + TV HAT | Raspberry Pi OS, `6.18.50+rpt-rpi-v8` | `1.4.1+azc.34.g49546c4` (withdrawn) | DKMS installed, frontend locked at 529.833 MHz |
| 2026-11-27 | `447f505` | Raspberry Pi 4B Rev 1.5 + TV HAT | Debian 13, `6.18.50+rpt-rpi-v8` | `1.4.1+rebuild.80.g447f505` | DVB-T (490 MHz) and DVB-T2 (545.833 MHz) locked; ten-minute capture 34.8 Mbit/s, 0 continuity errors, 0 PCR gaps; upgrade from `1.4.1+azc.35`, rollback to `1.4.1+rebuild.0` and `dpkg -r` all clean |
| 2026-11-28 | `54d4b73` | Raspberry Pi 4B Rev 1.2 + TV HAT (rpi244) | Debian 13, `6.12.62+rpt-rpi-v8` | `1.4.1+rebuild.104.ge0a1df3` | Echo fields in `status`: DVB-T 674 MHz gives 609 then 611 samples (66.6 µs), DVB-T2 626 MHz gives -1656 (-181.1 µs), `na` without lock, absent from `status_fast`, stream uninterrupted |
| 2026-11-29 | `b300e07` | Raspberry Pi 4B + TV HAT (rpi4-azc) and two boards with two HATs (rpi251, rpi244) | Debian 13, `6.12.62+rpt-rpi-v8`; Raspberry Pi OS, `6.18.50+rpt-rpi-v8` | `1.4.1+rebuild.107.gb300e07` | Adapter numbers: the SPI bus fallback over three reloads on rpi4-azc, the overlay property applied at runtime there (adapter 7, then back to 0), and three reloads on each dual-HAT board with `adapter0 = spi0.0` and `adapter1 = spi1.0` every time |
| 2026-11-30 | `7179ddc` | Raspberry Pi 4B Rev 1.5 + two TV HATs (rpi251), plus rpi244 and rpi4-azc | Raspberry Pi OS, `6.12.62+rpt-rpi-v8` and `6.18.50+rpt-rpi-v8` | `1.4.1+rebuild.117.g7179ddc` | Status reads no longer wait for a tune: `status_fast` shows `tuning=1` with the parameters being tuned (`state=2`, `sys=1`, `freq_khz=514000`, `bw_mhz=8`) and the normal fields right after; `tune_log=1` printed the 20 lines of the 10 tunes in ten minutes and nothing with the switch off; the run on the branch before the release had no ~1 s Tvheadend stalls. Installed on all three boards, containers up |
| 2026-11-30 | `330644a` | Raspberry Pi 4B Rev 1.5 + two TV HATs (rpi251) and Raspberry Pi 4B Rev 1.2 (rpi244) | Debian 13 / Raspberry Pi OS, `6.12.62+rpt-rpi-v8` | `1.4.1+rebuild.140.g330644a` | `cxd2880/` sysfs group with 22 files on both boards: DVB-T at 602 MHz and DVB-T2 at 626 MHz locked, `state=2`, `ts_lock=1`, `bandwidth_khz=8000`, `delivery_system` 3 and 16, readable as uid 1000 without a debugfs mount; containers back up |
| 2026-12-02 | `ec92bed` | Raspberry Pi 4B Rev 1.5 + two TV HATs (rpi251), rpi244 and rpi4-azc | Raspberry Pi OS, `6.12.62+rpt-rpi-v8` | `1.4.1+rebuild.163.gec92bed` | `cxd2880_ts/` with nine counters on both SPI devices of rpi251 and rpi244; ten-minute DVB-T 602 MHz capture on rpi251: 7.78 M packets at 19.5 Mbit/s, 0 continuity errors, 0 PCR gaps over 200 ms, 3 signalled discontinuities (informational), no driver counter movement, 121 of 121 lock samples; DVB-T2 634 MHz locked on rpi244 and the containers back up; deployed to all three boards. The 24 h soak was interrupted after 1 h 42 min by a concurrent userspace PoC that unbound spi0.0 from the driver, and is to be rerun on an idle board |

The 2026-11-27 run covered the build and install path, both delivery systems,
a ten-minute capture and the debugfs files, with `status` and `status_fast`
agreeing with `dvb-fe-tool`. Still open, as listed in
[qualification](qualification.md) and tracked in issue #40: the 24-hour soak
(the 2026-12-02 attempt was interrupted after 1 h 42 min and is to be rerun), a
multi-PLP multiplex (none receivable here), a DKMS install on a clean Raspberry
Pi OS, and a kernel upgrade with DKMS autoinstall and reboot.

`main` is otherwise validated in CI: the build, the package, the DKMS install
over the bundled modules, the host tests and KUnit. Each release records the
build that was verified on a board, as described in
[releases](releases.md).
