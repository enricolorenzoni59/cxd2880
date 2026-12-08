#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests for the compiler and gcov detection in run_coverage.py."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_coverage


def fake_gcov(directory, help_text, returncode=0):
    path = Path(directory) / "gcov"
    path.write_text(
        "#!/bin/sh\ncat <<'EOF'\n"
        + help_text
        + "\nEOF\n"
        + f"exit {returncode}\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


class GcovForCcTest(unittest.TestCase):
    def test_versioned_gcc_maps_to_the_same_gcov(self):
        self.assertEqual(run_coverage.gcov_for_cc("gcc-16"), "gcov-16")
        self.assertEqual(
            run_coverage.gcov_for_cc("/opt/homebrew/bin/gcc-14"), "gcov-14"
        )

    def test_unversioned_and_foreign_compilers_use_the_default_gcov(self):
        self.assertEqual(run_coverage.gcov_for_cc("gcc"), "gcov")
        self.assertEqual(run_coverage.gcov_for_cc("cc"), "gcov")
        self.assertEqual(run_coverage.gcov_for_cc("clang"), "gcov")


class MacFallbackTest(unittest.TestCase):
    def run_main(self, argv, run_tests):
        with patch.object(sys, "argv", argv), \
             patch.object(sys, "platform", "darwin"), \
             patch.object(run_coverage, "resolve_gcov",
                          return_value="fake-gcov"), \
             patch.object(run_coverage, "gcov_supports_json",
                          return_value=False), \
             patch.object(run_coverage, "run_tests", run_tests):
            run_coverage.main()

    def test_report_is_rejected_when_coverage_is_auto_disabled(self):
        with tempfile.TemporaryDirectory() as tmp:
            report = Path(tmp) / "coverage.md"
            with patch.object(run_coverage, "run_tests") as run_tests:
                with self.assertRaises(SystemExit):
                    self.run_main(
                        ["run_coverage.py", "--report", str(report)],
                        run_tests)
                run_tests.assert_not_called()
            self.assertFalse(report.exists())

    def test_fallback_without_report_still_runs_the_suite(self):
        with patch.object(run_coverage, "run_tests") as run_tests:
            self.run_main(["run_coverage.py"], run_tests)
            run_tests.assert_called_once()


class GcovSupportsJsonTest(unittest.TestCase):
    def test_json_format_in_the_help_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            gcov = fake_gcov(tmp, "--json-format   write JSON output")
            self.assertTrue(run_coverage.gcov_supports_json(str(gcov)))

    def test_help_without_json_format(self):
        with tempfile.TemporaryDirectory() as tmp:
            gcov = fake_gcov(tmp, "-a, --all-blocks   show all blocks")
            self.assertFalse(run_coverage.gcov_supports_json(str(gcov)))

    def test_nonzero_exit_is_not_json_capable(self):
        with tempfile.TemporaryDirectory() as tmp:
            gcov = fake_gcov(tmp, "--json-format", returncode=1)
            self.assertFalse(run_coverage.gcov_supports_json(str(gcov)))

    def test_missing_executable_is_not_json_capable(self):
        self.assertFalse(
            run_coverage.gcov_supports_json("/nonexistent/gcov-for-test")
        )


if __name__ == "__main__":
    unittest.main()
