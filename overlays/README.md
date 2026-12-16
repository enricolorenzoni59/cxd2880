# Device tree overlays

Raspberry Pi OS ships the `rpi-tv` overlay for one HAT on SPI0 CE0: 50 MHz
clock limit and the userspace SPI device disabled on that chip select. The HAT
EEPROM can load it automatically — that is the normal single-HAT setup.
[Upstream overlay][rpi-tv], [configuration guide][config]

This directory adds overlay sources with the same 50 MHz limit, for the cases
the stock overlay does not cover, and DMA for SPI6 on the Pi 4.

```sh
sudo apt install device-tree-compiler
sudo make -C overlays install
```

The default destination is `/boot/firmware/overlays`; set `OVERLAY_DIR` if the
boot partition is elsewhere. The `cxd2880` driver reads the clock limit from
`spi-max-frequency` and clamps it to what the controller allows.

## Second HAT on SPI1

Keep the first HAT on the stock overlay and add these lines to
`/boot/firmware/config.txt`:

```ini
dtoverlay=spi1-1cs,cs0_spidev=off
dtoverlay=tv-hat-spi1
```

This uses GPIO19–21 for SPI1 and GPIO18 for chip select. If the wiring uses
GPIO16 instead, add `cs0_pin=16` to the `spi1-1cs` line; the overlay parameter
takes BCM GPIO numbers. Each HAT gets its own driver state, so the adapters are
numbered independently.
[Overlay parameters][params]

## Second HAT on SPI6 with DMA (Raspberry Pi 4, recommended)

On the Pi 4, SPI6 drives the same pins as SPI1 (GPIO18 chip select, GPIO19–21),
so the wiring above works unchanged, on a full SPI controller instead of the
auxiliary one. The stock device tree gives SPI6 no DMA channels; `spi6-dma`
adds them (DREQ 23 for TX and 27 for RX, BCM2711 ARM Peripherals, 4.2.1.3).
Use these lines instead of the two SPI1 ones:

```ini
dtoverlay=spi6-1cs,cs0_spidev=off
dtoverlay=spi6-dma
dtoverlay=tv-hat-spi6
```

For the userspace driver, leave out `tv-hat-spi6` and `cs0_spidev=off`: the
tuner is then `/dev/spidev6.0` (`--bus spi6.0`). `cs0_pin=16` works here as
with SPI1. The kernel log must not say `fe204c00.spi: ... not using dma mode`,
and `/sys/bus/platform/devices/fe204c00.spi/dma:rx` must exist.

Measured on `rpi251` on 2026-12-15 with the userspace driver, the whole 19.3
Mbit/s DVB-T mux at 498 MHz for 20 s, same tuner and wiring:

| Bus | SPI interrupts | Bad sync |
|---|---|---|
| SPI1 (auxiliary) | about 202,000/s | 0 |
| SPI6 without DMA | about 19,000/s | 0 |
| SPI6 with DMA | 2/s, plus 17,000–32,000/s DMA completions | 0 |

With DMA the load moves to the completion interrupts of two DMA channels of
SPI6's own, separate from SPI0's, so the two tuners can be kept on different
CPUs. Both tuners streamed together with 0 bad sync (SPI0 13.2 Mbit/s, SPI6
19.1 Mbit/s). SPI0 and SPI6 share one SPI interrupt line, nearly idle with
DMA. Not measured yet: a mux above the 27 Mbit/s where SPI1 saturates.

The kernel driver on SPI6 with `tv-hat-spi6` and `spi6-dma` was validated on
`rpi251` after #175 merged: 120 s at 602 MHz DVB-T (19.5 Mbit/s) with the fork
DKMS module, adapter1, chip `0x6a`, DMA on `dma0chan3`/`dma0chan4`, 0 transport
or continuity errors and 0 kernel warnings. The kernel's bundled non-fork
`cxd2880` module also attaches through this overlay, but it ignores
`sony,dvb-adapter-nr` and lacks the fork debugfs/sysfs interfaces.

## Which adapter is which

The TV HAT overlays set `sony,dvb-adapter-nr`: `tv-hat-spi0` asks for
`/dev/dvb/adapter0`, `tv-hat-spi1` and `tv-hat-spi6` for `adapter1`. Without that property the
driver asks for the SPI bus number, which gives the same mapping, but the
property makes it explicit and lets an overlay choose a different number:

```dts
sony,dvb-adapter-nr = <2>;
```

The number only takes effect if it is free; when it is taken the DVB core falls
back to the lowest free one. `adapter_nr=` on the module command line still
overrides both, and with it the old "lowest free" behaviour comes back.

## Explicit SPI0 overlay

`tv-hat-spi0` adds a tuner on SPI0 CE0 for the case where the device tree leaves
that chip select free and the HAT is configured by hand. For a normal
single-HAT installation use the stock `rpi-tv` overlay instead.

## Raspberry Pi 5

These sources target the BCM2835 SPI controllers (`&spi0`, `&spi1`), so they
apply to the Pi 4 and earlier; `tv-hat-spi6` and `spi6-dma` need the BCM2711
of the Pi 4. On the Pi 5 the SPI controllers live behind RP1
and the labels differ: use the stock `rpi-tv` overlay for one HAT on SPI0, and
treat the SPI1 overlay as untested there.

[rpi-tv]: https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm/boot/dts/overlays/rpi-tv-overlay.dts
[config]: https://www.raspberrypi.com/documentation/computers/configuration.html
[params]: https://github.com/raspberrypi/firmware/blob/master/boot/overlays/README
