#!/usr/bin/env python3
"""Shows the version name CI will stamp, and manages the per-line alpha counter.

Local doc: strata-docs/versioning.md.

Files this tool owns:
- VERSION           the release line, e.g. 0.1.0
- VERSION-BASELINE  the CI run number at which the CURRENT line started
- VERSION-PRERELEASE the rc counter (the "x" in 0.1.0-rc.x)

- alpha (default): versionName is alpha.<run - baseline> and versionCode is
  10000 + <run>, so nobody edits a counter per build. The counter restarts at 1
  whenever VERSION moves to a new line and `--new-line` records the run it
  started from.
- rc: bumps VERSION-PRERELEASE and prints the name.
- release: prints the plain x.y.z from VERSION; the counter is left alone.

Usage:
  python3 tools/bump_version.py                 # shape of the next alpha build
  python3 tools/bump_version.py --new-line      # after bumping VERSION: reset alpha to 1
  python3 tools/bump_version.py --channel rc    # bump the rc counter and print it
  python3 tools/bump_version.py --show          # print without writing anything
"""
import argparse
import json
import os
import pathlib
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
VERSION = ROOT / "VERSION"
BASELINE = ROOT / "VERSION-BASELINE"
COUNTER = ROOT / "VERSION-PRERELEASE"
REPO = "AdoreXue/strata-runtime"


def read_text(path: pathlib.Path) -> str:
    return path.read_text(encoding="utf-8").strip()


def parse_int(raw: str, where: str) -> int:
    try:
        value = int(raw)
    except ValueError:
        sys.exit(f"{where} must be a number, got {raw!r}")
    if value < 0:
        sys.exit(f"{where} must not be negative, got {value}")
    return value


def latest_run_number(token: str) -> int:
    """Newest CI run number on main, which is what a new line starts at."""
    url = (f"https://api.github.com/repos/{REPO}/actions/runs"
           "?branch=main&per_page=1&exclude_pull_requests=true")
    req = urllib.request.Request(url)
    req.add_header("Accept", "application/vnd.github+json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(req, timeout=30) as resp:
        payload = json.loads(resp.read().decode("utf-8-sig"))
    runs = payload.get("workflow_runs") or []
    if not runs:
        sys.exit("no workflow runs found; pass --run <number> instead")
    return int(runs[0]["run_number"])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--channel", default="alpha", choices=["alpha", "rc", "release"])
    parser.add_argument("--show", action="store_true", help="print without writing")
    parser.add_argument("--new-line", action="store_true",
                        help="VERSION just changed: set VERSION-BASELINE so alpha restarts at 1")
    parser.add_argument("--run", type=int,
                        help="with --new-line: the run number to subtract (default: query GitHub)")
    args = parser.parse_args()

    if not VERSION.exists():
        sys.exit(f"missing {VERSION}")
    base = read_text(VERSION)
    if base.count(".") != 2 or not all(p.isdigit() for p in base.split(".")):
        sys.exit(f"VERSION must be x.y.z, got {base!r}")

    if args.new_line:
        if args.show:
            sys.exit("--new-line writes VERSION-BASELINE; drop --show")
        token = os.environ.get("GITHUB_TOKEN") or os.environ.get("PAT") or ""
        run = args.run if args.run is not None else latest_run_number(token)
        if run < 0:
            sys.exit(f"--run must not be negative, got {run}")
        BASELINE.write_text(f"{run}\n", encoding="utf-8")
        print(f"baseline={run} (run at which {base} starts)")
        print(f"next alpha build of {base} is {base}-alpha.1")
        print("commit VERSION, VERSION-BASELINE and VERSION-PRERELEASE together")
        return 0

    if args.channel == "alpha":
        baseline = parse_int(read_text(BASELINE), "VERSION-BASELINE") if BASELINE.exists() else 0
        print(f"{base}-alpha.<run - {baseline}>")
        print(f"baseline={baseline} (alpha restart point of this line; bump with --new-line)")
        print("counter=derived from the CI run number; nothing to bump or commit per build")
        return 0

    if args.channel == "release":
        print(base)
        print("counter unchanged")
        return 0

    if not COUNTER.exists():
        sys.exit(f"missing {COUNTER}")
    counter = parse_int(read_text(COUNTER), "VERSION-PRERELEASE")
    if not args.show:
        counter += 1
        COUNTER.write_text(f"{counter}\n", encoding="utf-8")
    print(f"{base}-rc.{counter}")
    print(f"counter={counter}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
