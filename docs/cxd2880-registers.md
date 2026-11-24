# CXD2880 register reference

This catalog covers the monitor registers decoded by this fork and the
upstream controls they rely on. The baseline is the [Linux source imported by
the fork][linux]. The source also contains initialization and tuning tables
whose individual fields are largely undocumented.

Addresses use `target bank:offset`, with inclusive ranges. `SYS` and `DMD`
are separate address spaces. Offset `0x00` selects the bank for the target.
The fork decodes two-byte monitor words most significant byte first unless
indicated otherwise. The binary `iqcap` file has its own little-endian format.

## Registers used by upstream Linux

| Address | Access | Meaning in the Linux driver |
|---|---|---|
| SYS `00:fd` | Read | Chip ID. The driver recognizes `0x62` (ES1.0x) and `0x6a` (ES1.11). [Probe code][core] |
| DMD `00:10` | Write | The RF level monitor sets this to `0x01` before the command and restores `0x00` on the success path. [RF monitor][common] |
| SYS `10:5b–5c` | Write | CPU command mailbox. Linux writes `80 00` to request RF level. [RF monitor][common] |
| SYS `1a:11–12` | Read | RF result in the top 11 bits, signed, scaled by 125 mdBm per count. [RF monitor][common] |
| SYS `1a:15–16` | Read | CPU status, a 16-bit word. The RF monitor requires both bytes to be zero. [CPU status monitor][common] |
| DMD `00:21` | Write | Tuner access gate. Linux toggles it around several tuner sequences in the upper banks. The fork also reads and restores it around its AGC measurement. [Tuner sequences][core] |
| DMD `*:01` | Write | Monitor freeze (`0x01`) and unfreeze (`0x00`) in the upstream helpers, with no bank selection in the unfreeze helper. [Freeze code][core], [unfreeze helper][header] |
| SYS `12:10–9f`, `13:10–cf` | Write | Six-byte LNA table entries for air and cable respectively. `lna_thrs` changes only the first two bytes of each of the 24 air entries. [RF initialization][core] |
| DMD `00:50–90` | Write | TS PID filter control and up to 32 two-byte slots. [SPI bridge][spi] |
| DMD `0d:10`, `0d:13–14`, `0d:1b–20` | Read | DVB-T sync and TS lock, SNR, mode/guard, spectrum sense and carrier offset. [DVB-T monitors][dvbt] |
| DMD `0d:21–25`, `04:60–64` | Read | DVB-T sampling offset measurement and reference rate. [DVB-T monitors][dvbt] |
| DMD `0d:26–28`, `0d:29–2f`, `11:d5` | Read | DVB-T packet errors, TPS payload and TPS cell ID validity. [DVB-T monitors][dvbt] |
| DMD `10:22–23`, `10:39`, `10:6f`, `0d:15–1a`, `10:5c`, `10:60` | Read | DVB-T pre- and post-correction bit error and block error counters, validity and measurement windows. [Frontend stats][frontend] |
| DMD `0b:10`, `0b:13–14`, `0b:1d–22`, `0b:2f–33` | Read | DVB-T2 sync and TS lock, SNR, OFDM parameters and profile, spectrum sense and carrier offset. [DVB-T2 monitors][dvbt2] |
| DMD `0b:34–38`, `04:10–14`, `0b:39–3b` | Read | DVB-T2 sampling offset measurement and reference rate, and packet errors. [DVB-T2 monitors][dvbt2] |
| DMD `0b:61–85`, `0b:86–95`, `0b:c1–ff`, `0c:10–d0` | Read | DVB-T2 L1-pre (including version), L1-post, data PLP count and IDs. The PLP list can continue in bank `0c`. [DVB-T2 monitors][dvbt2] |
| DMD `0b:96–a9`, `0b:a9–bc`, `0b:b6`, `0b:c0` | Read | DVB-T2 active data/common PLP descriptors, common PLP presence and data PLP error. [DVB-T2 monitors][dvbt2] |
| DMD `0b:42–4f`, `0b:51–5e` | Read | DVB-T2 baseband headers for the data and common PLPs. [DVB-T2 monitors][dvbt2] |
| DMD `0b:5f`, `22:16` | Read / write | DVB-T2 L1 change indication. The upstream helper acknowledges a set indication by writing `0x01` to `22:16`. The fork's `status` reads the indication and leaves the flag set. [DVB-T2 monitors][dvbt2] |
| DMD `0b:3c–40`, `0b:15–1a`, `0b:9d`, `0b:a0`, `20:6f`, `20:72`, `24:dc` | Read | DVB-T2 bit and block error counters, code parameters and measurement windows. [Frontend stats][frontend] |

## Registers measured by the fork

The names and decoding below come from the fork's signal experiments. Echo
and channel-variation fields in `status` require TS lock. The quality words
are emitted whenever the frontend is active and should be interpreted only
for DVB-T with TS lock.

| Address | Field or use | Interpretation and evidence |
|---|---|---|
| DMD `14:58` | `chan_state` and historical alias `gain_code` | DVB-T channel state. Common readings were `0x28` and `0x30` across different SNRs, with other values under short, phase-dependent echoes. The dependencies point to a demodulator state. The internal definition is unknown. [Channel monitors][channel] |
| DMD `12:63–64` | DVB-T `echo_delay_raw`, `echo_present`, `echo_delay_samples` | Signed 14-bit delay of the strongest observed echo, in elementary sample periods (7/64 µs at 8 MHz). `0x1fff` in the low 14 bits means no echo. Synthetic positive and negative delays matched exactly in an 8K test. [Channel monitors][channel] |
| DMD `10:49–4a` | DVB-T `echo_spread_samples` | Unsigned, echo-related estimate. It tracked echo delay in the synthetic test. The calculation and its behavior with multiple echoes are unknown. [Channel monitors][channel] |
| DMD `15:d0–d1` | DVB-T `echo_level_raw` | Response rose with echo amplitude at fixed delay and also depended on delay. Units and calibration are unknown. [Channel monitors][channel] |
| DMD `10:50–51` | DVB-T `cfo_int_carriers` | Signed 11-bit integer carrier offset in carrier spacings. Synthetic offsets of −2, −8 and −26 matched the decoding. [Channel monitors][channel] |
| DMD `10:e9` | DVB-T `timing_err_raw` | Printed as a signed byte. It tracked sampling-rate changes in the lab but wrapped on live SFN signals. It may be part of a wider value. [Channel monitors][channel] |
| DMD `14:3e–3f` | DVB-T `chan_var_raw` | Signed 15-bit channel variation indicator. A rotating −10 dB echo raised the value with rotation frequency. Lower SNR reduced it and could move it below zero. Scale and exact meaning are unknown. [Variation experiment][variation] |
| DMD `2b:d8–d9` | DVB-T2 `echo_delay_raw`, `echo_present`, `echo_delay_samples` | Signed 14-bit delay in the same elementary sample periods as DVB-T. `0x3fff` in the low 14 bits means no echo. Synthetic delays matched within one sample. A live 32K mux yielded a magnitude of 181.1 µs versus 181.0 µs on a separate receiver. [DVB-T2 echo experiment][echo-t2] |
| DMD `2a:d1–d2` | DVB-T2 `echo_level_raw` | Grew with echo level at fixed delay and was near zero for a 10 µs echo in the reported setup. Units and calibration are unknown. [DVB-T2 echo experiment][echo-t2] |
| DMD `63:86–87`, `63:89–8a` | `err63_86_word`, `err63_89_word` and high-byte fields `err63_86`, `err63_89` | DVB-T quality estimates. Both rose as SNR fell in a controlled sweep. The second also rose with an echo at constant level. The underlying estimators are unknown. [Initial survey][quality], [word decoding][channel] |
| DMD `e1:1a–1b` | `agc_gain_raw` | Tuner AGC candidate behind upstream gate `DMD 00:21` bit 0. The high byte rose as input power fell and saturated near −83 dBm in one sweep. The low byte and physical scaling are unknown. [Channel monitors][channel] |
| DMD `1b:45–48` | `iqcap` | Two signed 12-bit values interpreted as I and Q. Distributions and sample-to-sample changes were consistent with time-domain OFDM baseband. The exact point in the receive chain and the hardware sample cadence are unknown. [I/Q experiment][iq] |
| SYS `1a:10–2f` | `cpucmd` response snapshot | Fork extension around the upstream CPU mailbox. The known RF level and CPU status bytes are listed above. The other bytes and command meanings are undetermined here. [Mailbox experiment][cpu] |

[linux]: https://github.com/torvalds/linux/tree/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880
[core]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_tnrdmd.c
[header]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_tnrdmd.h
[common]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_tnrdmd_mon.c
[dvbt]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_tnrdmd_dvbt_mon.c
[dvbt2]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_tnrdmd_dvbt2_mon.c
[frontend]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880/cxd2880_top.c
[spi]: https://github.com/torvalds/linux/blob/e5cdd34b5f74/drivers/media/spi/cxd2880-spi.c
[channel]: https://github.com/enricolorenzoni59/cxd2880/commit/e29b3991b0d30b0f069e6bcf21183c48f9185dc8
[variation]: https://github.com/enricolorenzoni59/cxd2880/commit/526553da7816e4143ec3913602c1c5a21e47a0e0
[echo-t2]: https://github.com/enricolorenzoni59/cxd2880/commit/0a104cf4fa2fae3650eed3995ce623449236b57c
[quality]: https://github.com/enricolorenzoni59/cxd2880/commit/aa2f8e33925ae46d534d7a337cdf59c23287136d
[iq]: https://github.com/enricolorenzoni59/cxd2880/commit/86b9f958c81f87a9e92a736b7d4fe74dced68251
[cpu]: https://github.com/enricolorenzoni59/cxd2880/commit/b4ba0505a20193ba86c7a9851bd3e2030ea5dbce
