#!/usr/bin/env python3
"""Bumps the prerelease counter and prints the version that CI will stamp.

The counter lives in VERSION-PRERELEASE at the repo root and is the "x" in
0.1.0-alpha.x / 0.1.0-rc.x (local doc: strata-docs/versioning.md). It is bumped
once per published build, and the bump is committed together with the code for
that build so the APK name and the repository agree.

Usage:
  python3 tools/bump_version.py            # bump by 1, print the lines
  python3 tools/bump_version.py --show     # print without bumping
  python3 tools/bump_version.py --channel rc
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
    if not COUNTER.exists():
        sys.exit(f"missing {COUNTER}")
    base = read_text(VERSION)
    if base.count(".") != 2 or not all(p.isdigit() for p in base.split(".")):
        sys.exit(f"VERSION must be x.y.z, got {base!r}")
    counter = parse_int(read_text(COUNTER), "VERSION-PRERELEASE")

    if not args.show:
        counter += 1
        COUNTER.write_text(f"{counter}\n", encoding="utf-8")

    if args.channel == "release":
        name = base
    else:
        name = f"{base}-{args.channel}.{counter}"
    print(name)
    print(f"counter={counter}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
