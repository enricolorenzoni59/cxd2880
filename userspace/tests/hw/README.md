# Hardware validation scripts

Repeatable checks for a CXD2880 on a real spidev bus. Nothing here runs as
part of `make check` except the host-side unit test for `check_stream.py`; the
scripts below need a tuner and an aerial.

| File | Purpose |
|---|---|
| `check_stream.py` | validate an MPEG-TS on stdin and print a JSON summary |
| `capture_rate.sh` | capture N seconds from one tuner and validate the TS |
| `scan_compare.sh` | compare a scan against a reference frequency list |
| `scan_plps.sh` | scan one DVB-T2 mux with `--plp all` and check every data PLP id |
| `scan_plps.py` | validator behind `scan_plps.sh`, also usable on saved JSON |
| `test_scan_plps.py` | synthetic tests for the PLP validator, no hardware |
| `two_streams.c` | stream two tuners from one process |
| `reconfig.c` | change the PID filter during a live stream |
| `kinfo.c` | print a kernel DVB frontend status for the comparison run |
| `tscheck.c` | fast MPEG-TS continuity validator for long soaks |
| `test_check_stream.py` | synthetic-packet unit tests, no hardware |

`check_stream.py` and `scan_compare.sh` need Python 3. The shell scripts need
bash. The demo CLI must be built and either installed or given through
`CXD2880=/path/to/cxd2880`.

## Permissions

The process needs read and write access to `/dev/spidevB.C`. Preferred setup:

```sh
sudo make -C userspace install UDEVDIR=/etc/udev/rules.d
sudo usermod -aG spi "$USER"
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=spidev
```

Log out and back in for the group change. Check the result:

```sh
ls -l /dev/spidev1.0
# crw-rw---- 1 root spi ... /dev/spidev1.0
```

Running as root works for a one-off test but is not needed with the udev rule.
If the node does not exist at all, spidev is not bound; see below.

## Freeing a tuner from the kernel driver

spidev and the kernel `cxd2880` driver cannot own the same SPI device. With the
DKMS package loaded, the node is absent and `cxd2880 list` cannot see it. Hand
one tuner to spidev:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/unbind
echo spidev | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind
```

Give it back when finished:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
echo | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/bind
```

Use the same sequence with `spi1.1` for the second tuner on a two-HAT board.
A device-tree overlay that describes the HAT as spidev is the permanent
version. Do not load the kernel driver for a tuner that userspace owns.

Confirm the chip before capturing:

```sh
cxd2880 --probe --bus spi1.0
# /dev/spidev1.0 chip=0x6a
```

## check_stream.py

Reads MPEG-TS from stdin, validates every 188-byte packet independently of how
the pipe splits its reads, and writes one compact JSON line to stdout. Status
lines from the CLI stay on stderr.

```sh
cxd2880 --quiet --bus spi1.0 --freq 602M --system t --seconds 5 \
  | python3 check_stream.py
```

Fields:

| Field | Meaning |
|---|---|
| `packets` | whole 188-byte packets consumed |
| `bytes` | bytes in those packets |
| `pid_count` | distinct PIDs seen |
| `bitrate_mbps` | `bytes * 8 / elapsed`, measured while reading stdin |
| `elapsed_s` | wall time from the first read to EOF |
| `sync_errors` | packets whose first byte was not `0x47` (one per resync) |
| `cc_errors` | per-PID continuity-counter jumps |
| `trailing_bytes` | bytes left over after the last whole packet |
| `ok` | no sync/CC errors and at least one packet |

The continuity counter is not required to advance on packets without a
payload, and a repeated counter on a payload packet is accepted as a duplicate.
An adaptation-field discontinuity indicator resets the expectation.

Exit codes: `0` clean, `1` sync or continuity errors, `2` no packets, a read
error or bad arguments. A capture that ends on a packet boundary with no errors
returns `0`; `trailing_bytes` is informational and does not by itself fail the
check.

`capture_rate.sh` forwards this exit code, so a shell can use the command
directly:

```sh
if ! ./capture_rate.sh spi1.0 602M t 5; then
  echo "stream check failed" >&2
fi
```

## capture_rate.sh

```sh
./capture_rate.sh BUS FREQUENCY SYSTEM SECONDS
./capture_rate.sh spi1.0 602M t 5
./capture_rate.sh spi1.1 610M auto 5
```

It runs `cxd2880 --quiet --bus BUS --freq FREQUENCY --system SYSTEM
--seconds SECONDS`, pipes the stream through `check_stream.py` and prints only
the JSON summary. `--quiet` suppresses the CLI's status lines; the CLI's error
messages still go to stderr.

Environment: `CXD2880` (CLI path), `CHECK_STREAM` (validator path), `PYTHON`
(interpreter). With `set -o pipefail`, a CLI failure is returned even when the
validator saw a short or empty stream.

Expected output on `rpi251` with the DVB-T mux at 602 MHz for five seconds:

```json
{"packets":64820,"bytes":12186160,"pid_count":12,"bitrate_mbps":19.5,"elapsed_s":5.0,"sync_errors":0,"cc_errors":0,"trailing_bytes":0,"ok":true}
```

Packet and PID counts depend on the mux; the important part is
`"sync_errors":0,"cc_errors":0,"ok":true` and a bitrate close to the mux rate.
A DVB-T2 mux is typically higher; record the value and compare runs on the same
multiplex, not across multiplexes.

## scan_compare.sh

Runs `cxd2880 scan --json` with the options you pass and compares the
TS-locked frequencies with a reference file:

```sh
./scan_compare.sh expected.txt --bus spi1.0 --channels 35-38 \
  --system auto --t2-first --bw 8M --dwell 2500 --identify \
  --require-ts-lock
```

Reference format: one frequency per line, optionally followed by a provider.
Blank lines and `#` comments are ignored. Frequencies accept `602M`, `602MHz`,
`602000000`, or a bare `602` (treated as MHz).

```
# rpi251, UHF channels 35-38
594M
602M Rai
610M Mediaset
```

Comparison is exact on frequency in Hz, because the scanner reports the grid
centre. A provider is compared case-insensitively and only when it is present
in the reference and a scan result matched that frequency. Missing, extra and
provider-mismatch cases all fail.

Output is one compact JSON line:

```json
{"ok":true,"scan_results":4,"locked_results":3,"reference":3,"matched":3,"missing_hz":[],"extra_hz":[],"provider_mismatches":[],"muxes":[{"frequency_hz":594000000,"provider":"","cell_id":8152},{"frequency_hz":602000000,"provider":"Rai","cell_id":8152},{"frequency_hz":610000000,"provider":"Mediaset","cell_id":8153}]}
```

`cell_id` comes from the TPS/L1 pre-signalling and is `-1` when it was not read.
By default only results with `ts_lock` set are compared, so a scan without
`--require-ts-lock` still works. Set `SCAN_COMPARE_ALL=1` to include unlocked
candidates, for example when comparing the raw grid rather than the muxes.

Exit codes: `0` match, `1` missing/extra frequency or provider mismatch, `2`
usage, scan or reference-file error.

## scan_plps.sh

Run a single DVB-T2 frequency with `--plp all` and check that every data PLP
in the L1-post list reached TS lock and was reported:

```sh
./scan_plps.sh BUS FREQUENCY PLP [PLP ...] [-- scan options...]
./scan_plps.sh spi1.0 626M 0
CXD2880=userspace/cxd2880 ./scan_plps.sh spi1.0 626M 0 1 2 \
  -- --dwell 3000 --identify
```

The script always adds `--system t2 --plp all --json --require-ts-lock`,
pins the scan to the one frequency and passes the remaining arguments through
to `cxd2880 scan`. It then feeds the JSON to `scan_plps.py`, which compares
the `plp` values of the locked results with the expected ids. Missing, extra
and duplicate PLPs fail. Output is one compact JSON line:

```json
{"ok":true,"expected":[0,1,2],"found":[0,1,2],"missing":[],"extra":[],"duplicates":[],"scan_results":3,"locked_results":3,"locked_plps":[0,1,2]}
```

Exit codes: `0` match, `1` missing/extra/duplicate PLP, `2` usage, scan or
validator error. `scan_plps.py PLP[,PLP...] JSON_FILE` can also be used on a
saved `--json` run.

This check needs a real multi-PLP mux. The Rai Mux B at 626 MHz used for the
other DVB-T2 runs is single-PLP, so only its one data PLP can be expected.
The discovery code and the per-PLP walk are covered without a tuner by
`tests/test_plp.c` (fake register transport: multiple PLPs, the empty list,
a PLP that fails its TS-lock check, and `--plp all` reporting all PLPs) and
`tests/hw/test_scan_plps.py`. That is synthetic coverage, not a hardware
acceptance run: no multi-PLP mux has been available to run this script.

## Streaming helpers

`make -C userspace hw-tools` builds `two_streams`, `reconfig` and `tscheck` in
`userspace/build/`; on Linux it also builds `kinfo` (it needs the DVB UAPI
headers). They link against the local library, so run them with
`LD_LIBRARY_PATH=userspace`.

`two_streams` needs two free spidev nodes (unbind the kernel driver from both).
Each thread opens its own handle, tunes the same mux and reads until the
deadline:

```sh
sudo sh -c 'echo spi0.0 > /sys/bus/spi/drivers/cxd2880/unbind'
sudo sh -c 'echo spidev > /sys/bus/spi/devices/spi0.0/driver_override'
sudo sh -c 'echo spidev > /sys/bus/spi/devices/spi1.0/driver_override'
sudo sh -c 'echo spi0.0 > /sys/bus/spi/drivers/spidev/bind'
sudo sh -c 'echo spi1.0 > /sys/bus/spi/drivers/spidev/bind'
LD_LIBRARY_PATH=userspace userspace/build/two_streams \
  /dev/spidev0.0 /dev/spidev1.0 594M t 10
# /dev/spidev0.0: ret=0 packets=162386 overflow=0 read_errors=0
# /dev/spidev1.0: ret=0 packets=162384 overflow=0 read_errors=0
# ok: two streams
```

`reconfig` changes the PID filter after two seconds and keeps reading:

```sh
LD_LIBRARY_PATH=userspace userspace/build/reconfig /dev/spidev1.0 594M t
# before=18 after=25 starts=1->1 count=4 pids=0,17,257,258
# ok: reconfigure while streaming
```

`kinfo` tunes a kernel adapter and prints one JSON line, for the
userspace-vs-kernel run on the same mux from the second HAT:

```sh
userspace/build/kinfo /dev/dvb/adapter0/frontend0 594M t
# {"source":"kernel",...,"lock":1,"cnr_mdb":27641,"strength_rel":-45625,...}
```

## Tuner power state

If a tuner has a good chip ID and RF level but never locks, check the power
registers before assuming a hardware fault:

```sh
cxd2880 regs --bus spi1.0 --target sys --bank 0 --addr 0x2a --len 2
```

`00 01` means on. `03 01` means the power-on sequence stopped after requesting
power: the tuner is still off while `0x2b` says on. The library recovers this
automatically before a DVB-T tune by writing `0x2a=0x00`; a subsequent
`cxd2880 status` or stream locks again. If the tuner still does not lock and
0x2a is 0, treat it as an RF/hardware problem (reseat/power cycle).

## DVB-T2

DVB-T2 is the same tune path with `--system t2`; no extra option is needed.
The Rai Mux B is on UHF channel 40 (626 MHz) from Monte Venda and is a
single-PLP mux:

```sh
# status and identification
LD_LIBRARY_PATH=userspace userspace/cxd2880 status --bus spi0.0 \
  --freq 626M --system t2 --json
LD_LIBRARY_PATH=userspace userspace/cxd2880 scan --bus spi0.0 --channels 40 \
  --system t2 --identify --json

# 10-minute full-mux capture, validated on the fly
LD_LIBRARY_PATH=userspace sudo chrt -f 10 userspace/cxd2880 --bus spi0.0 \
  --freq 626M --system t2 --seconds 600 2>/tmp/t2.log | \
  sudo chrt -f 10 userspace/build/tscheck
```

On rpi244 this gave 14,364,994 packets / 2,700,618,872 bytes in 10 minutes
(36.0 Mbit/s), `overflow=0`, `underflow=0`, and `sync=0 cc=0`. The full mux
only fits on `spi0.0`; `spi1.0` saturates around 27 Mbit/s. For a few PIDs use
the hardware filter, which also works on `spi1.0`:

```sh
LD_LIBRARY_PATH=userspace userspace/cxd2880 --bus spi1.0 --freq 626M \
  --system t2 --seconds 15 --pid 0 --pid 0x11 --pid 0x1000
```

The mux has one data PLP, so `scan_plps.sh spi0.0 626M 0` exercises the
single-PLP path only; it cannot validate `--plp all`. DVB-T2 SNR is read after
the sync state settles; `status` retries for up to one second.

## Multi-PLP validation

Tracks [#131](https://github.com/enricolorenzoni59/cxd2880/issues/131). The
reference muxes at 626 MHz (Rai Mux B) and 546 MHz (CH347) are single-PLP, so
`--plp all` still needs a real multi-PLP DVB-T2 mux. Do not mark the B2/B5 rows
done from a single-PLP run.

Prerequisites:

- a DVB-T2 mux with at least two data PLPs, and an independent receiver that
  lists them (a TV, or `dvb-fe-tool`/`femon` on the kernel driver) so the
  expected PLP IDs are known before the run;
- one tuner owned by spidev, or a CH347 bridge, with enough signal for a
  stable TS lock; free a spidev tuner from the kernel driver as above;
- a built CLI and `userspace/tests/hw/check_stream.py` (or
  `userspace/build/tscheck` for a faster long capture);
- the board, transport, SPI clock, site and antenna, frequency and channel,
  bandwidth, commit and CLI version recorded before starting.

Run the all-PLP scan on the known frequency:

```sh
CXD2880=userspace/cxd2880
$CXD2880 scan --bus spi1.0 --channels 40 --system t2 --bw 8M \
  --profile any --plp all --dwell 2500 --identify --json \
  --out /tmp/multiplp.json
```

On a CH347, replace `--bus spi1.0` with `--bus ch347` (add `--speed 60000000`
only if the mux exceeds the default 30 MHz clock). The `libcxd2880-dvb.so`
shim has the equivalent `CXD2880_DVB_SPEED_HZ=60000000` in the consumer's
environment; it defaults to 50 MHz, which the CH347 rounds down to 30 MHz. `--plp all` is a DVB-T2
mode: it reads the L1 post, retunes every data PLP and emits one result per
PLP. `--identify` then reads PSI on each PLP, so identifiers can differ
between PLPs of the same mux.

Expected JSON: one object per data PLP, all on the same frequency, for example:

```json
{"frequency_hz":626000000,"bandwidth_hz":8000000,"system":"DVB-T2","profile":"any","plp":0,"sync":6,"ts_lock":1,"snr_mdb":30900,"signal_pct":80,"rf_level_mdbm":-45500,"rf_valid":1,"carrier_offset_hz":0,"cell_id":8152,"onid":8572,"tsid":2,"provider":"Rai","network":""}
```

| Field | Expected in a passing run |
|---|---|
| `frequency_hz` | the tuned centre, identical for every PLP |
| `system` | `DVB-T2` |
| `profile` | `any`, `base` or `lite`, as requested |
| `plp` | a distinct data-PLP id from the L1 list, never `-1` |
| `sync` | greater than 0 |
| `ts_lock` | `1` on every announced data PLP |
| `snr_mdb`, `signal_pct` | plausible for the site; record, do not threshold |
| `rf_level_mdbm`, `rf_valid` | record; `rf_valid` is `0` if no RF level was read |
| `cell_id` | normally the same on every PLP of one mux |
| `onid`, `tsid`, `provider`, `network` | best effort; empty identifiers do not fail the run |

Validation:

```sh
for plp in 0 1; do
  $CXD2880 --bus spi1.0 --freq 626M --system t2 --plp "$plp" \
    --seconds 30 | python3 userspace/tests/hw/check_stream.py
done
```

Discover the actual PLP ids from the scan output; the loop above is only an
example. Do not pass `--quiet` here: it also suppresses the TS counters the
pass criteria need, and the status lines already go to stderr. A capture can
also go through `userspace/build/tscheck` with the CLI's `overflow=0` and
`underflow=0` counters read from stderr.

Pass criteria:

- the scan emits one result for every data PLP in the independent L1 list, with
  distinct `plp` values and no duplicates;
- every announced PLP reports `sync > 0` and `ts_lock: 1`;
- each 30-second per-PLP capture returns `"ok":true` with `"cc_errors":0` (or
  `tscheck` reports `sync=0 cc=0`), and the CLI reports `overflow=0` and
  `underflow=0`;
- the scan exits 0 and the JSON file parses as one object per line.

Fail the run on a missing announced PLP, a duplicate `plp`, `plp:-1`,
`ts_lock:0` for an announced PLP, a validator continuity or sync error, a TS
buffer overflow/underflow, or a non-zero scan exit.

Record in #131: date, commit and `cxd2880 --version`, board, transport and SPI
clock, site/antenna, frequency/channel/bandwidth, the independently known PLP
list and where it came from, the complete JSON or CSV, each per-PLP validator
line, the CLI counters, and any errors. Note whether the broadcast actually
carries all PLPs announced in L1; a missing PLP that is also absent from the
independent receiver is a mux observation, not a driver failure.

## Kernel comparison

With one HAT left on the kernel driver and the other bound to spidev, tune the
same mux on both:

```sh
# kernel side (adapter0)
LD_LIBRARY_PATH=userspace userspace/build/kinfo /dev/dvb/adapter0/frontend0 594M t
# userspace side (second HAT)
LD_LIBRARY_PATH=userspace userspace/cxd2880 status --bus /dev/spidev1.0 \
  --freq 594M --system t --json
```

On rpi251 at 594 MHz both locked; the kernel reported CNR 27.641 dB and RF
-45.625 dBm, the userspace library SNR 28.244 dB and RF -45.500 dBm, and both
had zero pre-BER. `kinfo` prints the raw counters, so a noisy mux can be
compared the same way. The kernel frontend for this driver does not expose
carrier offset or post-BER, so those fields have no kernel counterpart.

## 24-hour soak

The longest automated host run is a one-hour stream. For the release soak,
start the same command detached on the reference board and keep the log:

```sh
cd userspace
sudo sh -c 'echo spi1.0 > /sys/bus/spi/drivers/cxd2880/unbind'
sudo sh -c 'echo spidev > /sys/bus/spi/devices/spi1.0/driver_override'
sudo sh -c 'echo spi1.0 > /sys/bus/spi/drivers/spidev/bind'

sudo nohup sh -c 'LD_LIBRARY_PATH=. ./cxd2880 --bus /dev/spidev1.0 \
  --freq 594M --system t --seconds 86400 2>/tmp/soak24h.log | \
  chrt -f 10 ./build/tscheck >/tmp/soak24h.check' >/dev/null 2>&1 &

# after 24 hours
cat /tmp/soak24h.log /tmp/soak24h.check
```

The chip's TS FIFO holds about 1100 packets, only ~68 ms at 594 MHz, so a
reader stall longer than that loses data; at 594 MHz the auxiliary `spi1.0`
uses ~83% of its ~30 Mbit/s ceiling, while `spi0.0` reaches ~48 Mbit/s. The CLI
asks for `SCHED_FIFO` priority 10 itself (`--no-rt` disables it; it warns and
continues if the process lacks `CAP_SYS_NICE`), and the DVB shim does the same
with `CXD2880_DVB_RT_PRIO=0`/`off` to opt out. The validator is still pinned
explicitly, the CLI enlarges the stdout pipe to absorb pauses, and both logs
belong on tmpfs (`/tmp`), not the SD card. Stop background jobs (backups, apt
timers) for a clean run.

`tscheck` is the C validator built by `make -C userspace hw-tools` (or pipe
into `check_stream.py` for a slower run). Pass criteria:
`overflow=0`, `underflow=0`, `read_err=0`, validator `sync=0 cc=0`, and the
process still alive at the end. Rebind the kernel driver afterwards. Do not
run this while another process owns the same tuner: `flock()` makes the
second open fail with `-EBUSY`.

## rpi251 reference run

```sh
# 0. build once
make -C userspace

# 1. one tuner to spidev, check the chip
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/unbind
echo spidev | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind
userspace/cxd2880 --probe --bus spi1.0

# 2. stream check
CXD2880=userspace/cxd2880 ./capture_rate.sh spi1.0 602M t 5

# 3. scan check
printf '594M\n602M Rai\n610M Mediaset\n' > /tmp/rpi251-muxes.txt
CXD2880=userspace/cxd2880 ./scan_compare.sh /tmp/rpi251-muxes.txt \
  --bus spi1.0 --channels 35-38 --system auto --t2-first --bw 8M \
  --dwell 2500 --identify --require-ts-lock

# 4. hand the tuner back
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
echo | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/bind
```

## Limits

- `bitrate_mbps` is measured from the pipe read interval, so it includes the
  time the producer spends tuning and writing. For a steady mux it matches the
  transport rate; it is not a timestamp-accurate measurement.
- The validator checks framing, not PSI content. A stream can be clean at the
  packet level and still carry broken tables.
- `scan_compare.sh` compares the frequencies the scanner chose to report after
  its thresholds, not the full RF spectrum. Run it with the same scanner options
  as the reference run.
- Identification is best effort; a provider can be empty on a locked mux when
  the PSI read budget is too short. Use `--identify-ms` if provider mismatches
  are frequent.
