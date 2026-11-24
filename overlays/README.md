# Device tree overlays

Raspberry Pi OS ships a `tv-hat` overlay that enables SPI0 with 50 MHz. These
two are the same thing with an explicit name, plus the SPI1 variant for a second
CXD2880.

```bash
sudo apt install device-tree-compiler
make -C overlays install        # or: dtc -@ -I dts -O dtb -o tv-hat-spi0.dtbo tv-hat-spi0.dts
```

`/boot/firmware/config.txt`:

```
dtparam=spi=on
dtoverlay=tv-hat-spi0
```

Second HAT on SPI1 (GPIO 16-21, CS0 on GPIO 18 by default):

```
dtoverlay=spi1-1cs
dtoverlay=tv-hat-spi1
```

The SPI frequency is in the overlay (`spi-max-frequency = <50000000>`), and the
driver uses what the device tree says: this fork does not override it with the
55 MHz the in-tree driver used to hardcode.

Pinout used by the two-HAT board is in the commit that added the second overlay
and in the notes of the original project; the only non-standard part is CS:
some boards route HAT2 CS to pin 22 instead of 24, which is why
`dtoverlay=spi1-1cs,cs0_pin=16` exists (see `dtoverlay -h spi1-1cs`).
