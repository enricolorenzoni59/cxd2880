# Qualification checklist

The hardware checks for a release that changes the driver. CI covers the build,
the package, the DKMS install over a kernel's bundled modules, the host suite
and KUnit; it cannot tune a tuner, so this is the part only a board can answer.

CI decides whether a tag is published, not this list: the package workflow
builds and tests the tagged commit before publishing. The checklist is recorded
per release: run the checks on the candidate commit, attach the evidence to the
release issue, then fill the row in [status](status.md). The boxes no run has
covered yet are tracked in
[issue #40](https://github.com/enricolorenzoni59/cxd2880/issues/40); they are
still open, and they do not hold back the series.

Reference point for a healthy board, from the 2026-11-27 run: Raspberry Pi 4B
Rev 1.5, Debian 13, `6.18.50+rpt-rpi-v8`, package `1.4.1+rebuild.80.g447f505`,
DVB-T and DVB-T2 locked, ten-minute capture at 34.8 Mbit/s with no continuity
error.

Scan the multiplexes the board actually receives. A board installed in Italy
and probed with a London tuning file sits at a -90 dBm noise floor and reports
`frontend doesn't lock`, which looks exactly like a disconnected antenna; it
cost a round of "check the cable" on 2026-11-28. When the board already runs
tvheadend, read the muxes it has locked (`input/dvb/networks/*/muxes/*` under
its configuration directory) and tune those.

## Build and install

- [ ] The `kernel-matrix` workflow is green for the candidate commit: Linux 6.6
  LTS, Linux 6.12 and the Raspberry Pi 5 headers.
- [ ] DKMS install on a clean Raspberry Pi OS, with no in-tree `cxd2880`
  loaded.
- [ ] DKMS install over a kernel whose bundled `cxd2880` is a module — the same
  path the `dkms-bundled` job takes in a container.
- [ ] Upgrade from the previous release and roll back: no stale module left in
  `/lib/modules/*/updates`.
- [ ] `dpkg -r` removes the modules and the DKMS tree; a reboot comes back
  without a trace.

## Hardware

- [ ] Raspberry Pi 4B + TV HAT, stock `dtoverlay=rpi-tv`, SPI0.
- [ ] Two HATs on SPI0 and SPI1, adapters numbered independently.
- [ ] Raspberry Pi 5 (`2712`) if available, build-only otherwise.
- [ ] 32-bit Raspberry Pi OS (`v7l`) if available, build-only otherwise.

## Functional

- [ ] Probe: `/dev/dvb/adapterN` appears, the chip ID matches, `dmesg` has no
  warning.
- [ ] DVB-T lock on a real multiplex.
- [ ] DVB-T2 lock on a real multiplex, including a multi-PLP one if receivable.
- [ ] `dvb-fe-tool -m` reports plausible CNR and BER, and `status` /
  `status_fast` agree with it.
- [ ] Ten-minute capture: expected bitrate, no PCR gap over 200 ms, no
  movement in the driver counters, and continuity errors inside the limit the
  tool reports (100 per capture, see [pass criteria](#pass-criteria)).
- [ ] Every debugfs file readable as root; a `regs` read does not disturb
  streaming; no WARN or oops.

## Soak and lifecycle

- [ ] 24–48 h of continuous streaming on one multiplex: no oops or WARN, flat
  TS error counters, stable module memory.
- [ ] Unload and reload the modules while streaming; open and close the
  frontend twice.
- [ ] Kernel upgrade with DKMS autoinstall, reboot, retune without manual
  steps.

## Evidence

Attach to the release issue:

```console
$ dkms status -m cxd2880-kmod
$ modinfo -F cxd2880_kmod_git cxd2880
$ uname -r
$ dvb-fe-tool -m -d 0
$ cat /sys/kernel/debug/cxd2880/spi0.0/status
$ cat /sys/kernel/debug/cxd2880_spi/spi0.0/ts
$ dmesg | grep -iE 'cxd2880|dvb|spi'
```

plus the soak summary (duration, multiplex, continuity errors, memory) and the
row for the README and [status](status.md).

## Pass criteria

- probe, DVB-T and DVB-T2 lock;
- ten-minute capture with the driver counters still, no transport, sync or
  malformed-packet errors, no PCR gap over 200 ms, and no more than 100
  continuity errors;
- 24 h soak with the same rule and no kernel warning;
- a clean upgrade and rollback;
- two HATs working independently, since that is the feature the fork adds.

## Collect a qualification report on a TV HAT

Install the candidate and load its modules using the normal procedure in
[the install guide](install.md). Reserve the tuner for this run and use local
DVBv5 channel definitions. The tool resolves the DVB adapter through sysfs
using the physical SPI name, checks that the tuner has no active feeds before
starting, and confirms both loaded module versions match the version in the
supplied package. The report's SHA-256 identifies the supplied package file.

The board needs Python 3, `dpkg-deb` (from `dpkg`), `dvbv5-zap` (from
`dvb-tools`), mounted debugfs and access to the DVB devices, debugfs status and
TS files, and `/dev/kmsg`. The latter two normally require root.

Run a ten-minute full-multiplex capture on each named channel:

```sh
sudo python3 tools/qualify_tv_hat.py \
  --deb dist/cxd2880-kmod-dkms_1.4.1+rebuild.117.g7179ddc_all.deb \
  --spi spi1.0 --channels /path/to/local-dvbv5.conf \
  --channel 'Local DVB-T service' --channel 'Local DVB-T2 service' \
  > qualification-smoke.json
```

For a 24-hour full-multiplex soak, use the same command with `--mode soak` and
exactly one `--channel`. `--seconds` overrides the duration for a shorter trial.
The duration starts when the first TS bytes arrive. For two HATs, run the tool
once per physical SPI device with the relevant local channels, and retain both
reports.

The JSON report records the Debian version, source revision from the version,
package SHA-256, module versions, running kernel, adapter, chip ID, sampled lock
and final frontend status, bitrate, TS continuity and PCR anomaly totals,
start/end driver counters and their deltas, and new kernel warnings. Bitrate
uses host monotonic time during capture. PCR gaps greater than 200 ms and
signalled discontinuities are reported separately. Matching duplicate packets
are counted separately from continuity errors. MPEG-TS data is streamed to the
analyser and discarded.

A completed capture needs sampled TS lock, an advancing driver packet counter,
PCR samples, and no new kernel warnings. The stream side fails on transport,
sync or malformed-packet errors and on a PCR gap over 200 ms; signalled
discontinuities are reported and never fail a capture, because the multiplex
announces the jump, and continuity errors fail only past
`CONTINUITY_ERROR_LIMIT` (100 per capture). What proves a packet loss on our
side still fails on its own: any increase in the TS error counters
(`clear_err`, `info_err`, `read_err`, `overflow`, `underflow`), in the demod
packet errors, or a capture with no packets. A stalled or prematurely closed
stream fails.
Kernel warnings are system-wide, so inspect the recorded messages on a shared
board. Check the measured bitrate and delivery system against the expected
values for each multiplex before using the report as release evidence. Attach
the JSON alongside the install, upgrade and rollback evidence above.
