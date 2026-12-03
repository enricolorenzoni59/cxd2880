#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Synthetic tests for the multi-PLP scan validator; no hardware needed."""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import scan_plps


def line(plp, lock=1, freq=626000000):
    return ('{"frequency_hz":%d,"system":"DVB-T2","plp":%d,'
            '"ts_lock":%d}' % (freq, plp, lock))


class ParseExpected(unittest.TestCase):
    def test_decimal_and_hex(self):
        self.assertEqual(scan_plps.parse_expected("0,1,7"), [0, 1, 7])
        self.assertEqual(scan_plps.parse_expected("0x2,3"), [2, 3])

    def test_empty_and_bad(self):
        for text in ("", ",", "x", "-1", "70000", "1,,2"):
            with self.assertRaises(ValueError):
                scan_plps.parse_expected(text)


class ValidateLines(unittest.TestCase):
    def test_all_present(self):
        summary = scan_plps.validate_lines(
            [line(0), line(1), line(7)], [0, 1, 7])
        self.assertTrue(summary["ok"])
        self.assertEqual(summary["found"], [0, 1, 7])
        self.assertEqual(summary["missing"], [])
        self.assertEqual(summary["extra"], [])

    def test_missing_plp(self):
        summary = scan_plps.validate_lines([line(0), line(1)], [0, 1, 7])
        self.assertFalse(summary["ok"])
        self.assertEqual(summary["missing"], [7])

    def test_extra_plp(self):
        summary = scan_plps.validate_lines(
            [line(0), line(1), line(9)], [0, 1])
        self.assertFalse(summary["ok"])
        self.assertEqual(summary["extra"], [9])

    def test_empty_scan_fails(self):
        summary = scan_plps.validate_lines([], [0, 1])
        self.assertFalse(summary["ok"])
        self.assertEqual(summary["missing"], [0, 1])
        self.assertEqual(summary["scan_results"], 0)

    def test_unlocked_plp_is_not_counted(self):
        summary = scan_plps.validate_lines(
            [line(0), line(1, lock=0), line(2)], [0, 2])
        self.assertTrue(summary["ok"])
        self.assertEqual(summary["locked_results"], 2)
        self.assertEqual(summary["locked_plps"], [0, 2])

    def test_auto_result_is_ignored(self):
        summary = scan_plps.validate_lines(
            [line(-1), line(0)], [0])
        self.assertTrue(summary["ok"])
        self.assertEqual(summary["found"], [0])

    def test_duplicate_plp_fails(self):
        summary = scan_plps.validate_lines(
            [line(0), line(0), line(1)], [0, 1])
        self.assertFalse(summary["ok"])
        self.assertEqual(summary["duplicates"], [0])

    def test_non_json_lines_are_ignored(self):
        summary = scan_plps.validate_lines(
            ["scanning 626.000 MHz", line(0)], [0])
        self.assertTrue(summary["ok"])
        self.assertEqual(summary["scan_results"], 1)


class Main(unittest.TestCase):
    def test_exit_codes(self):
        import io
        import json
        from unittest import mock

        stdin = io.StringIO(line(0) + "\n" + line(1) + "\n")
        stdout = io.StringIO()
        with mock.patch("sys.stdin", stdin), mock.patch("sys.stdout", stdout):
            self.assertEqual(scan_plps.main(["scan_plps.py", "0,1"]), 0)
        self.assertTrue(json.loads(stdout.getvalue())["ok"])

        stdin = io.StringIO(line(0) + "\n")
        stdout = io.StringIO()
        with mock.patch("sys.stdin", stdin), mock.patch("sys.stdout", stdout):
            self.assertEqual(scan_plps.main(["scan_plps.py", "0,1"]), 1)
        self.assertFalse(json.loads(stdout.getvalue())["ok"])

        self.assertEqual(scan_plps.main(["scan_plps.py"]), 2)


if __name__ == "__main__":
    unittest.main()
