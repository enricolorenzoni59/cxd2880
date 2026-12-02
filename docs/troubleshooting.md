# Troubleshooting

## There is no frontend at all

The driver did not attach, or another module owns the chip.

```sh
lsmod | grep cxd2880
dmesg | grep -iE 'cxd2880|spi'
ls /dev/dvb/adapter*/
```

- `cxd2880` missing and `dmesg` shows nothing: the overlay is not loaded. For
  a HAT on SPI0 the line in `/boot/firmware/config.txt` is `dtoverlay=rpi-tv`
  (the stock overlay, as in [install](install.md)); reboot and check
  `dmesg | grep -i cxd`.
- `cxd2880` present but the frontend is not: look for "chip id invalid" in
  `dmesg`. That is a wiring or supply problem, not a driver one.
- The in-tree driver is still loaded (`modinfo -n cxd2880` points under
  `/lib/modules/<version>/kernel/drivers/media/`): the DKMS package was not
  installed, or was installed for a different kernel. See below.

## DKMS installed the package but the old module still loads

`dpkg -l cxd2880-kmod-dkms` says installed, yet `modinfo -n cxd2880` returns
the bundled path. DKMS drops its build into `updates/`, and `depmod` has to
have run for that to win:

```sh
dkms status -m cxd2880-kmod
sudo depmod -a "$(uname -r)"
modinfo -n cxd2880
```

If `dkms status` shows the module as `built` but not `installed`, the install
step failed; the reason is in `/var/lib/dkms/cxd2880-kmod/<version>/build/make.log`.

## DKMS build failure

```sh
dkms status -m cxd2880-kmod
sudo dkms build -m cxd2880-kmod -v <version> -k "$(uname -r)" --force
```

The usual causes are missing headers (`sudo apt install
linux-headers-$(uname -r)`) and a kernel older than 6.6. The package keeps the
previous version when an install fails, so removing the broken version is
enough to get back to a working module:

```sh
sudo dkms remove -m cxd2880-kmod -v <broken-version> --all
sudo depmod -a "$(uname -r)"
```

## `make install` refuses the module

```
refusing to install: vermagic ... does not match ...
```

`make` and `make install` each start from the running kernel: repeat the same
`KDIR` on both, and build before installing. For a tree that does not record
`include/config/kernel.release`, pass `KVER` to both.

## `/dev/dvb/adapterN` points at the other HAT

Two HATs used to swap numbers across a reload: the DVB core assigned the lowest
free number in probe order. Since 1.4.1+rebuild.3 the driver asks for a
specific one — `spi0.0` is `adapter0`, `spi1.0` is `adapter1`, from the
`sony,dvb-adapter-nr` property in the overlays or the SPI bus number when the
property is absent.

After upgrading from an older package the swap can therefore happen **once**,
in either direction; check which aerial tvheadend (or any script) now sees on
each adapter and leave it alone from then on. `dmesg | grep 'adapter number
requested'` says what the driver asked for, and `readlink -f
/sys/class/dvb/dvb0.frontend0/device` which SPI device it got.

If you want the old behaviour back, `modprobe cxd2880_spi adapter_nr=-1`.

## Seeing every tune in `dmesg`

The driver does not log successful tunes by default: Tvheadend tunes
continuously while it scans, and one line per tune used to push everything
else out of the ring buffer. A failed tune is always logged
(`cxd2880 spi0.0: tune failed ...`).

To see each tune, lock and status race, set `tune_log`:

```sh
echo 1 | sudo tee /sys/module/cxd2880/parameters/tune_log   # now
echo 0 | sudo tee /sys/module/cxd2880/parameters/tune_log   # back to quiet
sudo modprobe cxd2880 tune_log=1                            # from load
```

The lines then come at info level, tagged with the SPI device:

```
cxd2880 spi0.0: sys:16 freq:546000000 bw:8
cxd2880 spi0.0: tune result 0
cxd2880 spi0.0: sys:3 waits for its tune, tuned to 2
```

The last one is a status read that fell between Tvheadend's
`DTV_DELIVERY_SYSTEM` and its `DTV_TUNE`: it reports no lock and is not an
error. On a kernel with `CONFIG_DYNAMIC_DEBUG` the same messages are also
`dev_dbg` callsites; Raspberry Pi OS builds without it, so there `tune_log`
is the only switch. Leave it off on a scanning host.

## Tvheadend freezes for a second when a CXD2880 tunes

Older builds held the frontend semaphore during the roughly one-second
AGC settling wait. Tvheadend polls frontend status under its global lock, so
a poll queued on that semaphore could pause the server.

The current driver schedules the second hardware phase through the DVB
frontend thread. During the settling interval, `FE_READ_STATUS` reports no
lock, `FE_GET_PROPERTY` reports unavailable statistics, and debugfs
`status_fast` reports `tuning=1`. The hardware still gets its settling time.
A new request arriving in that interval is queued, and only the most recent
request runs once the current hardware sequence completes.

If the server still stalls, measure `FE_READ_STATUS` and `FE_GET_PROPERTY`
while changing muxes. Identify the installed version using
`modinfo -F cxd2880_kmod_git cxd2880`.

## Lock but no picture

`dvb-fe-tool -m` reports a lock, the transport stream is empty.

```sh
cat /sys/kernel/debug/cxd2880_spi/spi0.0/ts
```

- `feed_count=0`: nobody opened a demux feed; the adapter only reads when a
  service is streaming.
- `read_err` or `info_err` growing: the TS buffer over SPI is failing; check
  the SPI clock first (`dmesg | grep "SPI max frequency"`), then cabling.
- `overflow` growing: the reader does not keep up. A warning is normal on a
  busy multiplex at low SPI clocks; a burst means the bus is shared with
  something slow.
- `pkts` growing but the stream is still empty: the demux is filtering; check
  the service and the PIDs. `tsraw` shows what the chip actually sent.

## Debugfs read fails or returns `err=`

The files take the same SPI lock as the frontend: a failing read is usually a
bus problem, and `err=-5` (`EIO`) means the transfer failed. `status` is
limited to one read every 200 ms per device and returns `EINTR` when a signal
interrupts the wait; nothing else is rate limited.
