#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Validate an MPEG-TS stream read from stdin.

Reads 188-byte transport-stream packets, checks the sync byte, tracks the
4-bit continuity counter of every PID and prints a one-line JSON summary.

    cxd2880 --bus spi1.0 --freq 602M --seconds 5 | check_stream.py

Exit status:

    0  every packet had a valid sync byte and a clean continuity counter
    1  at least one sync or continuity error
    2  no packets, a read error or invalid arguments
"""

import argparse
import json
import sys
import time

SYNC_BYTE = 0x47
DEFAULT_PACKET_SIZE = 188


class TsChecker:
    def __init__(self, packet_size=DEFAULT_PACKET_SIZE):
        self.packet_size = packet_size
        self.packets = 0
        self.byte_count = 0
        self.sync_errors = 0
        self.cc_errors = 0
        self.trailing_bytes = 0
        self.last_cc = {}

    def feed(self, buffer):
        """Consume as many whole packets as buffer holds, return the rest."""
        pos = 0
        size = self.packet_size
        buflen = len(buffer)

        while buflen - pos >= size:
            if buffer[pos] != SYNC_BYTE:
                self.sync_errors += 1
                nxt = buffer.find(bytes((SYNC_BYTE,)), pos + 1)
                if nxt < 0:
                    pos = buflen
                    break
                pos = nxt
                continue

            packet = buffer[pos:pos + size]
            self._handle_packet(packet)
            pos += size

        return buffer[pos:]

    def _handle_packet(self, packet):
        self.packets += 1
        self.byte_count += len(packet)

        pid = ((packet[1] & 0x1F) << 8) | packet[2]
        afc = (packet[3] >> 4) & 0x03
        cc = packet[3] & 0x0F
        has_payload = afc in (1, 3)

        previous = self.last_cc.get(pid)
        if previous is None:
            self.last_cc[pid] = cc
            return

        # An adaptation field can mark a deliberate discontinuity.
        if afc in (2, 3) and packet[4] > 0 and (packet[5] & 0x80):
            self.last_cc[pid] = cc
            return

        # The counter does not advance on packets without a payload, and a
        # duplicate packet is allowed to repeat the previous value.
        expected = (previous + 1) & 0x0F if has_payload else previous
        if cc != expected and not (has_payload and cc == previous):
            self.cc_errors += 1

        self.last_cc[pid] = cc

    def summary(self, elapsed_s=None):
        bitrate = None
        if elapsed_s and elapsed_s > 0:
            bitrate = round(self.byte_count * 8 / elapsed_s / 1e6, 3)

        ok = (self.packets > 0 and self.sync_errors == 0 and
              self.cc_errors == 0)
        out = {
            "packets": self.packets,
            "bytes": self.byte_count,
            "pid_count": len(self.last_cc),
            "bitrate_mbps": bitrate,
            "elapsed_s": round(elapsed_s, 3) if elapsed_s else None,
            "sync_errors": self.sync_errors,
            "cc_errors": self.cc_errors,
            "trailing_bytes": self.trailing_bytes,
            "ok": ok,
        }
        if self.packets == 0:
            out["error"] = "no packets"
        return out


def parse_args(argv):
    parser = argparse.ArgumentParser(
        description="validate an MPEG-TS stream on stdin and print JSON")
    parser.add_argument("--packet-size", type=int, default=DEFAULT_PACKET_SIZE,
                        help="transport packet size in bytes (default: 188)")
    args = parser.parse_args(argv)
    if args.packet_size <= 4:
        parser.error("--packet-size must be greater than 4")
    return args


def main(argv):
    args = parse_args(argv)
    checker = TsChecker(args.packet_size)
    buffer = b""
    started = time.monotonic()

    try:
        while True:
            chunk = sys.stdin.buffer.read(65536)
            if not chunk:
                break
            buffer += chunk
            buffer = checker.feed(buffer)
    except OSError as exc:
        print(json.dumps({"ok": False, "error": "read: %s" % exc},
                         separators=(",", ":")), flush=True)
        return 2

    elapsed = time.monotonic() - started
    checker.trailing_bytes = len(buffer)
    summary = checker.summary(elapsed)
    print(json.dumps(summary, separators=(",", ":")), flush=True)

    if summary["packets"] == 0:
        return 2
    if summary["sync_errors"] or summary["cc_errors"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
