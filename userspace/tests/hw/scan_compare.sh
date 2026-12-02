#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Compare the muxes a scan finds with a reference frequency list.
#
#   scan_compare.sh REFERENCE [cxd2880 scan options...]
#   scan_compare.sh expected.txt --bus spi1.0 --channels 21-24 --require-ts-lock
#
# REFERENCE holds one frequency per line and an optional provider after it:
#
#   602M Rai
#   610000000
#   626M
#
# Blank lines and text after '#' are ignored. The scan runs with --json; only
# results with a TS lock are compared unless SCAN_COMPARE_ALL=1 is set. The
# JSON summary lists missing and extra frequencies, provider mismatches and the
# cell_id of every matched mux. Exit status is 0 on a match, 1 on a mismatch
# and 2 on a usage, scan or reference-file error.

set -u

usage() {
	cat >&2 <<'EOF'
usage: scan_compare.sh REFERENCE [cxd2880 scan options...]

environment:
  CXD2880           CLI to run (default: cxd2880)
  SCAN_COMPARE_ALL  set to 1 to compare unlocked scan results too
  PYTHON            Python 3 interpreter (default: python3)
EOF
}

if [ "$#" -lt 1 ]; then
	usage
	exit 2
fi

reference=$1
shift

if [ ! -r "$reference" ]; then
	echo "scan_compare.sh: cannot read $reference" >&2
	exit 2
fi

cli=${CXD2880:-cxd2880}
python=${PYTHON:-python3}
tmp=$(mktemp "${TMPDIR:-/tmp}/scan-compare.XXXXXX") || exit 2
trap 'rm -f "$tmp"' EXIT INT TERM

if ! "$cli" scan --json "$@" >"$tmp"; then
	echo "scan_compare.sh: scan failed" >&2
	exit 2
fi

"$python" - "$reference" "$tmp" <<'PY'
import json
import os
import re
import sys

reference_path, scan_path = sys.argv[1], sys.argv[2]
compare_all = os.environ.get("SCAN_COMPARE_ALL") == "1"

FREQ_RE = re.compile(r"^(\d+(?:\.\d+)?)\s*(k|khz|m|mhz)?$", re.I)
SCALE = {"k": 1e3, "khz": 1e3, "m": 1e6, "mhz": 1e6}


def parse_hz(text):
    match = FREQ_RE.match(text.strip())
    if not match:
        raise ValueError(text)
    value = float(match.group(1))
    suffix = (match.group(2) or "").lower()
    if suffix:
        value *= SCALE[suffix]
    elif value < 100000:
        # A bare small number is a channel-style MHz value.
        value *= 1e6
    hz = int(round(value))
    if hz <= 0:
        raise ValueError(text)
    return hz


def norm_provider(text):
    return " ".join(text.casefold().split())


reference = {}
with open(reference_path, encoding="utf-8", errors="replace") as stream:
    for lineno, line in enumerate(stream, 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split(None, 1)
        try:
            hz = parse_hz(parts[0])
        except ValueError:
            print(json.dumps({"ok": False, "error":
                              "bad frequency at %s:%d: %s" %
                              (reference_path, lineno, parts[0])},
                             separators=(",", ":")), flush=True)
            sys.exit(2)
        provider = parts[1].strip() if len(parts) > 1 else ""
        reference[hz] = provider

scan_results = 0
locked = 0
by_freq = {}
with open(scan_path, encoding="utf-8", errors="replace") as stream:
    for line in stream:
        line = line.strip()
        if not line:
            continue
        try:
            result = json.loads(line)
        except ValueError:
            continue
        scan_results += 1
        hz = result.get("frequency_hz")
        if not isinstance(hz, int):
            continue
        if result.get("ts_lock"):
            locked += 1
        if not compare_all and not result.get("ts_lock"):
            continue
        current = by_freq.get(hz)
        if current is None or (not current.get("provider") and
                               result.get("provider")):
            by_freq[hz] = result

missing = sorted(hz for hz in reference if hz not in by_freq)
extra = sorted(hz for hz in by_freq if hz not in reference)
provider_mismatches = []
for hz in sorted(reference):
    expected = reference[hz]
    if not expected or hz not in by_freq:
        continue
    found = by_freq[hz].get("provider") or ""
    if norm_provider(expected) != norm_provider(found):
        provider_mismatches.append({"frequency_hz": hz,
                                    "expected": expected,
                                    "found": found})

muxes = []
for hz in sorted(by_freq):
    result = by_freq[hz]
    cell = result.get("cell_id")
    muxes.append({"frequency_hz": hz,
                  "provider": result.get("provider") or "",
                  "cell_id": cell if isinstance(cell, int) else -1})

ok = not missing and not extra and not provider_mismatches
summary = {
    "ok": ok,
    "scan_results": scan_results,
    "locked_results": locked,
    "reference": len(reference),
    "matched": len(reference) - len(missing),
    "missing_hz": missing,
    "extra_hz": extra,
    "provider_mismatches": provider_mismatches,
    "muxes": muxes,
}
print(json.dumps(summary, separators=(",", ":")), flush=True)
sys.exit(0 if ok else 1)
PY
