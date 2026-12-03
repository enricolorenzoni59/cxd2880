#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Capture a short TS from one tuner and validate it.
#
#   capture_rate.sh BUS FREQUENCY SYSTEM SECONDS
#   capture_rate.sh spi1.0 602M t 5
#
# The demo CLI streams to stdout and its status lines stay on stderr. The TS
# goes through check_stream.py, which prints the JSON summary. The exit status
# is check_stream.py's, or the CLI's if the CLI failed first.

set -u
set -o pipefail

usage() {
	cat >&2 <<'EOF'
usage: capture_rate.sh BUS FREQUENCY SYSTEM SECONDS

  BUS        spi token or node, e.g. spi1.0 or /dev/spidev1.0
  FREQUENCY  centre frequency, e.g. 602M or 602000000
  SYSTEM     auto, t or t2
  SECONDS    capture length, a positive integer

environment:
  CXD2880       CLI to run (default: cxd2880)
  CHECK_STREAM  validator (default: check_stream.py next to this script)
  PYTHON        Python 3 interpreter (default: python3)
EOF
}

if [ "$#" -ne 4 ]; then
	usage
	exit 2
fi

bus=$1
freq=$2
system=$3
seconds=$4

case $seconds in
''|*[!0-9]*|0)
	echo "capture_rate.sh: SECONDS must be a positive integer" >&2
	exit 2
	;;
esac

case $system in
auto|t|t2) ;;
*)
	echo "capture_rate.sh: SYSTEM must be auto, t or t2" >&2
	exit 2
	;;
esac

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
cli=${CXD2880:-cxd2880}
checker=${CHECK_STREAM:-$here/check_stream.py}
python=${PYTHON:-python3}

"$cli" --quiet --bus "$bus" --freq "$freq" --system "$system" \
	--seconds "$seconds" | "$python" "$checker"
