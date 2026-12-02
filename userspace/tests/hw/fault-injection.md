# Fault-injection procedures

These are the robustness cases that still need a tuner and manual steps. They
complement the automated host tests; none of them is wired into `make check`.
Use a board with one HAT handed to spidev, as in
[`README.md`](README.md#freeing-a-tuner-from-the-kernel-driver).

## Preparation

Build the CLI and record a clean baseline first:

```sh
make -C userspace

# one tuner to spidev, if the kernel driver owns it
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/unbind
echo spidev | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind

userspace/cxd2880 --probe --bus spi1.0
userspace/cxd2880 --quiet --bus spi1.0 --freq 602M --system t --seconds 5 \
  > /tmp/baseline.ts
python3 userspace/tests/hw/check_stream.py < /tmp/baseline.ts
```

The baseline must show `"sync_errors":0,"cc_errors":0,"ok":true`. Keep the
reported packet count and bitrate for comparison.

Start each fault run with `--stats` so the CLI prints a status line every
second, and leave stdout connected to a file or a pipe:

```sh
userspace/cxd2880 --bus spi1.0 --freq 602M --system t --seconds 60 --stats \
  > /tmp/fault.ts
```

The TS counters are printed only on a clean stop. The CLI does not print them
after a failed read or write; the numbers below are the fields a library
consumer sees in `cxd2880_get_ts_stats()` (`packets`, `bytes`, `starts`,
`info_errors`, `read_errors`, `overflow`, `underflow`, `max_backlog`).

## 1. Unbind the SPI device mid-stream

With the stream running, in another terminal:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
```

Expected behaviour:

- The next TS buffer-info or block read fails; the CLI prints
  `cxd2880: read TS: <error>` and exits 1. The exact errno depends on when the
  device disappears (`-ENODEV`, `-ENXIO`, or `-EIO`); it must not hang.
- `info_errors` or `read_errors` increments by at least one, `packets`/`bytes`
  stop at the last complete 188-byte packet, and `starts` is unchanged.
- `/tmp/fault.ts` ends on a packet boundary; `check_stream.py` reports the
  packets captured so far. If the kernel emitted a partial transfer, resync
  reports a sync error, which is expected for this fault.
- The process must not print a lock/status line after the error and must not
  stay blocked in `read()`.

Recovery: bind spidev again, re-run `--probe`, then start a new capture.

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind
userspace/cxd2880 --probe --bus spi1.0
```

## 2. Kill the TS consumer

Start a pipeline whose consumer exits early:

```sh
set -o pipefail
userspace/cxd2880 --bus spi1.0 --freq 602M --system t --seconds 60 --stats \
  | head -c 1048576 > /tmp/short.ts
echo "pipeline status: $?"
```

Expected behaviour:

- The CLI installs a `SIGPIPE` handler, so it is not killed by the signal.
  The next `write()` returns `EPIPE`; the CLI prints `cxd2880: write: Broken
  pipe` and exits 1.
- `packets`/`bytes` cover only what was read before the failed write, `read_errors` stays 0 (the TS transport is healthy), and the tuner is closed through the normal path.
- `/tmp/short.ts` is a valid prefix of the stream: `check_stream.py` reports
  `ok` when it ends on a packet boundary, or a `trailing_bytes` value when the
  byte limit cut a packet.

This is the intended back-pressure behaviour: a dead consumer stops the
producer instead of growing an unbounded buffer.

## 3. Interrupt a tune

Start a capture and send `SIGINT` or `SIGTERM` during the first second, while
the CLI is still inside `cxd2880_tune()`:

```sh
userspace/cxd2880 --bus spi1.0 --freq 602M --system t --seconds 30 &
pid=$!
sleep 0.3
kill -INT "$pid"
wait "$pid"
echo "status: $?"
```

Expected behaviour:

- The signal handlers are installed after the tune and lock wait, so a signal
  during the tune takes the default action: the process terminates with
  `SIGINT` (shell status 130) or `SIGTERM` (143). No clean `cxd2880_close()`
  runs and the chip is left in whatever the tune sequence last wrote.
- This is a known gap: there is no cancellable tune and no timeout argument.
- The SPI descriptor is released by the kernel when the process dies. The next
  `cxd2880_open()` runs the chip-ID check and integration init, so a following
  tune must work without a power cycle.

Verify recovery:

```sh
userspace/cxd2880 --probe --bus spi1.0
userspace/cxd2880 --bus spi1.0 --freq 602M --system t --seconds 5 \
  | python3 userspace/tests/hw/check_stream.py
```

The second run must lock and report `ok`. If it does not, record the board,
kernel version, the signal used and whether the tuner needed a power cycle.

To test a clean close instead, send the signal after the first status line has
appeared (after the handler is installed). In that case the loop stops, the CLI
prints the packet total and TS counters, calls `cxd2880_close()` (which sleeps
the tuner) and exits 0.

## 4. Restart the device

Bind the tuner back to the kernel driver, then hand it to spidev again, or
unbind/rebind spidev itself:

```sh
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/bind

# or the full round trip through the kernel driver
echo spi1.0 | sudo tee /sys/bus/spi/drivers/spidev/unbind
echo | sudo tee /sys/bus/spi/devices/spi1.0/driver_override
echo spi1.0 | sudo tee /sys/bus/spi/drivers/cxd2880/bind
# ... then the unbind/override/bind sequence from the preparation section
```

Expected behaviour:

- `--probe` reads the same chip ID (`0x62` or `0x6a`) when the node is back.
- A new capture starts with fresh counters: `cxd2880_tune()` resets
  `packets`, `bytes`, `info_errors`, `read_errors`, `overflow`, `underflow`
  and `max_backlog`, and increments `starts` once for the new stream.
- A handle opened before the restart must not be reused. Its fd is gone; the
  next call returns an errno and the consumer must close and re-open. Do not
  expect a stale `struct cxd2880_dev` to recover.

## 5. Power-cycle or unplug the HAT mid-stream

Pull the HAT power (or the whole USB-SATA/GPIO supply) while streaming, then
restore it. Expected behaviour:

- The current handle fails on the next SPI transfer, like case 1.
- After the node reappears, `--probe` and a new capture must work. Re-open the
  device; the old handle is invalid.
- If spidev was not re-created, the device-tree overlay or driver binding is
  the problem, not the library.

## Reading the result

For each case record:

| Field | Expected |
|---|---|
| CLI exit status | 1 for read/write errors; 130/143 for a signal during tune; 0 for a clean stopped stream |
| CLI message | `read TS:` / `write:` plus `cxd2880_strerror()`, or none on a clean stop |
| `read_errors` / `info_errors` | increment on the injected transport fault |
| `overflow` / `underflow` | normally 0; a non-zero value around the fault is information, not automatically a failure |
| `max_backlog` | bounded; compare with the clean run |
| `packets` / `bytes` | stop at the last complete packet |
| `starts` | one per successful tune, unchanged by a failed read |
| `check_stream.py` | `ok:true` for an intact prefix, sync/CC errors only if the transport really spliced a packet |

Validate every captured file, including the truncated ones:

```sh
python3 userspace/tests/hw/check_stream.py < /tmp/fault.ts
```

Exit codes: 0 clean, 1 sync/continuity error, 2 no packets or a read/argument
error. `trailing_bytes` after a hard cut is informational and does not by
itself mean the driver lost data.

## Not covered yet

- Automated `EIO`, short-read and timeout injection in the host test suite.
- An SPI retry/backoff policy: the current reader reports the first transport
  error and stops the stream.
- A cancellable tune or TS read. Only the scan loop checks the cancel flag
  between candidates.
- udev removal events and device renumbering. These need a hotplug-safe
  consumer and are outside the current API.
