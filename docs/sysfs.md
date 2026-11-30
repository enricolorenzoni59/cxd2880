# Sysfs interface

The values a consumer polls while streaming are also exposed as read-only
sysfs attributes, one value per file, so they can be read without root and
without mounting `debugfs`:

```console
$ cat /sys/bus/spi/devices/spi0.0/cxd2880/state
2
$ cat /sys/class/dvb/dvb0.frontend0/device/cxd2880/ts_lock
1
```

The second path is the same group reached from the frontend a consumer already
has open: `/sys/class/dvb/dvbN.frontendM/device` is the SPI device, and the
group hangs off it. The files are `0444`, so a process that is not root (for
example Tvheadend in a container) reads them directly; the debugfs files are
`0750 root:sudo` and need a bind mount to reach.

## Attributes

Format version `1`. Every file holds one decimal value and a newline, `na`
when the value is not available, and nothing else.

| Attribute | Unit | Reads `na` when |
|---|---|---|
| `status_version` | — | never; it is the format version, `1` |
| `snapshot_seq` | — | never; it moves on every refresh and every tune |
| `tuning` | — | never; `1` while a tune holds the SPI lock |
| `state` | — | never; the demodulator state |
| `delivery_system` | — | never; the DVB API value, `3` DVB-T and `16` DVB-T2 |
| `frequency_khz` | kHz | never |
| `bandwidth_khz` | kHz | the bandwidth is unknown |
| `cpu_status` | — | the monitor read failed |
| `sync_state` | — | the monitor read failed |
| `ts_lock` | 0/1 | the monitor read failed |
| `unlock_detected` | 0/1 | the monitor read failed |
| `rf_level_mdbm` | milli-dBm | the monitor read failed |
| `snr_mdb` | milli-dB | the monitor read failed |
| `carrier_offset_hz` | Hz | the monitor read failed |
| `sampling_offset` | ppm | the monitor read failed |
| `pre_bit_err` | count | the counter is not available |
| `pre_bit_cnt` | count | the counter is not available |
| `post_bit_err` | count | the counter is not available |
| `post_bit_cnt` | count | the counter is not available |
| `block_err` | count | the counter is not available |
| `block_cnt` | count | the counter is not available |
| `packet_errors` | count | the monitor read failed |

`bandwidth_khz` is in kHz and not MHz because the driver's bandwidth enum
matches MHz except for 1.7 MHz, which it encodes as `1`.

## Where the values come from

A sysfs read never talks to the chip: it copies a snapshot the status path
publishes. The monitors behind the snapshot cost SPI transactions, so they are
refreshed at most once every 200 ms, from the status read the frontend thread
makes anyway. A snapshot is therefore up to 200 ms old, the same age the
debugfs `status` files have.

While a tune runs the measurements are `na` and `tuning` is `1`: the values
belong to the mux the tuner is leaving, and a consumer polling `ts_lock`
every two seconds must not see the old lock on the new frequency. The counters
read `na` for the same reason.

With the frontend closed the snapshot stops moving: `state` keeps the last
value and `snapshot_seq` stops changing, which is how a consumer tells a live
snapshot from a frozen one.

`snapshot_seq` moves on every refresh and on every tune transition. A consumer
that needs a consistent set of values reads it, then the attributes, then it
again, and retries when it moved.

## What is not here

The heavy diagnostics stay in [debugfs](debugfs.md): `status`, `chip_id`,
`regs`, `lna_thrs`, `iqcap`, `cpucmd`, `ts`, `tsraw`. They read many
registers, some write to the hardware, and root-only is right for them.

The transport stream counters (`feed_count`, `pkts`, `overflow`, …) are still
in `cxd2880_spi/<device>/ts`; they move to a `cxd2880_ts` group on the same
device in a later change.

The attribute names, their units and the `na` convention are a user-space
interface: once a release ships them they cannot change. A consumer that does
not know `status_version` should refuse the group instead of guessing.
