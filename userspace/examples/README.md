# Third-party example

`stream.c` is the smallest useful program built on `libcxd2880`: it opens one
spidev tuner, tunes a frequency, reads MPEG-TS packets and writes them to a
file or stdout. It includes only `<cxd2880.h>` and links only `-lcxd2880`; it
does not use the demo CLI or any internal header.

## Build against an installed library

With `libcxd2880` installed under the default prefix:

```sh
make
```

The Makefile asks `pkg-config` for the flags. A non-default prefix or a staged
package tree works the same way:

```sh
make PKG_CONFIG_PATH=/tmp/stage/usr/local/lib/pkgconfig
```

If pkg-config is not usable, pass the two variables explicitly:

```sh
make CXD2880_CFLAGS=-I/tmp/stage/usr/local/include \
     CXD2880_LIBS="-L/tmp/stage/usr/local/lib -lcxd2880"
```

The same two commands are what a build system should do after packaging:
compile against `cxd2880.h`, link against `libcxd2880`, and at run time find
the shared object through the normal loader path or an rpath.

## Run

```sh
# write five seconds of the DVB-T mux at 602 MHz to a file
./stream -s t -t 5 /dev/spidev1.0 602M capture.ts

# DVB-T2, data PLP 0, stream to a pipe
./stream -s t2 -p 0 spi1.0 608M | ffplay -
```

`BUS` accepts a full node or the `spiB.C` shorthand. `FREQUENCY` accepts raw
Hz or an `M`/`MHz` suffix. With no `FILE`, the transport stream goes to stdout
and messages go to stderr, so the program composes with any MPEG-TS consumer.

Check a capture at the packet level with the hardware test helper:

```sh
./stream -s t -t 5 /dev/spidev1.0 602M | \
  python3 ../tests/hw/check_stream.py
```

## Error handling

The example returns 0 on a clean stop, 1 on a runtime error (open, tune, read,
write) and 2 on a usage error. `cxd2880_open()` verifies the chip ID,
`cxd2880_tune()` returns a negative errno on failure and `cxd2880_read_ts()`
returns 0 on timeout or a negative errno on a transport error.
`cxd2880_strerror()` turns those codes into the message printed on stderr.
`cxd2880_close()` is called on every path after a successful open and puts the
tuner to sleep before closing the descriptor. `SIGINT` and `SIGTERM` stop the
loop after the current read; `SIGPIPE` is ignored so a closed consumer becomes
a normal write error instead of killing the process.

## Permissions and platform

The process needs read/write access to `/dev/spidevB.C`; install the udev rule
and add the user to the `spi` group, as described in the main
[README](../README.md#freeing-a-tuner-from-the-kernel-driver). A tuner bound to
the kernel `cxd2880` driver does not appear as spidev. The library and this
example build on macOS. The example itself only opens a spidev path, so its
hardware access there returns `ENOTSUP`; use the CLI or the library with
`--bus ch347` for a CH347 USB-SPI bridge on either platform, as described in
the [main README](../README.md#ch347-usb-spi-linux-and-macos).
