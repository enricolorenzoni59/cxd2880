# libcxd2880 — userspace CXD2880 driver

`libcxd2880` drives the Sony CXD2880 DVB-T/T2 demodulator from userspace
through `/dev/spidevB.C` or a CH347 USB–SPI bridge, on Linux and macOS.

The register-level core is the same Sony code that is in `kmod/`, compiled
unchanged against small userspace shims. This directory adds the device
lifecycle, the tune sequence and the SPI transport-stream protocol that used
to live in `spi/cxd2880-spi.c`.

## New: recover a wedged tuner without a power cycle

`cxd2880 reset` replays the chip init sequence even when the chip ID is
invalid. It brought back a tuner that returned random IDs after a killed
stream / low-speed SPI experiment, with no reboot and no hardware reset:

```sh
cxd2880 reset --bus /dev/spidev1.0 --json
# {"path":"/dev/spidev1.0","chip_id":106}
```

It tries both silicon variants (ES1.11 and ES1.0x), up to three attempts, and
then the kernel driver can attach the tuner again. The SPI node must be bound
to `spidev` while the command runs; rebind the kernel driver afterwards. This
was validated on `rpi251`: the chip went from random IDs / `0x00` to `0x6a`
and `adapter1` came back.

See [Recovery after a wedged chip](#recovery-after-a-wedged-chip) for the
details.

## Build

```sh
make -C userspace
make -C userspace check      # parsers + core compile, no tuner
sudo make -C userspace install
```

Output:

- `userspace/libcxd2880.so.1` on Linux (soname, with the
  `userspace/libcxd2880.so` linker symlink), `userspace/libcxd2880.dylib` on
  macOS
- `userspace/cxd2880`
- `userspace/include/cxd2880.h`
- `userspace/libcxd2880-dvb.so` and `userspace/cxd2880-dvb-probe` on Linux
  only (they need the Linux DVB UAPI headers)
- CH347 USB-SPI support in the library and CLI when `libusb-1.0` is
  available, on Linux and macOS

`make install` honours `PREFIX` and `DESTDIR` (default `/usr/local`) and also
installs the pkg-config file, the udev rules and `cxd2880(1)`. To build against
the library:

```sh
cc $(pkg-config --cflags cxd2880) tuner.c $(pkg-config --libs cxd2880)
```

## Documentation

- [Design, API lifecycle, scanning and limits](docs/userspace.md)
- [ABI policy, soname versioning and deprecation](docs/abi.md)
- [cxd2880(1) man page](man/cxd2880.1)
- [Packaging paths and pkg-config](docs/userspace.md#packaging)
- [Linux `.deb` packaging](packaging/README.md)

## Host platforms

On Linux, `make` builds the library, the demo CLI, the optional DVB
compatibility layer and the probe. On macOS, `make` builds
`libcxd2880.dylib` and the demo CLI; the DVB layer and the probe are skipped
because they need the Linux DVB UAPI. `make check` runs on both platforms;
on Linux, `make check-valgrind` runs the host tests under valgrind.

### CH347 USB-SPI (Linux and macOS)

Connect one CH347 in USB bulk SPI mode. Connect the CXD2880 to the bridge's
CS0, SCK, MOSI and MISO signals with a common ground and compatible logic
levels. If `libusb-1.0` is missing, `make` prints a warning and builds the
core and CLI without CH347 support; `--bus ch347` is then unavailable.

Linux:

```sh
sudo apt install libusb-1.0-0-dev pkg-config
make -C userspace
sudo make -C userspace install   # installs the udev rules
# or run as root without the udev rules
userspace/cxd2880 --probe --bus ch347
```

The CH347 may be claimed by the `ch341` kernel driver; libusb detaches it
automatically before claiming the SPI interface. The udev rules grant the
active seat access to the USB device.

macOS:

```sh
brew install pkgconf libusb
make -C userspace
userspace/cxd2880 --scan
userspace/cxd2880 --probe --bus ch347
```

On both platforms:

```sh
userspace/cxd2880 regs --bus ch347 --target sys --bank 0 --addr 0xfd
```

The probe prints `ch347 chip=0x6a` or `ch347 chip=0x62` for supported
CXD2880 revisions. With one bridge connected, commands can also select it
automatically. The CH347 uses SPI mode 0 and rounds `--speed` down to a
supported clock. The default request of 50000000 Hz selects 30 MHz. Use
`--speed 1000000` on commands that configure the tuner to select 937500 Hz.
The chip ID probe always uses 937500 Hz. Close other applications that are
using the CH347 SPI interface before running the CLI.

At 30 MHz a full multiplex tops out around 28 Mbit/s; the 40.21 Mbit/s test
mux below overflows at that clock. For an experimental 60 MHz SPI clock, pass
`--speed 60000000` explicitly. This exceeds the CXD2880's 50 MHz SPI limit.
The following example captured a 40.21 Mbit/s DVB-T2 multiplex for 30 seconds
via a CH347T, with 0 MPEG-TS continuity errors and no tuner buffer overruns:

```sh
userspace/cxd2880 tsraw --bus ch347 --speed 60000000 \
  --freq 546M --system t2 --plp 0 --seconds 30 --out mux.ts
```

## Antenna TUI

The optional native C text interface scans for muxes, previews the first video
service as grayscale ASCII, and shows live RF, SNR, signal strength, lock,
BER/PER, carrier offset, and transport-stream counters. It uses the same tuner
session for the preview and diagnostics. The TUI build needs `pkg-config`
and `json-c`; video preview requires `ffmpeg` on PATH.

```sh
# in addition to the CH347 build dependencies above
# macOS: brew install json-c ffmpeg
# Debian/Ubuntu: sudo apt install libjson-c-dev ffmpeg
make -C userspace tui
userspace/cxd2880-tui --bus ch347 --speed 60000000
```

Press **s** to scan, **Up/Down** (or **k/j**) to select a mux, and **Enter**
to tune. Press **m** for the mux list, **Esc** to return to live view or cancel
a scan, and **q** to quit. Scan results merge into
`${XDG_STATE_HOME:-$HOME/.local/state}/cxd2880/muxes.json`.
Use `--cache FILE` to keep separate lists. The default scan covers UHF;
`--band all` includes VHF III and `--channels 22,30` limits a UHF scan to a
short channel list.

The UI scheduler targets 120 Hz by default and writes only changed rows.
Ghostty receives synchronized screen updates. The video preview displays the
latest decoded frame at the source rate, while demodulator metrics update once
a second. The status bar reports the UI scheduler rate and decoded video rate
separately.

Run `make -C userspace check-tui` for the antenna TUI unit tests.

## Use

```sh
cxd2880 --scan
cxd2880 --probe --bus spi1.0
cxd2880 --bus spi1.0 --freq 602M --system t | ffmpeg -f mpegts -i pipe:0 ...
cxd2880 --bus spi1.0 --freq 608M --system t2 --plp 0 | ffplay -
```

The TS stream is written to stdout, status lines to stderr, so the tool composes
with any recorder or media tool that reads MPEG-TS from a pipe.

Useful options:

| Option | Meaning |
|---|---|
| `--bus spi0` | scan every CS on SPI0 |
| `--bus spi0 --cs 0` | force `/dev/spidev0.0` |
| `--bus /dev/spidev1.0` | exact Linux node |
| `--bus ch347` | USB–SPI bridge, CS0 |
| `--freq 602M` | centre frequency (`M`, `MHz` and raw Hz are accepted) |
| `--bw 8M` | bandwidth, 8 MHz by default |
| `--system t\|t2\|auto` | delivery system; `auto` tries T2, then T |
| `--plp N` | DVB-T2 data PLP |
| `--pid N` | hardware PID filter, repeatable |
| `--seconds N` | stop after N seconds |
| `--stats` | one status line per second on stderr |
| `--no-rt` | do not request real-time streaming priority |
| `--check` | tune and report, do not stream |
| `--version` | print the tool and API version |

By default the streaming thread asks for `SCHED_FIFO` priority 10 so a system
stall cannot overflow the tuner's ~1100-packet (~68 ms at 24.7 Mbit/s) TS FIFO;
`--no-rt` disables the request. Without `CAP_SYS_NICE` the tool prints a
warning and continues at normal priority. Periodic `--stats` output is written
from a separate thread and the stdout pipe is enlarged when possible, so a
blocked log or a briefly stalled consumer does not starve the SPI reads.

Streaming and scanning can be interrupted with SIGINT/SIGTERM; an in-flight
tune or TS read is cancelled and the command exits cleanly. Linux spidev
retries transient SPI transfer errors with a short backoff.

On Linux, `--scan` probes the existing spidev nodes. The kernel `cxd2880`
driver and `spidev` require exclusive ownership of the SPI device.

## Status snapshot

```sh
cxd2880 status --bus spi1.0 --freq 602M --system t --json
```

`status` tunes once, waits for a lock (bounded by `--lock-timeout`) and prints
one snapshot: sync, TS lock, SNR, signal, RF level, carrier and sampling
offset, packet errors, pre/post BER, block errors, PER and the DVB-T or DVB-T2
monitor fields that are available. Fields that the monitor cannot read yet are
`null`/`n/a` rather than failing the whole snapshot. The same data is available
from `cxd2880_get_stats()` in the library.

## Diagnostics

```sh
cxd2880 regs --bus spi1.0 --target sys --bank 0 --addr 0xfd --len 1
cxd2880 cpucmd --bus spi1.0 --cmd 0x1234 --json
cxd2880 lna --bus spi1.0
cxd2880 tsconfig --bus spi1.0 --show
cxd2880 tsraw --bus spi1.0 --freq 602M --seconds 5 --out raw.ts
cxd2880 iqcap --bus spi1.0 --freq 602M --samples 1000 --out iq.bin --json
```

`regs` reads or writes (up to 16 bytes) one register bank; `cpucmd` runs one
internal-CPU mailbox command and prints the 32-byte result; `lna` reads or
sets the LNA threshold pair; `tsconfig` shows or changes TS pin/clock/buffer
and PID-filter settings; `tsraw` streams the pre-PID-filter TS. The stream
and `tsraw` summaries also report the TS buffer counters: starts, packets,
overflow, underflow, info/read errors and maximum backlog.

## Recovery after a wedged chip

If a killed stream or a low-speed SPI experiment leaves the tuner in an
unknown state, bind the SPI device to `spidev` and replay the init sequence:

```sh
cxd2880 reset --bus /dev/spidev1.0 --json
# {"path":"/dev/spidev1.0","chip_id":106}
```

`reset` does not trust the chip ID: it runs the SYS init for the ES1.11 and
ES1.0x variants, up to three attempts, and reports the ID it finds. Rebind the
kernel driver afterwards if needed. In the tested case it restored a tuner
that returned random IDs to `0x6a` and let the kernel driver attach adapter1
again.

### Bus removal during streaming

A library handle remembers its SPI node and speed. If the bus is removed or a
transfer fails after its retries, `cxd2880_read_ts()` returns `-ENODEV`,
`-EPIPE` or `-EIO` and marks the transport faulted; later reads return the
same error without touching the bus and it does not reopen the device from the
read loop. Once the node is back, call
`cxd2880_recover_bus(dev)` to close and reopen the same node at the same
speed, replay the tuner init, clear cancellation and keep the LNA override.
The device returns initialised but not tuned, so tune again before reading
TS. See [Bus removal and transport faults](docs/userspace.md#bus-removal-and-transport-faults).

### Tuner stuck in power-off

A failed power-on can leave the tuner off (`SYS 0x2a=0x03`) while the power
request bit still says on (`SYS 0x2b=0x01`). The Sony DVB-T tune path trusts
0x2b and skips its own power-on sequence, so the tuner never locks even though
the chip ID, init registers and RF level all look healthy.

The library now detects that state before a DVB-T tune and writes 0x2a=0
directly, which powers the tuner and restores lock. The check is cheap and is
also covered by `tests/test_power.c`:

```sh
cxd2880 regs --bus spi1.0 --target sys --bank 0 --addr 0x2a --len 2
# 03 01  <- stuck: 0x2a off, 0x2b on
cxd2880 status --bus spi1.0 --freq 594M --system t --json   # recovers
```

## Library API

The public header is `include/cxd2880.h`. The shape follows a DVB frontend:

```c
struct cxd2880_dev *dev;
struct cxd2880_status st;

cxd2880_open(&dev, "/dev/spidev1.0", 50000000);
cxd2880_tune(dev, 602000000, 8000000, CXD2880_DVBT, 0);
cxd2880_read_status(dev, &st);
while (cxd2880_read_ts(dev, buf, sizeof(buf), 100) > 0)
        write(1, buf, n);
cxd2880_close(dev);
```

- `cxd2880_discover("spi1", paths, n)` finds tuners, so a caller that only
  knows the bus names does not have to guess the chip select.
- `cxd2880_tune()` blocks for about a second while the AGC settles.
  `CXD2880_AUTO` also waits up to three seconds for a DVB-T2 lock and then
  falls back to DVB-T. With `cxd2880_set_wait_hook()` the caller runs those
  waits itself and can release its lock meanwhile; during the AGC wait the
  handle reports the tune in progress (no sync, `tuning=1`, `read_ts()`
  `-EAGAIN`) without touching the bus. The DVB shim does this, so the TS
  thread and the monitors of a tuning adapter wait milliseconds, not a
  second.
- `cxd2880_read_ts()` returns whole 188-byte packets, 0 on timeout, or a
  negative errno.
- `cxd2880_get_stats()` returns SNR, signal, RF, carrier/sampling offset and
  the available DVB-T/T2 monitor fields. Pre/post BER, block errors and PER
  are integer parts per billion, per measurement period.
- `cxd2880_sleep()` and `cxd2880_wake()` control the tuner; `cxd2880_close()`
  sleeps it before closing the SPI descriptor.
- One `struct cxd2880_dev` is not thread-safe. Open one per tuner and serialise
  calls on it.

## Freeing a tuner from the kernel driver

On a board with the DKMS package installed, `cxd2880` owns the SPI device.
Hand one tuner to `spidev` temporarily with:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/unbind
echo spidev | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind
```

To give it back:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
echo | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/bind
```

A device-tree overlay that describes the HAT as `spidev` on the desired chip
select is the permanent version of the same thing. Do not load the kernel
`cxd2880` driver for a tuner that userspace owns.

## Verified

On `rpi251` (Raspberry Pi 4B, two TV HATs, kernel `6.12.62+rpt-rpi-v8`):

- chip ID `0x6a` read on `/dev/spidev1.0`
- DVB-T lock at 602 MHz, sync 6, TS lock
- 64,820 TS packets captured in five seconds, every packet starting with
  `0x47`, `ffprobe` sees `mpegts` with H.264 and MPEG audio
- hardware PID filter: `--pid 0` produced only PID 0 packets
- a 17-PID request fell back to the host-side filter: 63 packets kept,
  82,239 dropped, per-PID counters correct
- changing the PID filter during a live stream did not restart it
  (`ts_starts` stayed 1)
- `--system auto` fell back from DVB-T2 to DVB-T and locked
- one-hour soak at 594 MHz: 59,241,435 packets, 0 sync errors, 0 continuity
  errors, `overflow=0`, `underflow=0`
- two HATs streamed from one process for 10 s: 162,386 and 162,384 packets,
  no overflow or read errors
- a second open of a busy tuner fails with `Device or resource busy`
- side by side with the kernel driver on 594 MHz: both locked, kernel CNR
  27.641 dB and userspace SNR 28.244 dB, RF -45.6 dBm on both, pre-BER zero
- DVB-T2 lock on the Rai Mux B at 626 MHz (channel 40) from Monte Venda on
  `rpi244`: 256-QAM 3/4, one data PLP, ONID 8572, TSID 2, provider Rai
- 10-minute DVB-T2 run at 626 MHz: 14,364,994 packets, 2,700,618,872 bytes
  (36.0 Mbit/s), `overflow=0`, `underflow=0`, `max_backlog=833`, 0 sync
  errors, 0 continuity errors. This is the first mux above the 35 Mbit/s
  target, and it meets the 10-minute MVP criterion.
- throughput depends on the SPI controller: `spi0.0` sustained 36 Mbit/s,
  while `spi1.0` (auxiliary SPI) saturated around 27 Mbit/s and overflowed on
  the same mux. On the Pi 4 the same wiring runs on SPI6 with DMA instead
  (`--bus spi6.0`, see [overlays/README.md](../overlays/README.md)). The PID
  filter makes `spi1.0` usable for a handful of PIDs:
  T2 with PIDs 0/0x11/0x1000 passed 375 packets in 15 s with `overflow=0`
- `libcxd2880-dvb.so` programs that filter with the PIDs Tvheadend asks for
  when they fit the 16 slots, and keeps pass-all for the full TS or a longer
  list. On `rpi251` a Rai 1 subscription on the 18.8 Mbit/s 602 MHz mux cut
  the `spi0.0` transfer interrupts from about 1,740/s to 440/s; on `rpi244`
  the 34.5 Mbit/s DVB-T2 mux had lost about a third of its packets on
  `spi1.0` (22.6 Mbit/s arriving) with the whole mux read and filtered on
  the host
- DVB-T2 SNR is read after the sync state settles; `status` retries for up to
  one second and reports the same ballpark as the kernel CNR (30.9 dB vs
  31-33 dB)

## Limits and next steps

- Only the SPI TS output is implemented. The `TS`/`SDIO` output modes and the
  diversity (two-chip) mode are not.
- The rpi251 site has no DVB-T2 signal (T2-only sweeps over UHF 21–69 and VHF
  III found no lock); the rpi244 site receives the Rai Mux B at 626 MHz, and
  that is where DVB-T2 and the 35 Mbit/s target are validated. The mux has a
  single data PLP, so multi-PLP operation is still unverified. DVB-T2 SNR is
  available once the sync state settles; a status snapshot taken at the first
  lock waits for it instead of returning an empty value. The 24-hour soak is
  running on the reference board and its procedure is documented.
- `regs`, `cpucmd`, `lna`, `tsconfig`, `tsraw` and `iqcap` diagnostics are
  available; the sysfs-style diagnostics are not exposed yet.
- There is no standard userspace DVB frontend ABI. Keeping the tuner in a
  separate process and feeding the TS over a pipe is the simplest integration
  and avoids an ABI commitment.
- Linking this GPL-2.0-only code into GPL-3.0 software is a licensing question,
  not only a technical one. The process boundary avoids it.

## DVB frontend/demux/dvr backend

`libcxd2880-dvb.so` exports the same small interface used by Sundtek's
`libmcsimple.so`:

```c
net_open, net_ioctl, net_close, net_dup, __net_read,
net_connect, net_device_enum, media_build_version
```

It turns one SPI tuner into a logical DVB adapter (`/dev/dvb/adapter8`,
`adapter9`, ...): `frontend0`, `demux0` and `dvr0`. The consumer sends the
normal `FE_*` and `DMX_*` ioctls and reads the TS from `dvr0`, so no input
module or kernel driver is involved.

`cxd2880-dvb-probe` loads the backend through that interface and walks the
whole path: enumerate, `FE_GET_INFO`, `DTV_ENUM_DELSYS`, tune,
`FE_READ_STATUS`, `DMX_SET_PES_FILTER` on `0x2000`, `__net_read` from
`dvr0`. It reports sync and continuity-counter errors.

```sh
./cxd2880-dvb-probe --bus spi1.0 --freq 602M --system t --seconds 5
```

The shim asks for a 50 MHz SPI clock by default. Set
`CXD2880_DVB_SPEED_HZ` in the consumer's environment to choose another clock;
it is read at open time and applies to both the spidev and CH347 paths.
Accepted values are 468750..60000000 Hz. Anything else is reported on stderr
and the 50 MHz default is used.

On a CH347 the default 50 MHz request rounds down to 30 MHz, which tops out
around 28 Mbit/s; the 40.21 Mbit/s test multiplex overflows at that clock.
For a mux above that rate, ask for the hardware-validated 60 MHz clock:

```sh
CXD2880_DVB_SPEED_HZ=60000000 ./cxd2880-dvb-probe --bus ch347 \
  --freq 546M --system t2 --plp 0 --seconds 30
```

60 MHz exceeds the CXD2880's documented 50 MHz SPI limit, so it is explicit
and opt-in, not a silent default. Put the variable in the environment of the
process that loads `libcxd2880-dvb.so` (for example the Tvheadend service).

Measured on `rpi251` with a DVB-T mux at 602 MHz:

```
frontend: CXD2880 userspace type=2 caps=0xd01b2eaf
delsys: 3 16 (len 2)
status: 0x1f lock=1
ts: 12186348 bytes, 64821 packets, 0 bad sync, 0 CC errors (19.50 Mbit/s)
```

### TS loss counters

Between the tuner and the consumer the TS can be lost in two places without
any error: the tuner's TS buffer overflows when the shim's TS thread does not
read it in time, and the dvr pipe fills up when the consumer stops reading,
after which the TS thread waits at most `CXD_DVB_PIPE_WAITS` (5 ms) and then
drops the block rather than stall the SPI reads long enough to overflow the
tuner. The tuner FIFO is only ~1100 packets (~68 ms at 24.7 Mbit/s), so the
shim's TS thread asks for `SCHED_FIFO` priority 10 by default; set
`CXD2880_DVB_RT_PRIO=0` (or `off`) to disable the request, or `1..99` to pick
another priority. The container needs `SYS_NICE` or an `rtprio` limit for the
request to succeed; without it the thread keeps normal priority.
`cxd2880_dvb_ts_monitor()`, an optional export that a
consumer finds with `dlsym()` like `cxd2880_dvb_monitor()`, reports both:

```c
int cxd2880_dvb_ts_monitor(int index, char *buf, size_t len);
```

It returns `key=value` lines and never opens or wakes the tuner:

| Key | Meaning |
|---|---|
| `pkts`, `starts` | packets read and stream starts (only while open) |
| `overflow_events` | times the tuner TS buffer overflowed, i.e. lost packets (only while open). The flag stays set, so a second loss in the same stream does not show until the stream restarts |
| `overflow`, `underflow`, `max_backlog` | buffer polls that saw each flag, and the deepest backlog in packets (only while open). The overflow flag stays set until the stream restarts, so `overflow` grows with every poll after the first loss: alert on `overflow_events` |
| `info_err`, `read_err` | failed SPI reads of the buffer state and of TS blocks (only while open) |
| `dvr_pipe_size` | dvr pipe capacity in bytes (only while the dvr is open) |
| `dvr_drops`, `dvr_drop_bytes` | blocks and bytes dropped because the pipe stayed full (totals) |
| `dvr_fill_max` | bytes queued in the pipe |
| `dvr_write_max_us` | longest pipe write, waits included |
| `ts_lock_wait_max_us` | longest wait of the TS thread for the adapter's SPI lock |
| `mon_hold_max_us` | longest time a monitor read held that lock |

The `*_max*` values cover the time since the previous call, which resets them.
A loss with `dvr_drops` rising points at the consumer; with `overflow` rising
and a long `ts_lock_wait_max_us` or `mon_hold_max_us`, at the shim itself.

The backend is selected by library path in the consumer's environment
(default `/usr/local/lib/libcxd2880-dvb.so`). The virtual adapters start at 8,
so they do not collide with kernel adapters or with the Sundtek daemon.

## Blind scan

`cxd2880 scan` is a tune-and-lock sweep, not a spectrum analyser: it tunes
every candidate, waits for sync/lock and records what it finds. The CXD2880
has no RF energy scan that avoids tuning.

```sh
# UHF 474-858 MHz in 8 MHz steps, DVB-T2 first then DVB-T
cxd2880 scan --bus spi1.0 --band uhf --start 474M --end 858M --step 8M \
  --system auto --t2-first --bw 8M --dwell 2500 --plp auto --json

# Channel range, only report candidates with a TS lock
cxd2880 scan --bus spi1.0 --channels 21-24,30,36-38 --system t2 \
  --profile any --plp all --require-ts-lock
```

Result fields: frequency, bandwidth, system, profile, PLP, sync, TS lock,
SNR, signal percentage, RF level, carrier offset, cell id, ONID, TSID,
provider and the service list. Output is a human table by default, or JSON
lines / CSV with `--json` / `--csv`. `--checkpoint FILE` records each result
for a later `--resume FILE`.

The useful inputs are the grid (`--band`, `--start`, `--end`, `--step`,
`--channels`), the bandwidth list (`--bw 8M,7M,6M`), the system order
(`--system auto` with `--t2-first` or `--t-first`), the DVB-T2 profile and
PLP mode (`--profile any|base|lite`, `--plp auto|all|LIST`), the per-candidate
timing (`--dwell`, `--retries`, `--offset`), the report thresholds
(`--min-snr`, `--min-signal`, `--require-ts-lock`), and the output/time budget
(`--json`, `--csv`, `--out`, `--max-seconds`). `--channels` also accepts a
comma-separated list. `--checkpoint`/`--resume` continue an interrupted sweep.
`--dry-run` prints the grid without touching the tuner.

`--plp all` reads the L1 post after a DVB-T2 acquisition, retunes each data
PLP and keeps the ones with a TS lock. A multi-PLP mux outputs one PLP at a
time, so identification is per PLP.

A full UHF channel scan (21-48, DVB-T only, 300 ms dwell) found 10 muxes on
`rpi251` in 37 seconds; with identification it takes 42 seconds. Two HATs
splitting the band do the same in 22 seconds.

With `--identify`, the scanner also reads PAT/SDT/NIT and the EIT
present/following table after a lock. It fills `cell_id`, `onid`, `tsid`,
`provider`, `network` and a bounded `services` list. Each service carries
its id, type, name, provider and, when the mux broadcasts one, the current
short event name and text. The list is capped at 32 services; names are the
raw DVB text bytes and are not transcoded.

The default PSI/EIT budget is 3 s. PAT and SDT are collected first, then the
scan waits at most 500 ms for the optional NIT and 1 s for the optional EIT,
so a mux that sends neither still exits early. Provider names, the NIT and
the EIT are optional in the broadcast: an empty provider stays empty, and a
mux without a NIT has no `network` value.
Example from `rpi251`:

```json
{"frequency_hz":602000000,"system":"DVB-T","ts_lock":1,
 "cell_id":8152,"onid":8572,"tsid":163,"provider":"Rai",
 "services":[{"service_id":1,"type":1,"name":"Rai 1","provider":"Rai",
              "has_event":1,"event_name":"TG1","event_text":"..."}]}
```

`cell_id` comes from the DVB-T TPS or the DVB-T2 L1 pre. The provider and
service names come from the SDT; the NIT supplies the network name and the
EIT supplies the short event. In CSV the services are one `services` column
holding `id:name` pairs separated by `;`.

Two HATs can split the band and scan in parallel: 21-34 on one and 35-48 on
the other found the same 10 muxes in 22 seconds, against 42 seconds for one
tuner with identification enabled.

## RSSI gate

The demodulator's RF level is readable before a lock, once tune2 has run.
`--rf-level` reports it for every candidate, and `--min-rf DBM` skips the
lock dwell when the level is below the gate.

Measured on `rpi251`:

| Channel | RF level | Outcome |
|---|---:|---|
| 594 | -46.0 dBm | lock |
| 610 | -46.4 dBm | lock |
| 602 | -58.4 dBm | lock |
| 626 | -75.9 dBm | sync only |
| 586 | -83.8 dBm | noise |
| 578 | -91.5 dBm | noise |
| 618 | -92.6 dBm | noise |

Signals are well above the noise floor. A gate around -80 dBm (roughly noise
plus 5 dB) is enough to skip empty channels. On the 21-48 sweep with
identification, `--min-rf -80` goes from 42 s to 37 s and still finds all 10
muxes. The gain is bounded by the one-second AGC settle: the gate removes the
dwell, not the tune.
