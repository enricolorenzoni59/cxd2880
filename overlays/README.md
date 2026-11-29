# Device tree overlays

Raspberry Pi OS ships the `rpi-tv` overlay for one HAT on SPI0 CE0: 50 MHz
clock limit and the userspace SPI device disabled on that chip select. The HAT
EEPROM can load it automatically — that is the normal single-HAT setup.
[Upstream overlay][rpi-tv], [configuration guide][config]

This directory adds two overlay sources with the same 50 MHz limit, for the
cases the stock overlay does not cover.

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

## Which adapter is which

Both overlays set `sony,dvb-adapter-nr`: `tv-hat-spi0` asks for
`/dev/dvb/adapter0`, `tv-hat-spi1` for `adapter1`. Without that property the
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
apply to the Pi 4 and earlier. On the Pi 5 the SPI controllers live behind RP1
and the labels differ: use the stock `rpi-tv` overlay for one HAT on SPI0, and
treat the SPI1 overlay as untested there.

[rpi-tv]: https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm/boot/dts/overlays/rpi-tv-overlay.dts
[config]: https://www.raspberrypi.com/documentation/computers/configuration.html
[params]: https://github.com/raspberrypi/firmware/blob/master/boot/overlays/README
