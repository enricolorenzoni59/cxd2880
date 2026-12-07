# Debugfs interface

The values a consumer polls while streaming are also in
[sysfs](sysfs.md), which does not need root or a mount. This page covers the
files that read many registers or write to the hardware.

For each attached TV HAT the driver creates
`/sys/kernel/debug/cxd2880/<spi device>/`, for example
`/sys/kernel/debug/cxd2880/spi0.0/`. The files are root-only and take the same
SPI lock as the frontend.

| File | Mode | Contents |
|---|---|---|
| `status` | `0444` | Rate-limited `key=value` snapshot: `state`, `sys`, `freq_khz`, `bw_mhz`, then `cpu_status` and `rf_level_mdbm` when the tuner is active. |
| `status_fast` | `0444` | Same snapshot without the blocks that need a lock or many registers: no TPS/quality on DVB-T, no signal strength on DVB-T2. Cheaper to poll. |
| `chip_id` | `0444` | `raw=0xXX valid=V`: the chip ID register, reread from SYS bank `0x00`, register `0xfd`. |
| `regs` | `0600` | Raw register reads and writes. Write `<sys\|dmd> <bank> <addr> <len>`, then read the dump from the same open file; `len` is 1–256 and `addr + len` must stay inside the bank. Prefix `w` and supply up to 16 bytes in place of the length to write registers. |
| `cpucmd` | `0600` | Write `<b5b> <b5c> [wait_us]` to run one internal CPU command; read the 32-byte mailbox back as hex, or `err=<ret>` when the read failed. |
| `iqcap` | `0600` | Write a sample count (1–262144) to capture that many I/Q samples; read the records back. Each record is eight bytes, little endian: `u32` nanoseconds since the first sample, `s16` I, `s16` Q. |
| `lna_thrs` | `0600` | Experimental override of the terrestrial LNA switch thresholds. Write `<off_on> <on_off>` to apply one pair to all 24 air-table entries, or `default` to restore the SDK pair; read returns the pair in use, or `default`. |

## Registers

Open `regs` once for reading and writing, send the request, then read the
reply through the same descriptor. This reads the chip ID register on
`spi0.0`:

```sh
sudo sh -c '
  exec 3<>/sys/kernel/debug/cxd2880/spi0.0/regs
  printf "%s\n" "sys 0x00 0xfd 1" >&3
  cat <&3
'
```

The dump prints sixteen bytes per line, two lowercase hex digits each,
separated by spaces. The request belongs to the open file: another process
cannot change it, and a fresh descriptor has no request and reads nothing.

Numbers are parsed the way the kernel parses integers: `0x` selects
hexadecimal, a leading zero selects octal. An address or a length outside the
bank is rejected with `EINVAL`.

## Writing registers

Prefix the request with `w` and supply up to sixteen bytes in place of the
length:

```sh
sudo sh -c '
  exec 3<>/sys/kernel/debug/cxd2880/spi0.0/regs
  printf "%s\n" "w sys 0x00 0x10 0x01 0x02" >&3
'
```

The write is performed before the command returns; the stored read request is
left alone, so send a read request before asking for the dump. Writing the
wrong register can leave the tuner in a state that needs a power cycle to
recover.

## LNA thresholds

The chip has a low-noise amplifier in front of the demodulator and switches it
itself, following a threshold table: 24 entries, one per frequency segment,
each holding two raw values that mark where the LNA turns off and on. The
table lives in SYS bank `0x00`, from register `0x10` in steps of six bytes,
and the driver writes it on every chip initialisation.

The SDK ships two sets, `6 7` for stationary receivers and `0 8` for portable
ones. This driver is built for stationary use, so `6 7` is the default:

```sh
sudo sh -c 'echo "6 7" > /sys/kernel/debug/cxd2880/spi0.0/lna_thrs'    # the default
sudo sh -c 'echo "0 8" > /sys/kernel/debug/cxd2880/spi0.0/lna_thrs'    # the portable pair
sudo sh -c 'echo default > /sys/kernel/debug/cxd2880/spi0.0/lna_thrs'  # forget the override
```

### What we know

The two numbers are 5-bit codes. The hardware keeps only the low five bits, so
`31` is the highest meaningful value and writing `255` stores `0x1f` (31). The
SDK documents only the two sets `6 7` and `0 8`.

Measured on 2026-12-07 with an AntSDR E200 feeding a TV HAT over a cable: a
generated DVB-T 8 MHz, 16QAM 2/3, 9.142857 MS/s signal at 602 and 626 MHz, and
one pair written for all 24 entries. The pairs tried were `6 7`, `0 8`,
`0 0`, `15 15`, `20 5`, `24 24`, `31 0`, `0 31` and `31 31`. From about
-10 dBm down to -82 dBm at the tuner they all held lock and produced the same
SNR and pre/post-Viterbi BER within run-to-run noise: SNR followed the input
level, and pre-Viterbi errors started around -75 dBm. A down/up sweep showed
no hysteresis.

The table does change the chip: `rf_level_mdbm` moves by up to about 4 dB
depending on the pair, and the internal state register in SYS bank `0x1a`,
address `0x2b`, changes. It did not change the decoded signal. So this knob is
not a reception control on this board: the default `6 7` is safe, and a wrong
pair did not silently degrade SNR or BER. Because the pair changes the
reported level, `rf_level_mdbm` must not be used to infer the LNA state.
One pair for all entries is enough for the measured cases; per-segment access
is not justified by these data. The test used a clean generated signal and one
board, so a real multiplex with strong adjacent channels may still differ.

The override lives in the driver state, not in the tuner: it can be set
before the first tune, and each chip initialisation writes it again. It does
not survive a reload or a reboot; `default` restores the SDK pair. If you find a pair that helps a specific setup, it is worth
reporting: it would be the first data either this documentation or the old
fork had.
## Status snapshot

`status` returns the driver state as `key=value` lines:

```sh
cat /sys/kernel/debug/cxd2880/spi0.0/status
```

`state` and `sys` are the tuner state and delivery system, `freq_khz` the
tuned frequency and `bw_mhz` the bandwidth. When the tuner is active the file
also reads the internal CPU status and the RF level; a failed read prints
`na`. Reads are limited to one every 200 ms per device, because each one
costs SPI transactions that would otherwise delay the transport stream.
`rf_level_mdbm` is the value to compare when trying `lna_thrs` pairs.

On DVB-T the active snapshot continues with the channel state:

| Key | Meaning |
|---|---|
| `sync_state` | Demodulator synchronisation |
| `ts_lock` | Transport stream locked |
| `unlock_detected` | Loss of lock since the last tune |
| `mode` | FFT mode (0 = 2K, 1 = 8K) |
| `guard` | Guard interval (0 = 1/32, 1 = 1/16, 2 = 1/8, 3 = 1/4) |
| `carrier_offset_hz` | Carrier offset in Hz |
| `sampling_offset` | Sampling offset in ppm |
| `snr_mdb` | Estimated SNR in mdB |
| `packet_errors` | Transport stream packet errors |

A demodulator that has not locked yet returns `EAGAIN` for the
synchronisation read; the fields are still printed, because they carry the
current reading rather than a failure.

The multiplex description follows, read once per lock:

| Key | Meaning |
|---|---|
| `tps_*` | TPS fields: constellation, hierarchy, code rates, guard, FFT mode, frame number, cell id and its validity |
| `ssi_pct` | Signal strength as a percentage |
| `spectrum_inv` | Spectrum inverted by the broadcaster (DVB-T only) |
| `pre_bit_err`, `pre_bit_cnt` | Bit errors and bits counted before Viterbi |
| `post_bit_err`, `post_bit_cnt` | Bit errors and bits counted after Viterbi |
| `block_err`, `block_cnt` | Block errors and blocks counted |

`carrier_offset_hz`, `sampling_offset`, `snr_mdb`, `packet_errors` and the
error counter pairs come from one shared renderer, so DVB-T and DVB-T2
cannot drift apart.

On DVB-T2 the snapshot reports the same shape through the T2 monitor calls:
`sync_state`, `ts_lock`, `unlock_detected`, `carrier_offset_hz`,
`sampling_offset`, `snr_mdb`, `ssi_pct`, `packet_errors` and the three error
counter pairs.

Both systems also report the strongest detected echo, which is what tells a
bad aerial from two transmitters arriving late on a single-frequency network:

| Key | Meaning |
|---|---|
| `echo_present` | `1` when the delay word encodes an echo, `0` for the no-echo sentinel |
| `echo_delay_samples` | Signed delay in elementary periods — 7/64 µs at 8 MHz — or `na` when there is no echo |
| `echo_level_raw` | Raw receiver level: it grows with the echo amplitude and also depends on the delay |
| `echo_delay_raw` | Complete unsigned 16-bit delay register, including the upper two bits and the no-echo sentinel |
| `echo_spread_samples` | DVB-T only. Unsigned span from the first to the last detected path, in the same periods as the delay |

The delay is relative to the reference path, so a negative value is valid and
means the echo arrives before it. The words come from DMD `0x12:0x63` and
`0x15:0xd0` on DVB-T, `0x2b:0xd8` and `0x2a:0xd1` on DVB-T2, masked to 14 bits
and sign-extended for the signed delay; the sentinel is `0x1fff` and `0x3fff` respectively. Without
lock those registers return noise, so a full snapshot prints `na` for the echo fields
until the demodulator reports `ts_lock`, and `status_fast` omits them. The raw
level is kept on a successful read even when there is no echo: filter on
`echo_present` if you only want the level of a real reflection.

The DVB-T spread word comes from DMD `0x10:0x49` and can remain nonzero when
no separate echo is detected. No equivalent DVB-T2 word has been verified.

The full DVB-T2 status also reports these L1-pre fields. All four read `na`
without TS lock or when the L1-pre monitor fails.

| Key | Meaning |
| --- | --- |
| `l1pre_cell_id` | Geographic cell ID. Zero means no cell ID was supplied |
| `l1pre_network_id` | DVB network ID |
| `l1pre_sys_id` | T2 system ID within that network |
| `l1pre_tx_id_availability` | Raw availability signalling for transmitter identification within the cell |

The L1-pre fields describe the broadcast signalling. The receiver cannot
associate a reported echo with an individual transmitter from these fields.
See [ETSI EN 302 755, clause 7.2.2][etsi-t2].

[etsi-t2]: https://www.etsi.org/deliver/etsi_en/302700_302799/302755/01.04.01_60/en_302755v010401p.pdf

A measured example, DVB-T on a multiplex with a reflection:

```console
$ sudo cat /sys/kernel/debug/cxd2880/spi0.0/status | grep echo
echo_present=1
echo_delay_samples=609
echo_level_raw=60
```

`status_fast` leaves out exactly the blocks that take the tuner lock or read
many registers — the TPS block, the quality block and the DVB-T2 signal
strength — and keeps everything else. Both files share one emit path, so
they share the same 200 ms slot per device.

While a tune is running both files answer at once, without the monitors:

```console
$ sudo cat /sys/kernel/debug/cxd2880/spi0.0/status_fast
state=2
sys=2
freq_khz=546000
bw_mhz=8
tuning=1
```

The first four keys describe the tune in progress; `tuning=1` appears only
in this case. During AGC settling, status reads use the snapshot, leaving the
SPI bus free and the 200 ms monitor slot available. Writes that change tuner
registers through `regs`, `lna_thrs`, or `cpucmd` return `EBUSY` while
a tune is in progress.

## I/Q capture

`iqcap` samples the undocumented I/Q monitor in DMD bank `0x1b`,
registers `0x45-0x48` (two 12-bit two's complement values, I then Q, fresh on
every read). Write the number of samples, then read them back:

```sh
sudo sh -c '
  exec 3<>/sys/kernel/debug/cxd2880/spi0.0/iqcap
  echo 4096 >&3
  cat <&3 > /tmp/iq.bin
'
```

Each record is eight bytes, little endian: `u32` nanoseconds since the first
sample, then `s16` I and `s16` Q. It is a capture, not a stream: a read
returns what the last write captured. The SPI mutex is released every 256
samples, so the transport stream keeps flowing during a capture; a large
capture still costs seconds of SPI time.

## Internal CPU mailbox

`cpucmd` drives the internal CPU command mailbox: it selects SYS bank `0x10`,
writes the two command bytes at `0x5b-0x5c`, waits (3 ms by default, at most
100 ms), then switches to bank `0x1a` and reads the 32-byte result at
`0x10-0x2f`.

```sh
sudo sh -c '
  exec 3<>/sys/kernel/debug/cxd2880/spi0.0/cpucmd
  echo "0x80 0x00" >&3      # the RF level monitor writes exactly these two
  cat <&3
'
```

The command runs atomically under the SPI mutex; the read returns the result
of the last command as 32 space separated hex bytes, or `err=<ret>` when the
mailbox read failed.

## Transport-stream capture

The SPI adapter creates its own directory,
`/sys/kernel/debug/cxd2880_spi/<spi device>/`, with two files:

| File | Mode | Contents |
|---|---|---|
| `ts` | `0400` | Counters of the TS thread. See [the sysfs counter group](sysfs.md#transport-stream-counters) for field definitions. |
| `tsraw` | `0600` | Write N (1–4194304) to capture the next N bytes read from the chip, before the demux drops anything without a `0x47` sync byte; read returns what has been captured so far. |

```sh
sudo sh -c 'echo 65536 > /sys/kernel/debug/cxd2880_spi/spi0.0/tsraw'
sudo cat /sys/kernel/debug/cxd2880_spi/spi0.0/tsraw > /tmp/ts.bin
```

`tsraw` needs an active feed (a playing service) and only arms a capture: it
does nothing until the TS thread reads the next blocks. It exists to inspect
what the demux hides — test or debug modes of the TS output path — not as a
streaming interface.
