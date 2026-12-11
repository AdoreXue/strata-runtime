#!/usr/bin/env python3
"""ADR-0002 guard: every Rust FFI entry must run its body through the panic firewall.

A24/A30 in the plan state that `panic` may not cross the C ABI: every
`pub extern "C"` / `pub extern "system"` definition has to reach
`boundary::catch` through one of the three adapters in lib.rs
(`ffi_status`, `ffi_value`, `ffi_void`). The compiler cannot check that, so this
script does: it finds each exported entry and looks at the first statement of its
body. Exit code 1 lists the offenders.

Declarations inside an `extern "C" { ... }` block are not definitions and are
skipped -- they carry no body to guard.
"""

import glob
import os
import re
import sys

SRC = os.environ.get("STRATA_FFI_SRC") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "rust", "strata", "src")
ADAPTERS = ("ffi_status", "ffi_value", "ffi_void")

# A scan that finds nothing must not read as a pass: a moved directory or a
# renamed pattern would otherwise turn this check into decoration. lib.rs alone
# exports 30 entries, so anything below this floor means the scan went blind.
MIN_ENTRIES = 30

ENTRY = re.compile(r'^\s*pub\s+(?:unsafe\s+)?extern\s+"')
SIGNATURE_END = re.compile(r'\)\s*(->[^{]*)?\{?\s*$')
FN_NAME = re.compile(r"fn\s+(\w+)")


def first_statement(lines, start):
    """The first non-empty line after the signature line `start`."""
    for line in lines[start + 1:start + 8]:
        stripped = line.strip()
        if stripped:
            return stripped
    return ""


def main():
    total = 0
    unguarded = []
    for path in sorted(glob.glob(os.path.join(SRC, "*.rs"))):
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
        i = 0
        while i < len(lines):
            if not ENTRY.match(lines[i]):
                i += 1
                continue
            # Walk to the line where the signature closes.
            j = i
            signature = lines[j]
            while not SIGNATURE_END.search(lines[j]) and j - i <= 12:
                j += 1
                if j >= len(lines):
                    break
                signature += " " + lines[j].strip()
            match = FN_NAME.search(signature)
            name = match.group(1) if match else "<unknown>"
            body = first_statement(lines, j)
            total += 1
            if not body.startswith(ADAPTERS):
                unguarded.append((os.path.basename(path), i + 1, name, body[:60]))
            i = j + 1

    print(f"ffi entries found: {total}")
    if total < MIN_ENTRIES:
        print(f"ERROR: only {total} entries found, expected at least {MIN_ENTRIES}.")
        print("The scan is probably looking at the wrong tree; refusing to pass.")
        return 1
    if unguarded:
        print(f"unguarded entries: {len(unguarded)}")
        for where, line, name, body in unguarded:
            print(f"  {where}:{line} {name} -> {body}")
        print("every entry must call ffi_status/ffi_value/ffi_void as its first statement")
        return 1
    print("every entry runs inside the panic firewall")
    return 0


if __name__ == "__main__":
    sys.exit(main())