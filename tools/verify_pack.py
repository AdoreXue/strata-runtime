#!/usr/bin/env python3
"""Verify a published resource pack against the MANIFEST.json inside it.

The point of this check is that a pack a launcher downloads is exactly the
pack we built: nothing missing, nothing extra, nothing silently swapped by a
mirror.  MANIFEST.json and README.txt are documentation, so they are not
listed in the manifest themselves; every other file must be listed and must
match its recorded size and sha256.

    python3 tools/verify_pack.py out/pack/strata-native-arm64-v8a.zip
    python3 tools/verify_pack.py out/pack/strata-lwjgl-3.3.1-arm64-v8a.zip \
        --expect-natives 5 --expect-jars 7 --forbid libglfw.so
"""

import argparse
import hashlib
import json
import os
import sys
import tempfile
import zipfile

DOCUMENTATION = {"MANIFEST.json", "README.txt"}


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("archive", help="the .zip to verify")
    parser.add_argument("--expect-natives", type=int, default=None,
                        help="number of files under natives/ the pack must hold")
    parser.add_argument("--expect-jars", type=int, default=None,
                        help="number of .jar files the pack must hold")
    parser.add_argument("--forbid", action="append", default=[],
                        help="basename that must not appear (may be repeated)")
    args = parser.parse_args()

    problems = []
    with tempfile.TemporaryDirectory() as target:
        try:
            with zipfile.ZipFile(args.archive) as archive:
                archive.extractall(target)
        except (zipfile.BadZipFile, OSError) as error:
            print("cannot open %s: %s" % (args.archive, error))
            return 2

        manifest_path = os.path.join(target, "MANIFEST.json")
        if not os.path.isfile(manifest_path):
            print("pack has no MANIFEST.json: %s" % args.archive)
            return 2
        with open(manifest_path, "r", encoding="utf-8") as handle:
            manifest = json.load(handle)

        listed = {}
        for entry in manifest.get("files", []):
            listed[entry["path"]] = entry

        on_disk = set()
        for root, _, names in os.walk(target):
            for name in names:
                rel = os.path.relpath(os.path.join(root, name), target)
                if rel not in DOCUMENTATION:
                    on_disk.add(rel)

        for path, entry in listed.items():
            if path.startswith("/") or ".." in path.split("/"):
                problems.append("manifest lists a path outside the pack: " + path)
                continue
            if path not in on_disk:
                problems.append("manifest lists a missing file: " + path)
                continue
            full = os.path.join(target, path)
            if os.path.getsize(full) != entry["size"]:
                problems.append("size mismatch: " + path)
            if sha256_of(full) != entry["sha256"]:
                problems.append("sha mismatch: " + path)

        for path in sorted(on_disk - set(listed)):
            problems.append("file the manifest does not describe: " + path)

        for name in args.forbid:
            for path in sorted(on_disk):
                if os.path.basename(path) == name:
                    problems.append("%s must not be in this pack: %s" % (name, path))

        natives = [path for path in on_disk if path.startswith("natives/")]
        jars = [path for path in on_disk if path.endswith(".jar")]
        if args.expect_natives is not None and len(natives) != args.expect_natives:
            problems.append("expected %d natives, found %d" % (args.expect_natives, len(natives)))
        if args.expect_jars is not None and len(jars) != args.expect_jars:
            problems.append("expected %d java jars, found %d" % (args.expect_jars, len(jars)))

        for problem in problems:
            print("::error::" + problem)
        if problems:
            return 1

        print("pack matches MANIFEST.json: %d files, %d jars, %d natives"
              % (len(listed), len(jars), len(natives)))
        for path in sorted(on_disk):
            print("  " + path)
        return 0


if __name__ == "__main__":
    sys.exit(main())
