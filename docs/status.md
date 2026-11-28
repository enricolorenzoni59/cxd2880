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
| SFN echo diagnostics | works | `status` reports the strongest echo delay and its raw level for DVB-T and DVB-T2; the transmitter identity is not exposed |
| DVBv5 statistics refresh | works | `get_frontend()` refreshes the counters, so clients that only poll `FE_GET_PROPERTY` see live values |
| Per-attach state, several HATs | works | one driver instance per SPI device |
| SPI clock from the device tree | works | `spi-max-frequency`, clamped to what the controller allows |
| Out-of-tree build, kernel 6.6+ | works | needs `linux/int_log.h` |
| DKMS package | works | source-only, replaces the kernel's bundled modules, including the DKMS 3.0 equal-version conflict |
| `chip_id`, `regs` (`r`/`w`), `status`, `status_fast` | works | documented in [debugfs](debugfs.md) |
| `lna_thrs` | experimental | one threshold pair for all 24 segments; nothing measured behind the values |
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

The 2026-11-27 run covered the build and install path, both delivery systems,
a ten-minute capture and the debugfs files, with `status` and `status_fast`
agreeing with `dvb-fe-tool`. Still open before the first tag, as listed in
[qualification](qualification.md) and tracked in issue #40: the 24-hour soak,
the second HAT on SPI1 and a multi-PLP multiplex.

`main` is otherwise validated in CI: the build, the package, the DKMS install
over the bundled modules, the host tests and KUnit. The first
`v1.4.1-rebuild.N` release has to record its own row here before it is tagged,
as described in [releases](releases.md).
