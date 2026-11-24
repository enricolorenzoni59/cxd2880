# Device tree overlays

Raspberry Pi OS ships the `rpi-tv` overlay for one HAT on SPI0 CE0. It sets
the clock limit to 50 MHz and disables the userspace SPI device on that chip
select. The HAT EEPROM can load the overlay automatically.
[Raspberry Pi overlay][rpi-tv], [Raspberry Pi configuration guide][config]

The fork includes two overlay sources with an explicit 50 MHz limit. To build
and install them, run the following from the repository checkout.

```sh
sudo apt install device-tree-compiler
sudo make -C overlays install
```

The default destination is `/boot/firmware/overlays`. Set `OVERLAY_DIR` if
your boot partition uses another path.

## Second HAT on SPI1

Keep the SPI0 HAT configured and add these lines to
`/boot/firmware/config.txt`.

```ini
dtoverlay=spi1-1cs,cs0_spidev=off
dtoverlay=tv-hat-spi1
```

This uses GPIO19–21 for SPI1 and GPIO18 for CE0. If your wiring uses GPIO16
for chip select, add `cs0_pin=16` to the `spi1-1cs` line. The wiring assigns
the chip select. The overlay parameter takes BCM GPIO numbers.
[Raspberry Pi overlay parameters][params]

## Explicit SPI0 overlay

`tv-hat-spi0` also adds a tuner on SPI0 CE0. Use it only if the device tree
leaves that chip select available and you are configuring the HAT manually.
For a normal single-HAT installation, use the stock `rpi-tv` overlay.

The fork uses the clock limit supplied by the device tree. When `adapter_nr`
is unset, it prefers the SPI bus number and falls back to a free DVB adapter
number if needed.

[rpi-tv]: https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm/boot/dts/overlays/rpi-tv-overlay.dts
[config]: https://www.raspberrypi.com/documentation/computers/configuration.html
[params]: https://github.com/raspberrypi/firmware/blob/master/boot/overlays/README
