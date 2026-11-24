# cxd2880

Out-of-tree build of the Sony CXD2880 DVB-T2/T driver for the **Raspberry Pi TV HAT**,
with a few fixes over the in-tree copy and a debugfs interface that exposes the
tuner monitors.

Unofficial. Not affiliated with Sony. The demodulator code is Sony's, GPL-2.0;
see [NOTICE](NOTICE) for what this fork changes and why.

## Install (Raspberry Pi OS, DKMS package)

The package contains the sources and a `dkms.conf`: the module is built on your
Pi against your running kernel, and rebuilt automatically after a kernel update.

```bash
sudo apt update
sudo apt install dkms linux-headers-$(uname -r)

# download the latest .deb from the Releases page, then:
sudo apt install ./cxd2880-kmod-dkms_*_all.deb
```

Releases are tagged `v1.4.1-azc.N` and the package version carries the commit it
was built from (`1.4.1+azc.29.ge5f193f`), so a newer commit always sorts higher
and `apt` upgrades the package instead of refusing it as a downgrade.

Enable the HAT in `/boot/firmware/config.txt`, if it is not already:

```
dtparam=spi=on
dtoverlay=tv-hat-spi0
```

then reboot. Check that the fork is the module in use:

```bash
modinfo -F cxd2880_kmod_git cxd2880     # build stamp, e.g. 1.4.1+azc.18.g9ed06ea
dkms status                             # cxd2880-kmod/<version>, <kernel>: installed
dmesg | grep cxd2880                    # chip id register 0xfd raw=0x6a
ls /dev/dvb/adapter0
```

Two HATs: use `dtoverlay=spi1-1cs` plus the `tv-hat-spi1` overlay from
`overlays/`, see [overlays/README.md](overlays/README.md).

## Build without the package

```bash
git clone https://github.com/enricolorenzoni59/cxd2880
cd cxd2880
make                                  # kernel headers of the running kernel
sudo make install                     # /lib/modules/$(uname -r)/updates/
sudo modprobe -r cxd2880_spi cxd2880; sudo modprobe cxd2880_spi
```

`make KDIR=/lib/modules/<version>/build` builds for another kernel,
`make DESTDIR=/tmp/stage install` stages instead of installing.

## Monitors

`/sys/kernel/debug/cxd2880/<spi-device>/` (root, or anyone for the read-only files):

| file | content |
|---|---|
| `status` | lock state, RF level, SNR, BER/PER, carrier offset, TPS/L1/PLP, SFN echo, channel state |
| `status_fast` | the cheap counters only, safe to poll at 1 Hz |
| `chip_id` | raw chip id register |
| `regs` | register read/write, **write side can leave the chip wedged until power cycle** |
| `ts`, `tsraw` | TS packet counters, raw TS bytes |
| `iqcap` | I/Q sample capture from the undocumented monitor |
| `cpucmd` | internal CPU command mailbox (experimental) |
| `lna_thrs` | LNA thresholds |

Both `status` and `status_fast` start with `status_version=1`, `ts` with
`ts_version=1`. The read-only files are `0444`, but reading them still needs
access to the mount: systemd mounts debugfs `0750 root:sudo`, so either the
reader is in `sudo`, the mount is remounted with `mode=0755`, or the files are
bind-mounted (a container does not see the host's debugfs by default). The format is documented in the header of `kmod/cxd2880_top.c`
and changes only with that version number.

## Differences from the in-tree driver

Correctness fixes, all reproducible with `git log`:

- carrier offset sign for negative offsets (DVB-T and DVB-T2);
- no `static` frontend state in `cxd2880_attach()`, so two HATs cannot
  overwrite each other;
- the TS thread only exits on `kthread_stop()`, not on the first SPI error
  (use-after-free);
- the SPI clock comes from the device tree instead of a hardcoded 55 MHz;
- adapter numbers follow the SPI bus, not the probe order;
- DVBv5 error counters are refreshed on `FE_GET_PROPERTY`, not only on
  `FE_READ_STATUS`, so `dvbv5-zap -m` and NeumoDVB see the BER;
- `kzalloc()` instead of `kzalloc_obj()`, so one source builds on 6.6 .. 6.18.

Plus the debugfs layer above, which upstream does not have.

The first three are also on their way to linux-media; if they land, use the
in-tree driver and keep this fork only for the monitors.

## License

GPL-2.0. Sony Semiconductor Solutions Corporation holds the copyright of the
driver; the changes are under the same license.
