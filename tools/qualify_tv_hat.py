#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Qualify the installed CXD2880 DKMS candidate on a reserved TV HAT."""

import argparse
from contextlib import contextmanager
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import select
import signal
import subprocess
import sys
import time


TS_SIZE = 188
PCR_HZ = 27_000_000
PCR_WRAP = (1 << 33) * 300
TS_ERRORS = ("clear_err", "info_err", "read_err", "overflow", "underflow")
# Continuity jumps are bounded, not forbidden: the multiplex makes them.
CONTINUITY_ERROR_LIMIT = 100
TS_COUNTERS = ("starts", "pkts", *TS_ERRORS)


class TransportStats:
    """Analyse 188-byte DVB DVR packets with bounded memory."""

    def __init__(self):
        self.tail = b""
        self.last_payload = {}
        self.last_pcr = {}
        self.pids = set()
        self.counts = dict.fromkeys((
            "packets", "sync_errors", "malformed_packets", "transport_errors",
            "continuity_errors", "duplicate_packets", "pcr_samples",
            "pcr_gaps_over_200ms", "signalled_discontinuities",
        ), 0)

    def feed(self, data):
        data = self.tail + data
        end = len(data) - len(data) % TS_SIZE
        self.tail = data[end:]
        self.counts["packets"] += end // TS_SIZE
        for offset in range(0, end, TS_SIZE):
            self.packet(data[offset:offset + TS_SIZE])

    def packet(self, packet):
        if packet[0] != 0x47:
            self.counts["sync_errors"] += 1
            return
        pid = ((packet[1] & 0x1F) << 8) | packet[2]
        if pid == 0x1FFF:
            return
        self.pids.add(pid)
        if packet[1] & 0x80:
            self.counts["transport_errors"] += 1
        cc = packet[3] & 0xF
        control = (packet[3] >> 4) & 3
        length = packet[4] if control & 2 else 0
        if control == 0 or (control == 2 and length != 183) or (
                control == 3 and length > 182):
            self.counts["malformed_packets"] += 1
            return
        flags = packet[5] if length else 0
        previous = self.last_payload.get(pid)
        if control & 1 and previous == (cc, packet):
            self.counts["duplicate_packets"] += 1
            return
        if flags & 0x80:
            self.counts["signalled_discontinuities"] += 1
            self.last_payload.pop(pid, None)
            self.last_pcr.pop(pid, None)
        elif previous:
            expected = (previous[0] + (control & 1)) & 0xF
            if cc != expected:
                self.counts["continuity_errors"] += 1
        if control & 1:
            self.last_payload[pid] = cc, packet
        if flags & 0x10:
            if length < 7:
                self.counts["malformed_packets"] += 1
                return
            raw = int.from_bytes(packet[6:12], "big")
            extension = raw & 0x1FF
            if extension >= 300:
                self.counts["malformed_packets"] += 1
                return
            pcr = (raw >> 15) * 300 + extension
            last = self.last_pcr.get(pid)
            if last is not None and (pcr - last) % PCR_WRAP > PCR_HZ // 5:
                self.counts["pcr_gaps_over_200ms"] += 1
            self.last_pcr[pid] = pcr
            self.counts["pcr_samples"] += 1

    def result(self, elapsed):
        return {
            **self.counts,
            "pid_count": len(self.pids),
            "partial_bytes": len(self.tail),
            "bitrate_mbit": (self.counts["packets"] * TS_SIZE * 8 /
                             (elapsed * 1e6)) if elapsed else None,
        }


class KernelWarnings:
    """Collect new kernel warnings from an independent /dev/kmsg cursor."""

    def __init__(self):
        self.count = 0
        self.samples = []
        self.lost = False
        self.sequence = None

    def sample(self, fd):
        # Limit each drain so a noisy kernel cannot starve the TS reader.
        for _ in range(256):
            try:
                record = os.read(fd, 65536)
            except BlockingIOError:
                break
            except OSError as error:
                if error.errno != errno.EPIPE:
                    raise
                self.lost = True
                continue
            if not record:
                break
            header, message = record.split(b";", 1)
            priority, sequence, *_ = header.split(b",")
            sequence = int(sequence)
            if self.sequence is not None and sequence != self.sequence + 1:
                self.lost = True
            self.sequence = sequence
            # The priority field combines facility and severity. Ignore
            # userspace records written to /dev/kmsg.
            if int(priority) <= 4:
                self.count += 1
                if len(self.samples) < 50:
                    self.samples.append(message.decode(errors="replace").strip())


def command_output(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True,
                          timeout=15).stdout.strip()


def candidate_identity(deb, modules):
    package, version = command_output(
        "dpkg-deb", "-W", "--showformat=${Package}\\n${Version}", str(deb)
    ).splitlines()
    revision = re.fullmatch(r"1\.4\.1\+rebuild\.\d+\.g([0-9a-f]{7,40})", version)
    if package != "cxd2880-kmod-dkms" or not revision:
        raise ValueError(f"{deb}: expected a stamped cxd2880-kmod-dkms candidate")
    loaded = {}
    for module in ("cxd2880", "cxd2880_spi"):
        loaded[module] = (modules / module / "version").read_text().strip()
        if loaded[module] != version:
            raise ValueError(
                f"loaded {module} version {loaded[module]} differs from {version}"
            )
    return {
        "file": deb.name,
        "version": version,
        "source_revision": revision[1],
        "sha256": hashlib.sha256(deb.read_bytes()).hexdigest(),
        "loaded_module_versions": loaded,
    }


def find_frontend(dvb_class, spi):
    matches = []
    for frontend in dvb_class.glob("dvb*.frontend*"):
        match = re.fullmatch(r"dvb(\d+)\.frontend(\d+)", frontend.name)
        if match and (frontend / "device").resolve(strict=False).name == spi:
            matches.append((int(match[1]), int(match[2])))
    if len(matches) != 1:
        raise ValueError(f"expected exactly one DVB frontend for {spi}, got {matches}")
    return matches[0]


def read_fields(path):
    # chip_id puts both fields on one line, unlike status_fast and ts.
    return dict(field.split("=", 1) for field in path.read_text().split()
                if "=" in field)


def ts_counter_delta(start, end):
    delta = {}
    for key in TS_COUNTERS:
        if key not in start or key not in end:
            raise ValueError(f"TS counter {key} is missing")
        delta[key] = int(end[key]) - int(start[key])
        if delta[key] < 0:
            raise ValueError(f"TS counter {key} reset or wrapped during capture")
    return delta


def stop_capture(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


@contextmanager
def capture_stream(command_for_output):
    # libdvbv5 can write diagnostics to stdout even when zap is silent.
    # Give its recording file a separate inherited pipe.
    read_fd, write_fd = os.pipe()
    with os.fdopen(read_fd, "rb", buffering=0) as stream:
        try:
            process = subprocess.Popen(
                command_for_output(f"/dev/fd/{write_fd}"),
                pass_fds=(write_fd,), stdout=2,
            )
        finally:
            os.close(write_fd)
        with process:
            try:
                yield process, stream
            finally:
                stop_capture(process)


def capture_failures(transport, ts_delta, lock_samples, unlocked_samples,
                     error):
    """What makes a capture fail: our losses, or a stream too broken to use.

    A multiplex can announce a discontinuity in the adaptation field, or jump
    the continuity counter without announcing it: neither proves that the
    receiver lost a packet, and a 24 h capture of 1.12 billion packets with
    fifteen of them is a broadcaster-side event. Signalled discontinuities
    are informational; continuity errors are bounded instead, so a stream
    that is falling apart still fails. What does prove a loss on our side is
    checked on its own: the demod packet errors and the TS ring's drops.
    """
    failures = []
    if error:
        failures.append(error)
    if not lock_samples or unlocked_samples:
        failures.append("transport lock was unavailable during capture")
    if not transport["pcr_samples"]:
        failures.append("no PCR timestamps observed")
    for counter in ("sync_errors", "malformed_packets", "transport_errors",
                    "pcr_gaps_over_200ms"):
        if transport[counter]:
            failures.append(f"{counter}={transport[counter]}")
    if transport["continuity_errors"] > CONTINUITY_ERROR_LIMIT:
        failures.append(
            f"continuity_errors={transport['continuity_errors']}"
            f" > {CONTINUITY_ERROR_LIMIT}")
    for counter in TS_ERRORS:
        if ts_delta[counter]:
            failures.append(f"TS {counter} increased by {ts_delta[counter]}")
    if ts_delta["pkts"] == 0:
        failures.append("TS packet counter did not advance")

    return failures


def capture(command_for_output, seconds, ts_file, status_file, sample_kernel):
    analyzer = TransportStats()
    before = read_fields(ts_file)
    status = {}
    lock_samples = unlocked_samples = 0
    started = deadline = last_data = None
    next_sample = 0
    tune_deadline = time.monotonic() + 30
    error = None
    complete = False
    with capture_stream(command_for_output) as (zap, stream):
        while True:
            now = time.monotonic()
            if started is not None and (now >= next_sample or now >= deadline):
                status = read_fields(status_file)
                lock_samples += 1
                unlocked_samples += status.get("ts_lock") != "1"
                next_sample = now + 5
            sample_kernel()
            if last_data is not None and now - last_data >= 5:
                error = "no TS data arrived for five seconds during capture"
                break
            if started is not None and now >= deadline:
                complete = True
                break
            remaining = (deadline if started is not None else tune_deadline) - now
            if remaining <= 0:
                error = "no TS data arrived within the tune timeout"
                break
            if not select.select([stream], [], [], min(1, remaining))[0]:
                continue
            chunk = os.read(stream.fileno(), TS_SIZE * 512)
            if not chunk:
                error = f"dvbv5-zap exited early (status {zap.wait(timeout=5)})"
                break
            last_data = time.monotonic()
            if started is None:
                started = last_data
                deadline = started + seconds
            analyzer.feed(chunk)
        elapsed = time.monotonic() - started if started is not None else 0
        after = read_fields(ts_file)

    transport = analyzer.result(elapsed)
    ts_delta = ts_counter_delta(before, after)
    failures = capture_failures(transport, ts_delta, lock_samples,
                               unlocked_samples, error)

    return {
        "passed": not failures,
        "completed": complete,
        "error": error,
        "failures": failures,
        "seconds": round(elapsed, 3),
        "continuity_error_limit": CONTINUITY_ERROR_LIMIT,
        "transport": transport,
        "lock_samples": lock_samples,
        "unlocked_samples": unlocked_samples,
        "status_fast": status,
        "ts_start": before,
        "ts_end": after,
        "ts_delta": ts_delta,
    }


def run(args):
    kernel_warnings = KernelWarnings()
    candidate = candidate_identity(args.deb, Path("/sys/module"))
    adapter, frontend = find_frontend(Path("/sys/class/dvb"), args.spi)
    ts_file = args.debugfs / "cxd2880_spi" / args.spi / "ts"
    status_file = args.debugfs / "cxd2880" / args.spi / "status_fast"
    if read_fields(ts_file).get("feed_count") != "0":
        raise ValueError(f"{args.spi}: reserve the tuner with no active feeds")
    chip_id = read_fields(status_file.with_name("chip_id"))
    if chip_id.get("valid") != "1":
        raise ValueError(f"{args.spi}: invalid chip ID: {chip_id}")

    fd = os.open("/dev/kmsg", os.O_RDONLY | os.O_NONBLOCK)
    try:
        os.lseek(fd, 0, os.SEEK_END)
        captures = []
        zap = ["dvbv5-zap", "-a", str(adapter), "-f", str(frontend),
               "-d", "0", "-c", str(args.channels), "-s", "-s", "-P", "-r"]
        for channel in args.channel:
            result = capture(
                lambda output: [*zap, "-o", output, "--", channel],
                args.seconds, ts_file, status_file, lambda: kernel_warnings.sample(fd),
            )
            captures.append({"channel": channel, **result})
        kernel_warnings.sample(fd)
    finally:
        os.close(fd)

    passed = (all(result["passed"] for result in captures)
              and not kernel_warnings.count and not kernel_warnings.lost)
    return {
        "passed": passed,
        "candidate": candidate,
        "kernel": os.uname().release,
        "spi": args.spi,
        "adapter": adapter,
        "frontend": frontend,
        "chip_id": chip_id,
        "mode": args.mode,
        "captures": captures,
        "kernel_warning_count": kernel_warnings.count,
        "kernel_warning_samples": kernel_warnings.samples,
        "kernel_log_lost": kernel_warnings.lost,
    }


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deb", required=True, type=Path,
                        help="the candidate package already installed and loaded")
    parser.add_argument("--spi", required=True, help="physical SPI device, e.g. spi1.0")
    parser.add_argument("--channels", required=True, type=Path,
                        help="local dvbv5-zap channel configuration")
    parser.add_argument("--channel", required=True, action="append",
                        help="named entry in --channels (repeatable in smoke mode)")
    parser.add_argument("--mode", choices=("smoke", "soak"), default="smoke")
    parser.add_argument("--seconds", type=int, help="override capture duration per channel")
    parser.add_argument("--debugfs", type=Path, default=Path("/sys/kernel/debug"),
                        help="mounted debugfs directory")
    args = parser.parse_args()
    if not re.fullmatch(r"spi\d+\.\d+", args.spi):
        parser.error("--spi must be a physical SPI name such as spi1.0")
    if args.mode == "soak" and len(args.channel) != 1:
        parser.error("soak mode takes exactly one --channel")
    if args.seconds is None:
        args.seconds = 86400 if args.mode == "soak" else 600
    if args.seconds < 1:
        parser.error("--seconds must be positive")
    return args


def interrupt(signum, frame):
    raise KeyboardInterrupt


def main():
    args = parse_args()
    signal.signal(signal.SIGTERM, interrupt)
    try:
        report = run(args)
    except KeyboardInterrupt:
        report = {"passed": False, "error": "interrupted"}
    except subprocess.CalledProcessError as error:
        report = {"passed": False, "error": error.stderr.strip() or str(error)}
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        report = {"passed": False, "error": str(error)}
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
