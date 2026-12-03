#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Host-side unit tests for check_stream.py, no tuner required."""

import json
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "check_stream.py")
PACKET_SIZE = 188


def ts_packet(pid, cc, afc=1, discontinuity=False):
    header = bytes((0x47, (pid >> 8) & 0x1F, pid & 0xFF,
                    ((afc & 0x03) << 4) | (cc & 0x0F)))
    if afc in (2, 3):
        flags = 0x80 if discontinuity else 0x00
        body = bytes((PACKET_SIZE - 5, flags)) + bytes(PACKET_SIZE - 6)
    else:
        body = bytes((0xAA,)) * (PACKET_SIZE - 4)
    packet = header + body
    assert len(packet) == PACKET_SIZE
    return packet


def good_stream():
    return b"".join((
        ts_packet(0, 0),
        ts_packet(256, 0),
        ts_packet(0, 1),
        ts_packet(256, 1),
        ts_packet(0, 2),
        ts_packet(256, 2),
    ))


def run(data):
    proc = subprocess.run([sys.executable, SCRIPT], input=data,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=30)
    return proc.returncode, json.loads(proc.stdout)


def run_chunked(data, chunk_size):
    proc = subprocess.Popen([sys.executable, SCRIPT],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)
    for start in range(0, len(data), chunk_size):
        proc.stdin.write(data[start:start + chunk_size])
    proc.stdin.close()
    out = proc.stdout.read()
    err = proc.stderr.read()
    returncode = proc.wait(timeout=30)
    proc.stdout.close()
    proc.stderr.close()
    if err:
        sys.stderr.write(err.decode(errors="replace"))
    return returncode, json.loads(out)


class CheckStreamTest(unittest.TestCase):
    def test_good_stream(self):
        data = good_stream()
        rc, summary = run(data)
        self.assertEqual(rc, 0, summary)
        self.assertTrue(summary["ok"], summary)
        self.assertEqual(summary["packets"], 6)
        self.assertEqual(summary["bytes"], 6 * PACKET_SIZE)
        self.assertEqual(summary["pid_count"], 2)
        self.assertEqual(summary["sync_errors"], 0)
        self.assertEqual(summary["cc_errors"], 0)
        self.assertEqual(summary["trailing_bytes"], 0)

    def test_bad_sync(self):
        data = good_stream()
        packets = [bytearray(data[i:i + PACKET_SIZE])
                   for i in range(0, len(data), PACKET_SIZE)]
        packets[2][0] = 0x00
        rc, summary = run(b"".join(packets))
        self.assertEqual(rc, 1, summary)
        self.assertGreaterEqual(summary["sync_errors"], 1)
        self.assertFalse(summary["ok"], summary)

    def test_continuity_jump(self):
        data = b"".join(ts_packet(100, cc) for cc in (0, 1, 3, 4))
        rc, summary = run(data)
        self.assertEqual(rc, 1, summary)
        self.assertEqual(summary["sync_errors"], 0)
        self.assertEqual(summary["cc_errors"], 1)
        self.assertFalse(summary["ok"], summary)

    def test_no_payload_does_not_advance_cc(self):
        data = b"".join((
            ts_packet(200, 5),
            ts_packet(200, 5, afc=2),
            ts_packet(200, 6),
        ))
        rc, summary = run(data)
        self.assertEqual(rc, 0, summary)
        self.assertEqual(summary["cc_errors"], 0)

    def test_partial_reads(self):
        data = good_stream()
        rc, summary = run_chunked(data, 13)
        self.assertEqual(rc, 0, summary)
        self.assertEqual(summary["packets"], 6)
        self.assertEqual(summary["trailing_bytes"], 0)

    def test_empty_stream(self):
        rc, summary = run(b"")
        self.assertEqual(rc, 2, summary)
        self.assertFalse(summary["ok"], summary)
        self.assertEqual(summary["error"], "no packets")


if __name__ == "__main__":
    unittest.main(verbosity=2)
