# Architecture

Two modules, one chip. `cxd2880` owns the tuner and demodulator, `cxd2880-spi`
owns the DVB adapter and the transport-stream reader; the adapter passes its
SPI lock and device to the frontend, and `cxd2880-spi` depends on the symbols
of `cxd2880` (`KBUILD_EXTRA_SYMBOLS` in the Makefile).

```
userspace (Tvheadend, dvb-fe-tool)
   │  DVBv5 properties and statistics
   ▼
cxd2880-spi.ko ── dvb_adapter, dvb_demux, dmxdev
   │                └── kthread: reads packets, feeds dvb_dmx_swfilter
   │  attach(fe ops, spi_mutex)
   ▼
cxd2880.ko ── cxd2880_top.c        frontend ops, debugfs, BER sampling
              cxd2880_integ.c      chip bring-up and TS configuration
              cxd2880_tnrdmd*.c    tuner and demodulator control, monitors
              cxd2880_io.c         register I/O with a per-target bank
              cxd2880_devio_spi.c  register transactions over SPI
              cxd2880_spi_device.c spi_sync and spi_write_then_read
   │
   ▼
SPI bus → CXD2880 → antenna
```

The same `kmod/cxd2880_*.c` core also builds as the userspace `libcxd2880`,
with a spidev or CH347 USB-SPI transport in place of the kernel modules; see
[features](features.md#userspace-backend).

## Register access

Everything reaches the chip through `struct cxd2880_io`: a target
(`CXD2880_IO_TGT_SYS` or `CXD2880_IO_TGT_DMD`), a bank select, and then reads
or writes at an offset. `cxd2880_io.c` keeps the selected target and bank and
only rewrites them when they change, which is why the debugfs `regs` file
selects its own bank on every request instead of relying on what the driver
left behind.

`spi_mutex`, owned by the adapter and handed to the frontend at attach,
serialises register access between the frontend calls and the debugfs files
that touch the chip (`chip_id`, `regs`, `lna_thrs`, `status`, `iqcap`,
`cpucmd`). The adapter's `ts` and `tsraw` belong to the transport-stream path
and use their own lock.

## Frontend lifetime

`cxd2880_attach()` allocates one `struct cxd2880_priv` per SPI device, checks
the chip ID and creates the debugfs directory. The first `init` builds the
tuner state with `cxd2880_tnrdmd_create()`; tuning, sleeping and waking keep
that state, so several HATs never share anything.

`get_frontend` reads the monitors, which read registers: they are the most
expensive calls in the driver and the reason the debugfs `status` file has a
per-device slot of one read every 200 ms, and why `status_fast` exists.

## Transport stream

On the first feed the adapter starts a kthread that asks the chip how many
packets are ready, reads them in blocks of at most `MAX_TRANS_PKT` (300) and
passes each block to `dvb_dmx_swfilter()`. Anything without a `0x47` sync byte
is dropped there; the debugfs `tsraw` file captures the bytes before that
point, and `ts` reports the thread's counters.

## Published interfaces

Two read-only sysfs groups hang off the SPI device: `cxd2880/` with the 22
status values, and `cxd2880_ts/` with the nine transport-stream counters. The
`cxd2880/` group is a cached snapshot: the status path publishes it at most
once every 200 ms, and a read copies that snapshot rather than issuing SPI
transactions. The adapter owns `cxd2880_ts/` and reads its own locked
counters. Neither needs root or a debugfs mount; formats are in
[sysfs](sysfs.md).

Debugfs remains for diagnostics that read many registers or write to the
hardware: `status` and `status_fast` share the same 200 ms slot, while
`chip_id`, `regs`, `lna_thrs`, `iqcap`, `cpucmd`, `ts` and `tsraw` are
diagnostic entry points. See [debugfs](debugfs.md).

## Build stamps

Both modules carry `MODULE_VERSION` and `MODULE_INFO(cxd2880_kmod_git, ...)`
from `CXD2880_KMOD_GIT`, set by the top-level Makefile from `git describe`.
`make install` refuses a module whose vermagic does not match the tree it was
built against, which is what keeps a stale build from landing in
`/lib/modules`.
