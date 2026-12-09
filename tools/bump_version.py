#!/usr/bin/env python3
"""Prints the version name CI will stamp, bumping the counter only when it must.

Local doc: strata-docs/versioning.md.

- alpha (default): the counter IS the CI run number (versionName alpha.<run> and
  versionCode 10000+<run> are derived from the same number), so there is nothing
  to bump and nothing to commit. This tool just shows the shape.
- rc: bumps VERSION-PRERELEASE (the "x" in 0.1.0-rc.x) and prints the name.
- release: prints the plain x.y.z from VERSION; the counter is left alone.

Usage:
  python3 tools/bump_version.py               # what an alpha build will call itself
  python3 tools/bump_version.py --channel rc  # bump the rc counter and print it
  python3 tools/bump_version.py --show        # print without bumping
"""
import argparse
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
VERSION = ROOT / "VERSION"
COUNTER = ROOT / "VERSION-PRERELEASE"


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


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--channel", default="alpha", choices=["alpha", "rc", "release"])
    parser.add_argument("--show", action="store_true", help="print without bumping")
    args = parser.parse_args()

    if not VERSION.exists():
        sys.exit(f"missing {VERSION}")
    base = read_text(VERSION)
    if base.count(".") != 2 or not all(p.isdigit() for p in base.split(".")):
        sys.exit(f"VERSION must be x.y.z, got {base!r}")

    if args.channel == "alpha":
        print(f"{base}-alpha.<run>")
        print("counter=run (derived from versionCode; nothing to bump or commit)")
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
