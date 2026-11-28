#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Self-hosted runners must never execute a fork's pull request.

The runners are real machines with passwordless sudo. While the repository was
private that was harmless; as soon as it is public, anybody can open a pull
request that changes a workflow or a test and have it run there. Every job that
uses a self-hosted runner in a workflow that triggers on pull_request therefore
has to carry a guard on the pull request's source repository, or be restricted
to tags, which a fork cannot push here.

The check is textual on purpose: no YAML dependency, and it reads the same
files GitHub runs.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"

GUARD = "head.repo.full_name"
TAG_ONLY = "ref_type == 'tag'"

JOB = re.compile(r"^  ([A-Za-z0-9_.-]+):\s*$")
KEY = re.compile(r"^    ([a-z-]+):(.*)$")
EVENT = re.compile(r"^  ([a-z_]+):")


def triggers(text):
    """Events the workflow subscribes to."""
    lines = text.splitlines()
    events = set()
    inside = False
    for line in lines:
        if line.rstrip() == "on:":
            inside = True
            continue
        if not inside:
            continue
        if line and not line.startswith(" "):
            break
        match = EVENT.match(line)
        if match:
            events.add(match.group(1))
    return events


def jobs(text):
    """Yield (name, body lines) for every job."""
    lines = text.splitlines()
    try:
        start = next(i for i, line in enumerate(lines) if line.rstrip() == "jobs:") + 1
    except StopIteration:
        return
    name, body = None, []
    for line in lines[start:]:
        match = JOB.match(line)
        if match:
            if name:
                yield name, body
            name, body = match.group(1), []
            continue
        if line and not line.startswith(" "):
            break
        if name:
            body.append(line)
    if name:
        yield name, body


def field(body, wanted):
    """Value of a job key, including block scalars spread over several lines."""
    chunks = []
    collecting = False
    for line in body:
        match = KEY.match(line)
        if match:
            collecting = match.group(1) == wanted
            if collecting:
                chunks.append(match.group(2))
            continue
        if collecting and line.startswith(" "):
            chunks.append(line)
        elif collecting and not line.startswith(" "):
            collecting = False
    return "\n".join(chunks)


def main():
    failures = []
    for path in sorted(WORKFLOWS.glob("*.yml")):
        text = path.read_text(encoding="utf-8")
        events = triggers(text)
        for name, body in jobs(text):
            if "self-hosted" not in field(body, "runs-on"):
                continue
            condition = field(body, "if")
            if GUARD in condition or TAG_ONLY in condition:
                continue
            if "pull_request" in events:
                failures.append(
                    f"{path.name}:{name}: self-hosted job reachable from a "
                    "fork pull request"
                )
    if failures:
        print("self-hosted jobs without a fork guard:", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        print(
            "add an 'if:' with head.repo.full_name == github.repository, or "
            "restrict the job to tags",
            file=sys.stderr,
        )
        return 1
    print("workflow fork guards ok.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
