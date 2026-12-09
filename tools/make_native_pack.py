#!/usr/bin/env python3
"""Package the Strata core for a launcher that lives in another repository.

The launcher (AdoreXue/Strata-Launcher) is a different package name, so its
process loads this core with System.loadLibrary("strata") and speaks only the C
ABI in include/strata/strata.h (ADR-0019).  To do that it needs three things
that cannot be pulled out of this repository's Actions artifacts without a
token, so they are published as one release asset:

    lib/arm64-v8a/libstrata.so      the core
    lib/arm64-v8a/libGL.so          path A: GL 3.3 -> GLES 3.2 (ADR-0009)
    lib/arm64-v8a/libglfw.so        the GLFW layer the game runs against
    lib/arm64-v8a/libc++_shared.so  the core and the layer are C++
    include/strata/*.h              the contract it compiles against
    MANIFEST.json                   paths, sizes, sha256, ABI version

What is deliberately absent: libstratum_sample_triangle.so (that is the test
plugin of the debug app, not part of the contract) and anything that would let
a launcher link the core at build time instead of loading it at run time.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import zipfile

ABI = "arm64-v8a"
LIBS = ["libstrata.so", "libGL.so", "libglfw.so", "libc++_shared.so"]
HEADERS = ["include/strata/strata.h", "include/strata/plugin.h"]
EM_AARCH64 = 0xB7


def log(message):
    print(message, flush=True)


def check_elf(name, data):
    if not data.startswith(b"\x7fELF"):
        raise SystemExit("%s: not an ELF file" % name)
    if data[4] != 2:
        raise SystemExit("%s: not ELF64" % name)
    if int.from_bytes(data[18:20], "little") != EM_AARCH64:
        raise SystemExit("%s: not AArch64" % name)
    if int.from_bytes(data[16:18], "little") != 3:
        raise SystemExit("%s: not a shared object" % name)


def abi_version(header):
    text = open(header, encoding="utf-8").read()
    parts = []
    for part in ("MAJOR", "MINOR", "PATCH"):
        match = re.search(r"#define\s+STRATA_ABI_%s\s+(\d+)" % part, text)
        if not match:
            raise SystemExit("include/strata/strata.h has no STRATA_ABI_%s" % part)
        parts.append(match.group(1))
    return ".".join(parts)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--libs", required=True, help="directory holding the built .so files")
    parser.add_argument("--out", default="out/pack")
    args = parser.parse_args()

    staging = os.path.join(args.out, "strata-native-" + ABI)
    if os.path.isdir(staging):
        shutil.rmtree(staging)
    os.makedirs(staging)

    version = abi_version("include/strata/strata.h")
    log("ABI version %s" % version)

    files = []
    for name in LIBS:
        source = os.path.join(args.libs, name)
        if not os.path.isfile(source):
            raise SystemExit("%s is missing from %s" % (name, args.libs))
        data = open(source, "rb").read()
        check_elf(name, data)
        target = os.path.join(staging, "lib", ABI, name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        open(target, "wb").write(data)
        digest = hashlib.sha256(data).hexdigest()
        files.append({"path": "lib/%s/%s" % (ABI, name), "size": len(data), "sha256": digest})
        log("  ok   %-22s %9d bytes %s..." % (name, len(data), digest[:16]))

    for header in HEADERS:
        if not os.path.isfile(header):
            raise SystemExit("%s is missing" % header)
        data = open(header, "rb").read()
        target = os.path.join(staging, header)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        open(target, "wb").write(data)
        files.append({"path": header, "size": len(data),
                      "sha256": hashlib.sha256(data).hexdigest()})

    manifest = {
        "schema": 1,
        "name": "strata-native",
        "abi": ABI,
        "abiVersion": version,
        "package": "com.strata.core",
        "apiLevel": 29,
        "notes": {
            "load": "System.loadLibrary(\"strata\"), then stratum_runtime_init, "
                    "stratum_jvm_boot, stratum_jvm_run_main_args (structure sizes 48/48/56/340)",
            "gl": "set org.lwjgl.opengl.libname=libGL.so; libGL.so forwards GL 3.3 to the "
                  "device's GLES 3.2 and is the only swapper of the surface (ADR-0003)",
            "glfw": "libglfw.so is the layer the game calls; it draws into the surface the "
                    "core owns, so a launcher must not ship another GLFW",
            "natives": "put every lib/%s/*.so into the app's nativeLibraryDir and point "
                       "java.library.path plus org.lwjgl.librarypath at that directory" % ABI,
        },
        "files": files,
    }
    with open(os.path.join(staging, "MANIFEST.json"), "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, sort_keys=True)
        handle.write("\n")

    readme = (
        "Strata core %s for %s\n"
        "\n"
        "lib/arm64-v8a/libstrata.so      core; System.loadLibrary(\"strata\")\n"
        "lib/arm64-v8a/libGL.so          GL 3.3 to GLES 3.2 layer (path A), the only swapper\n"
        "lib/arm64-v8a/libglfw.so        the GLFW layer the game calls\n"
        "lib/arm64-v8a/libc++_shared.so  support library, place it next to the others\n"
        "include/strata/*.h              the C ABI the launcher compiles against\n"
        "\n"
        "Copy lib/%s/*.so into the app's nativeLibraryDir and set java.library.path and\n"
        "org.lwjgl.librarypath to that directory. Keep android:extractNativeLibs=\"true\";\n"
        "the game dlopens these by absolute path, which only works when the files exist.\n"
        "\n"
        "Call order: stratum_runtime_init, stratum_jvm_boot, stratum_jvm_run_main_args;\n"
        "to start again, stratum_jvm_shutdown first (one JVM per process).\n"
    ) % (version, ABI, ABI)
    with open(os.path.join(staging, "README.txt"), "w", encoding="utf-8") as handle:
        handle.write(readme)

    archive_name = "strata-native-%s.zip" % ABI
    archive_path = os.path.join(args.out, archive_name)
    with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for root, _, names in os.walk(staging):
            for name in sorted(names):
                full = os.path.join(root, name)
                info = zipfile.ZipInfo(os.path.relpath(full, staging), date_time=(1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                archive.writestr(info, open(full, "rb").read())

    digest = hashlib.sha256(open(archive_path, "rb").read()).hexdigest()
    with open(archive_path + ".sha256", "w", encoding="utf-8") as handle:
        handle.write("%s  %s\n" % (digest, archive_name))
    log("")
    log("pack    %s (%d bytes)" % (archive_path, os.path.getsize(archive_path)))
    log("sha256  %s" % digest)


if __name__ == "__main__":
    main()
