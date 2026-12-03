#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Validate every data PLP of one DVB-T2 mux.
#
#   scan_plps.sh BUS FREQUENCY PLP [PLP ...] [-- scan options...]
#   scan_plps.sh spi1.0 626M 0 1 2
#   scan_plps.sh spi1.0 626M 0 1 2 -- --dwell 3000 --identify
#
# Runs `cxd2880 scan --system t2 --plp all --json` on the single frequency,
# keeps the results with a TS lock and compares their data PLP ids with the
# expected list. It needs a real multi-PLP mux: a single-PLP mux can only
# validate the PLP id that is present. Missing, extra and duplicate PLPs fail.
#
# Exit status is 0 on a match, 1 on a mismatch and 2 on a usage, scan or
# validator error.

set -u

usage() {
	cat >&2 <<'EOF'
usage: scan_plps.sh BUS FREQUENCY PLP [PLP ...] [-- scan options...]

  BUS         spidev node or bus token, e.g. spi1.0 or /dev/spidev1.0
  FREQUENCY   single centre frequency, e.g. 626M
  PLP         expected data PLP ids, at least one
  options     extra `cxd2880 scan` options, after --

environment:
  CXD2880            CLI to run (default: cxd2880)
  SCAN_PLPS_PYTHON   Python 3 interpreter (default: python3)

The scan always runs with --system t2 --plp all --json --require-ts-lock.
EOF
}

if [ "$#" -lt 3 ]; then
	usage
	exit 2
fi

bus=$1
freq=$2
shift 2

plps=
while [ "$#" -gt 0 ]; do
	if [ "$1" = "--" ]; then
		shift
		break
	fi
	if [ -z "$plps" ]; then
		plps=$1
	else
		plps="$plps,$1"
	fi
	shift
done

if [ -z "$plps" ]; then
	usage
	exit 2
fi

cli=${CXD2880:-cxd2880}
python=${SCAN_PLPS_PYTHON:-python3}
here=$(dirname "$0")
tmp=$(mktemp "${TMPDIR:-/tmp}/scan-plps.XXXXXX") || exit 2
trap 'rm -f "$tmp"' EXIT INT TERM

if ! "$cli" scan --bus "$bus" --system t2 --plp all --require-ts-lock \
	--json --start "$freq" --end "$freq" --step 1 "$@" >"$tmp"; then
	echo "scan_plps.sh: scan failed" >&2
	exit 2
fi

"$python" "$here/scan_plps.py" "$plps" "$tmp"
