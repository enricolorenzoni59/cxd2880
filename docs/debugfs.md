# Debugfs interface

For each attached TV HAT the driver creates
`/sys/kernel/debug/cxd2880/<spi device>/`, for example
`/sys/kernel/debug/cxd2880/spi0.0/`. The files are root-only and take the same
SPI lock as the frontend.

| File | Mode | Contents |
|---|---|---|
| `chip_id` | `0444` | `raw=0xXX valid=V`: the chip ID register, reread from SYS bank `0x00`, register `0xfd`. |
| `regs` | `0600` | Raw register reads. Write `<sys\|dmd> <bank> <addr> <len>`, then read the dump from the same open file. `len` is 1–256 and `addr + len` must stay inside the bank. |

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
