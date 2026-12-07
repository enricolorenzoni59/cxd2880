#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests for the compiler and gcov detection in run_coverage.py."""

from pathlib import Path
import sys
import tempfile
import unittest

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
