#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Validate a `cxd2880 scan --plp all --json` run against expected PLP ids.

Reads one JSON object per line from a file or stdin, keeps the results that
reached TS lock and carries a data PLP id, and compares the set with the ids
given on the command line. Missing, extra and duplicate PLPs all fail.

    cxd2880 scan ... --plp all --json | scan_plps.py 0,1,2
    scan_plps.py 0,1,2 scan.jsonl

One compact JSON summary is printed. Exit status: 0 match, 1 mismatch,
2 usage or input error.
"""

import json
import sys


def parse_expected(text):
    """Parse a comma-separated list of PLP ids (decimal or 0x-prefixed)."""
    ids = []
    for token in text.split(","):
        token = token.strip()
        if not token:
            raise ValueError("empty PLP id")
        value = int(token, 0)
        if value < 0 or value > 0xFFFF:
            raise ValueError("PLP id out of range: %s" % token)
        ids.append(value)
    if not ids:
        raise ValueError("no PLP ids")
    return ids


def validate_lines(lines, expected):
    """Return a summary dict for an iterable of scan JSON lines."""
    expected_set = set(expected)
    found = []
    results = 0
    locked = 0

    for line in lines:
        line = line.strip()
        if not line:
            continue
        try:
            result = json.loads(line)
        except ValueError:
            continue
        results += 1
        if not result.get("ts_lock"):
            continue
        locked += 1
        plp = result.get("plp")
        if not isinstance(plp, int) or plp < 0:
            continue
        found.append(plp)

    found_set = set(found)
    duplicates = sorted(plp for plp in found_set if found.count(plp) > 1)
    missing = sorted(expected_set - found_set)
    extra = sorted(found_set - expected_set)
    ok = not missing and not extra and not duplicates

    return {
        "ok": ok,
        "expected": sorted(expected_set),
        "found": sorted(found_set),
        "missing": missing,
        "extra": extra,
        "duplicates": duplicates,
        "scan_results": results,
        "locked_results": locked,
        "locked_plps": sorted(found_set),
    }


def main(argv):
    if len(argv) < 2 or len(argv) > 3:
        print("usage: scan_plps.py PLP[,PLP...] [JSON_FILE]", file=sys.stderr)
        return 2
    try:
        expected = parse_expected(argv[1])
    except ValueError as error:
        print("scan_plps.py: bad PLP list: %s" % error, file=sys.stderr)
        return 2

    if len(argv) == 3:
        try:
            with open(argv[2], encoding="utf-8", errors="replace") as stream:
                summary = validate_lines(stream, expected)
        except OSError as error:
            print("scan_plps.py: %s" % error, file=sys.stderr)
            return 2
    else:
        summary = validate_lines(sys.stdin, expected)

    print(json.dumps(summary, separators=(",", ":")), flush=True)
    return 0 if summary["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
