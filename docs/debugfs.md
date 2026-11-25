# Debugfs interface

For each attached TV HAT the driver creates
`/sys/kernel/debug/cxd2880/<spi device>/`, for example
`/sys/kernel/debug/cxd2880/spi0.0/`. The files are root-only and take the same
SPI lock as the frontend.

| File | Mode | Contents |
|---|---|---|
| `chip_id` | `0444` | `raw=0xXX valid=V`: the chip ID register, reread from SYS bank `0x00`, register `0xfd`. |
| `regs` | `0600` | Raw register reads and writes. Write `<sys\|dmd> <bank> <addr> <len>`, then read the dump from the same open file; `len` is 1–256 and `addr + len` must stay inside the bank. Prefix `w` and supply up to 16 bytes in place of the length to write registers. |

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
