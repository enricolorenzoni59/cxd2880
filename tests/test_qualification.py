#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise TV HAT qualification without a frontend or root access."""

import os
from pathlib import Path
import sys
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import qualify_tv_hat as qualify


def packet(pid, cc, *, pcr=None, adaptation_only=False, discontinuity=False,
           fill=0xFF):
    control = 2 if adaptation_only else 3 if pcr is not None or discontinuity else 1
    prefix = bytes((0x47, pid >> 8, pid & 0xFF, (control << 4) | cc))
    if control != 1:
        flags = (0x80 if discontinuity else 0) | (0x10 if pcr is not None else 0)
        data = bytes((flags,))
        if pcr is not None:
            base, extension = divmod(pcr, 300)
            data += ((base << 15) | 0x7E00 | extension).to_bytes(6, "big")
        if adaptation_only:
            data = data.ljust(183, b"\xff")
        prefix += bytes((len(data),)) + data
    return prefix.ljust(188, bytes((fill,)))


class TransportTests(unittest.TestCase):
    def test_chunk_boundaries_and_continuity(self):
        analyzer = qualify.TransportStats()
        first = packet(100, 15)
        stream = (first + first + packet(100, 15, adaptation_only=True) +
                  packet(100, 0) + packet(100, 2) + packet(100, 2, fill=0xEE) +
                  packet(0x1FFF, 4) + packet(0x1FFF, 9))
        for pos in range(0, len(stream), 137):
            analyzer.feed(stream[pos:pos + 137])
        result = analyzer.result(2)
        self.assertEqual(result["packets"], 8)
        self.assertEqual(result["continuity_errors"], 2)
        self.assertEqual(result["duplicate_packets"], 1)
        self.assertEqual(result["pid_count"], 1)
        self.assertEqual(result["partial_bytes"], 0)
        self.assertAlmostEqual(result["bitrate_mbit"], 8 * 188 * 8 / 2e6)

    def test_pcr_wrap_large_gap_and_discontinuity_indicator(self):
        analyzer = qualify.TransportStats()
        wrap = (1 << 33) * 300
        analyzer.feed(packet(101, 0, pcr=wrap - 27_000) +
                      packet(101, 1, pcr=27_000) +
                      packet(101, 2, pcr=27_000_000) +
                      packet(101, 11, pcr=0, discontinuity=True) +
                      packet(101, 12, pcr=27_000))
        result = analyzer.result(1)
        self.assertEqual(result["pcr_samples"], 5)
        self.assertEqual(result["pcr_gaps_over_200ms"], 1)
        self.assertEqual(result["signalled_discontinuities"], 1)
        self.assertEqual(result["continuity_errors"], 0)

    def test_reports_corrupt_header_and_short_tail(self):
        analyzer = qualify.TransportStats()
        analyzer.feed(b"\x00" * 188 + b"\x47\x00\x01\x00" + b"\x00" * 184 + b"x")
        result = analyzer.result(1)
        self.assertEqual(result["sync_errors"], 1)
        self.assertEqual(result["malformed_packets"], 1)
        self.assertEqual(result["partial_bytes"], 1)


class FixtureTests(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.dvb = self.root / "class/dvb"
        for adapter, spi in [(2, "spi1.0"), (0, "spi0.0")]:
            target = self.root / "devices" / spi
            target.mkdir(parents=True)
            frontend = self.dvb / f"dvb{adapter}.frontend0"
            frontend.mkdir(parents=True)
            (frontend / "device").symlink_to(target)

    def test_resolves_frontend_by_spi_and_checks_ambiguity(self):
        self.assertEqual(qualify.find_frontend(self.dvb, "spi1.0"), (2, 0))
        with self.assertRaisesRegex(ValueError, "exactly one"):
            qualify.find_frontend(self.dvb, "spi3.0")
        duplicate = self.dvb / "dvb5.frontend0"
        duplicate.mkdir()
        (duplicate / "device").symlink_to(self.root / "devices" / "spi1.0")
        with self.assertRaisesRegex(ValueError, "exactly one"):
            qualify.find_frontend(self.dvb, "spi1.0")

    def test_debugfs_fields_include_inline_chip_id(self):
        chip = self.root / "chip_id"
        chip.write_text("raw=0x6a valid=1\n")
        self.assertEqual(qualify.read_fields(chip), {"raw": "0x6a", "valid": "1"})
        chip.write_text("raw=0x00 valid=0\n")
        self.assertEqual(qualify.read_fields(chip)["valid"], "0")
        status = self.root / "status_fast"
        status.write_text("state=2\nsys=2\nts_lock=1\nsnr_mdb=na\n")
        self.assertEqual(qualify.read_fields(status)["snr_mdb"], "na")
        self.assertEqual(qualify.read_fields(status)["ts_lock"], "1")

    def test_counter_delta_does_not_accept_reset(self):
        start = dict.fromkeys(qualify.TS_COUNTERS, 12)
        end = {**start, "pkts": 50, "feed_count": 1, "max_backlog": 20}
        self.assertEqual(qualify.ts_counter_delta(start, end)["pkts"], 38)
        self.assertNotIn("max_backlog", qualify.ts_counter_delta(start, end))
        with self.assertRaisesRegex(ValueError, "reset"):
            qualify.ts_counter_delta(start, {**end, "read_err": 0})
        with self.assertRaisesRegex(ValueError, "missing"):
            qualify.ts_counter_delta({}, end)

    def test_requires_both_loaded_modules_to_match_candidate(self):
        version = "1.4.1+rebuild.117.g7179ddc"
        candidate = self.root / "candidate.deb"
        candidate.write_bytes(b"a package fixture")
        modules = self.root / "module"
        for name in ("cxd2880", "cxd2880_spi"):
            (modules / name).mkdir(parents=True)
            (modules / name / "version").write_text(version + "\n")
        with patch.object(qualify, "command_output", return_value=(
                f"cxd2880-kmod-dkms\n{version}\n")):
            report = qualify.candidate_identity(candidate, modules)
            self.assertEqual(report["source_revision"], "7179ddc")
            self.assertEqual(len(report["sha256"]), 64)
            (modules / "cxd2880_spi/version").write_text("older\n")
            with self.assertRaisesRegex(ValueError, "cxd2880_spi"):
                qualify.candidate_identity(candidate, modules)

    @unittest.skipUnless(shutil.which("dpkg-deb"), "requires dpkg-deb")
    def test_candidate_reads_a_real_deb(self):
        version = "1.4.1+rebuild.117.g7179ddc"
        control = self.root / "package/DEBIAN/control"
        control.parent.mkdir(parents=True)
        control.write_text(
            f"Package: cxd2880-kmod-dkms\nVersion: {version}\n"
            "Architecture: all\nMaintainer: Fixture <fixture@example.com>\n"
            "Description: TV HAT qualification test fixture\n"
        )
        candidate = self.root / "candidate.deb"
        subprocess.run(
            ["dpkg-deb", "--build", str(control.parents[1]), str(candidate)],
            check=True, capture_output=True,
        )
        modules = self.root / "module"
        for name in ("cxd2880", "cxd2880_spi"):
            (modules / name).mkdir(parents=True)
            (modules / name / "version").write_text(version + "\n")
        self.assertEqual(qualify.candidate_identity(candidate, modules)["version"], version)

    def test_capture_exits_when_zap_stops_early(self):
        stats_file = self.root / "ts"
        stats_file.write_text("\n".join(f"{key}=0" for key in qualify.TS_COUNTERS))
        status_file = self.root / "status_fast"
        status_file.write_text("ts_lock=1\nsys=2\n")
        result = qualify.capture(
            lambda output: [
                sys.executable, "-c",
                "import os, sys; print('zap diagnostic'); "
                "os.write(int(sys.argv[1].rsplit('/', 1)[1]), b'x' * 188)",
                output,
            ],
            600, stats_file, status_file, lambda: None,
        )
        self.assertEqual(result["transport"]["sync_errors"], 1)
        self.assertFalse(result["completed"])
        self.assertIn("exited", result["error"])

    def test_capture_records_completed_stream_and_counter_advance(self):
        stats_file = self.root / "ts"
        stats_file.write_text("\n".join(f"{key}=0" for key in qualify.TS_COUNTERS))
        status_file = self.root / "status_fast"
        status_file.write_text("ts_lock=1\nsys=2\n")
        stream = self.root / "input.ts"
        stream.write_bytes(b"".join(packet(100, i % 16, pcr=9000 * i)
                                    for i in range(4096)))
        zap = """
import os
from pathlib import Path
import sys
import time
stats = Path(sys.argv[1])
stats.write_text(stats.read_text().replace("pkts=0", "pkts=10000"))
data = Path(sys.argv[2]).read_bytes()
print("fake zap diagnostic", flush=True)
out = int(Path(sys.argv[3]).name)
if sys.platform.startswith("linux"):
    out = os.open(sys.argv[3], os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
for offset in range(0, len(data), 188 * 16):
    os.write(out, data[offset:offset + 188 * 16])
    time.sleep(0.02)
"""
        result = qualify.capture(
            lambda output: [sys.executable, "-c", zap, str(stats_file), str(stream), output],
            1, stats_file, status_file, lambda: None,
        )
        self.assertTrue(result["completed"])
        self.assertEqual(result["transport"]["continuity_errors"], 0)
        self.assertEqual(result["transport"]["sync_errors"], 0)
        self.assertGreater(result["transport"]["pcr_samples"], 1)
        self.assertTrue(result["passed"], result["failures"])
        self.assertEqual(result["ts_delta"]["pkts"], 10000)
        self.assertGreaterEqual(result["lock_samples"], 2)
        self.assertEqual(result["status_fast"]["sys"], "2")

    def test_kernel_log_selects_warning_and_tracks_loss(self):
        records = iter([
            b"6,41,123,-;routine info\n",
            b"4,42,124,-;a warning\n",
            b"2,44,126,-;a critical error\n",
        ])
        kmsg = qualify.KernelWarnings()
        def read(_, __):
            try:
                return next(records)
            except StopIteration:
                raise BlockingIOError from None

        with patch.object(os, "read", side_effect=read):
            kmsg.sample(-1)
        self.assertEqual(kmsg.count, 2)
        self.assertEqual(kmsg.samples, ["a warning", "a critical error"])
        self.assertTrue(kmsg.lost)



class CaptureCriteriaTests(unittest.TestCase):
    def clean(self, **transport):
        counts = {key: 0 for key in ("sync_errors", "malformed_packets",
                                     "transport_errors", "continuity_errors",
                                     "pcr_gaps_over_200ms",
                                     "signalled_discontinuities")}
        counts["pcr_samples"] = 1
        counts.update(transport)
        return counts

    def delta(self, **counters):
        counts = {key: 0 for key in qualify.TS_ERRORS}
        counts["pkts"] = 1000
        counts.update(counters)
        return counts

    def test_upstream_discontinuities_do_not_fail_the_capture(self):
        # A 24 h soak: the mux announced nine discontinuities and the CC
        # jumped fifteen times, with nothing on our side moving.
        transport = self.clean(continuity_errors=15,
                               signalled_discontinuities=9)
        failures = qualify.capture_failures(
            transport, self.delta(), lock_samples=1000, unlocked_samples=0,
            error=None)
        self.assertEqual(failures, [])

    def test_continuity_errors_past_the_limit_fail(self):
        transport = self.clean(
            continuity_errors=qualify.CONTINUITY_ERROR_LIMIT + 1)
        failures = qualify.capture_failures(
            transport, self.delta(), lock_samples=1000, unlocked_samples=0,
            error=None)
        self.assertTrue(any("continuity_errors" in f for f in failures),
                        failures)

    def test_continuity_errors_at_the_limit_pass(self):
        transport = self.clean(
            continuity_errors=qualify.CONTINUITY_ERROR_LIMIT)
        failures = qualify.capture_failures(
            transport, self.delta(), lock_samples=1000, unlocked_samples=0,
            error=None)
        self.assertEqual(failures, [])

    def test_transport_stream_drops_still_fail(self):
        failures = qualify.capture_failures(
            self.clean(), self.delta(overflow=1), lock_samples=1000,
            unlocked_samples=0, error=None)
        self.assertTrue(any("overflow" in f for f in failures), failures)

    def test_pcr_gaps_still_fail(self):
        failures = qualify.capture_failures(
            self.clean(pcr_gaps_over_200ms=1), self.delta(),
            lock_samples=1000, unlocked_samples=0, error=None)
        self.assertTrue(any("pcr_gaps" in f for f in failures), failures)

if __name__ == "__main__":
    unittest.main()

