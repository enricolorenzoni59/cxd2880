#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Test production driver logic against a fake SPI bus and run coverage or sanitizers."""

import argparse
import gzip
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

COMMON = Path("kmod/cxd2880_common.c")
DEVIO_SPI = Path("kmod/cxd2880_devio_spi.c")
INTEG = Path("kmod/cxd2880_integ.c")
IO = Path("kmod/cxd2880_io.c")
SPI_DEVICE = Path("kmod/cxd2880_spi_device.c")
TNRDMD_MON = Path("kmod/cxd2880_tnrdmd_mon.c")
DVBT_MON = Path("kmod/cxd2880_tnrdmd_dvbt_mon.c")
DVBT2_MON = Path("kmod/cxd2880_tnrdmd_dvbt2_mon.c")

SOURCES = (COMMON, DEVIO_SPI, INTEG, IO, SPI_DEVICE, TNRDMD_MON, DVBT_MON,
           DVBT2_MON)
MINIMUM_COVERAGE = 80

# Each test links the production objects it drives, so a test can provide
# its own stubs; extra test objects are linked into the same binary. A source
# linked into several tests accumulates counters in its .gcda.
TESTS = (
    (Path("tests/test_register_io.c"), (COMMON, DEVIO_SPI, IO, TNRDMD_MON),
     (Path("tests/test_monitor.c"),)),
    (Path("tests/test_integ.c"), (INTEG,), ()),
    # cxd2880_log.h is a macro: nothing to measure, the test checks its expansion.
    (Path("tests/test_log.c"), (), ()),
    (Path("tests/test_spi_device.c"), (SPI_DEVICE,), ()),
    (Path("tests/test_tnrdmd_mon.c"), (TNRDMD_MON, COMMON), ()),
    (Path("tests/test_dvbt_mon.c"), (DVBT_MON, COMMON, TNRDMD_MON), ()),
    (Path("tests/test_dvbt2_mon.c"), (DVBT2_MON, COMMON, TNRDMD_MON), ()),
)

# Inline helpers are measured through the test that includes them and have to
# be fully covered.
HEADER_TESTS = (
    (Path("kmod/cxd2880_attach.h"), Path("tests/test_attach.c")),
    (Path("kmod/cxd2880_dbg_chip_id.h"), Path("tests/test_chip_id.c")),
    (Path("kmod/cxd2880_dbg_regs.h"), Path("tests/test_regs.c")),
    (Path("kmod/cxd2880_dbg_lna.h"), Path("tests/test_lna.c")),
    (Path("kmod/cxd2880_dbg_status.h"), Path("tests/test_status.c")),
    (Path("kmod/cxd2880_dbg_iqcap.h"), Path("tests/test_iqcap.c")),
    (Path("kmod/cxd2880_dbg_cpucmd.h"), Path("tests/test_cpucmd.c")),
    (Path("kmod/cxd2880_dbg_tsraw.h"), Path("tests/test_tsraw.c")),
    (Path("kmod/cxd2880_ber_period.h"), Path("tests/test_ber_period.c")),
    (Path("kmod/cxd2880_fe_status.h"), Path("tests/test_fe_status.c")),
    (Path("kmod/cxd2880_tune_state.h"), Path("tests/test_tune_state.c")),
    (Path("kmod/cxd2880_sysfs.h"), Path("tests/test_sysfs.c")),
    (Path("spi/cxd2880_spi_filters.h"), Path("tests/test_spi_filters.c")),
    (Path("spi/cxd2880_spi_adapter.h"), Path("tests/test_spi_adapter.c")),
)
HEADER_COVERAGE = 100


def gcov_for_cc(cc):
    """The matching gcov for a versioned GCC, the plain gcov otherwise."""
    match = re.fullmatch(r"(?:gcc|cc)-([0-9.]+)", Path(cc).name)
    if match:
        return f"gcov-{match.group(1)}"
    return "gcov"


def gcov_supports_json(gcov):
    """True when this gcov implements --json-format (GCC 9 and newer)."""
    try:
        result = subprocess.run(
            [gcov, "--help"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )
    except OSError:
        return False
    return result.returncode == 0 and "--json-format" in result.stdout


def resolve_gcov(cc, requested):
    """Pick a JSON-capable gcov: the requested one, or one matching --cc."""
    if requested:
        return requested
    candidates = []
    for candidate in (gcov_for_cc(cc), "gcov"):
        if candidate not in candidates:
            candidates.append(candidate)
    for candidate in candidates:
        if shutil.which(candidate) and gcov_supports_json(candidate):
            return candidate
    return candidates[0]


def run_tests(cc, build_dir, sanitizer, measure):
    flags = [
        "-std=c11",
        "-O1" if sanitizer else "-O0",
        "-pthread",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I", ROOT / "tests/include",
        "-I", ROOT / "kmod",
        "-I", ROOT / "spi",
    ]
    sanitizer_flags = []
    if sanitizer:
        sanitizer_flags = [f"-fsanitize={sanitizer}", "-fno-omit-frame-pointer"]
        if sanitizer == "address,undefined":
            sanitizer_flags.append("-fno-sanitize-recover=all")
    coverage_flags = ["--coverage"] if measure else []

    objects = {}
    for source in SOURCES:
        obj = build_dir / source.with_suffix(".o").name
        subprocess.run(
            [cc, *flags, *sanitizer_flags, *coverage_flags,
             "-c", ROOT / source, "-o", obj],
            check=True,
        )
        objects[source] = obj

    link_flags = sanitizer_flags if sanitizer else coverage_flags
    for test, needed, extra in TESTS:
        obj = build_dir / test.with_suffix(".o").name
        subprocess.run(
            [cc, *flags, *sanitizer_flags, *coverage_flags,
             "-c", ROOT / test, "-o", obj],
            check=True,
        )
        extra_objects = []
        for source in extra:
            extra_obj = build_dir / source.with_suffix(".o").name
            subprocess.run(
                [cc, *flags, *sanitizer_flags, *coverage_flags,
                 "-c", ROOT / source, "-o", extra_obj],
                check=True,
            )
            extra_objects.append(extra_obj)
        binary = build_dir / test.stem
        subprocess.run(
            [cc, "-pthread", *link_flags, obj, *extra_objects,
             *(objects[source] for source in needed), "-o", binary],
            check=True,
        )
        subprocess.run([binary], check=True)

    for _, test in HEADER_TESTS:
        obj = build_dir / test.with_suffix(".o").name
        subprocess.run(
            [cc, *flags, *sanitizer_flags, *coverage_flags,
             "-c", ROOT / test, "-o", obj],
            check=True,
        )
        binary = build_dir / test.stem
        subprocess.run([cc, "-pthread", *link_flags, obj, "-o", binary],
                       check=True)
        subprocess.run([binary], check=True)


def read_coverage(gcov, build_dir, notes_source, measured):
    notes = notes_source.with_suffix(".gcno").name
    data = build_dir / notes_source.with_suffix(".gcda").name
    if not data.is_file():
        raise SystemExit(f"No execution data for {notes_source}")

    subprocess.run(
        [gcov, "--json-format", notes],
        cwd=build_dir,
        stdout=subprocess.DEVNULL,
        check=True,
    )
    report = build_dir / f"{notes_source.stem}.gcov.json.gz"
    with gzip.open(report, "rt", encoding="utf-8") as stream:
        result = json.load(stream)

    for record in result["files"]:
        if Path(record["file"]).resolve() == ROOT / measured and record["lines"]:
            return record["lines"]
    raise SystemExit(f"No measurable lines for {measured}")


def write_comment(path, coverage):
    """Compact Markdown table for the pull request comment."""
    rows = [
        "| File | Lines | Coverage |",
        "| --- | ---: | ---: |",
    ]
    total = 0
    covered = 0
    for measured, (lines, minimum, strict) in coverage.items():
        missing = [line["line_number"] for line in lines if line["count"] == 0]
        executed = len(lines) - len(missing)
        total += len(lines)
        covered += executed
        rows.append(
            f"| `{measured}` | {executed}/{len(lines)} | "
            f"{100 * executed / len(lines):.2f}% |"
        )
    rows.append(
        f"| **Total** | **{covered}/{total}** | "
        f"**{100 * covered / total:.2f}%** |"
    )
    Path(path).write_text("\n".join(rows) + "\n", encoding="utf-8")


def report_coverage(coverage, comment_path=None):
    rows = [
        "## Driver unit-test line coverage",
        "",
        "| Measured unit | Executed lines | Coverage | Uncovered lines |",
        "| --- | --- | --- | --- |",
    ]
    total = 0
    covered = 0
    failing = []
    for measured, (lines, minimum, strict) in coverage.items():
        missing = [line["line_number"] for line in lines if line["count"] == 0]
        executed = len(lines) - len(missing)
        total += len(lines)
        covered += executed
        if strict:
            # Production sources must exceed the minimum.
            below = executed * 100 <= len(lines) * minimum
        else:
            # Helpers must reach it, 100% included.
            below = executed * 100 < len(lines) * minimum
        if below:
            failing.append(f"{measured} ({minimum}%)")
        missing_lines = ", ".join(map(str, missing)) or "—"
        rows.append(
            f"| `{measured}` | {executed}/{len(lines)} | "
            f"{100 * executed / len(lines):.2f}% | {missing_lines} |"
        )
    rows.append(f"| **Total** | **{covered}/{total}** | **{100 * covered / total:.2f}%** | |")
    rows.extend([
        "",
        f"Production sources must exceed {MINIMUM_COVERAGE}% line coverage; "
        f"inline helpers must reach {HEADER_COVERAGE}%.",
    ])

    if comment_path:
        write_comment(comment_path, coverage)

    report = "\n".join(rows) + "\n"
    print(report, end="")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with Path(summary).open("a", encoding="utf-8") as stream:
            stream.write(report)

    if failing:
        raise SystemExit("Line coverage too low for " + ", ".join(failing))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc", help="GCC executable used to build the tests")
    parser.add_argument("--gcov", default=None,
                        help="gcov executable matching the GCC version "
                             "(default: derived from --cc)")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument(
        "--sanitize",
        dest="sanitizer",
        action="store_const",
        const="address,undefined",
        help="Run with AddressSanitizer and UndefinedBehaviorSanitizer",
    )
    modes.add_argument(
        "--tsan",
        dest="sanitizer",
        action="store_const",
        const="thread",
        help="Run with ThreadSanitizer",
    )
    parser.add_argument(
        "--report",
        help="Also write a compact Markdown table to this path",
    )
    parser.add_argument(
        "--no-coverage",
        action="store_true",
        help="Run the tests without the coverage gate; for hosts whose gcov "
             "has no --json-format",
    )
    args = parser.parse_args()
    if args.no_coverage and args.report:
        parser.error("--report needs coverage, do not combine it with "
                     "--no-coverage")

    measure = not args.sanitizer and not args.no_coverage
    gcov = None
    if measure:
        gcov = resolve_gcov(args.cc, args.gcov)
        if not gcov_supports_json(gcov):
            hint = ("coverage needs a gcov with --json-format; on macOS "
                    "install Homebrew GCC and use --cc gcc-16 --gcov gcov-16, "
                    "or pass --no-coverage to run the suite without the gate")
            if sys.platform != "darwin" or args.gcov:
                raise SystemExit(f"{gcov} does not support --json-format; "
                                 f"{hint}")
            if args.report:
                raise SystemExit("--report needs coverage; "
                                 "the automatic fallback would not write it. "
                                 f"{hint}")
            print(f"note: {gcov} does not support --json-format; running the "
                  "suite without the coverage gate.\n"
                  f"note: {hint}.", file=sys.stderr)
            measure = False

    with tempfile.TemporaryDirectory(prefix="cxd2880-coverage-") as tmp:
        build_dir = Path(tmp)
        run_tests(args.cc, build_dir, args.sanitizer, measure)
        if not measure:
            return
        coverage = {
            source: (
                read_coverage(gcov, build_dir, source, source),
                MINIMUM_COVERAGE,
                True,
            )
            for source in SOURCES
        }
        for header, test in HEADER_TESTS:
            coverage[header] = (
                read_coverage(gcov, build_dir, test, header),
                HEADER_COVERAGE,
                False,
            )
        report_coverage(coverage, args.report)


if __name__ == "__main__":
    main()
