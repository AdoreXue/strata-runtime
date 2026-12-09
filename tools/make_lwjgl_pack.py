#!/usr/bin/env python3
"""Build the LWJGL 3.3.1 runtime pack Strata hands to a launcher.

Minecraft 1.20.1 lists seven org.lwjgl modules in versions/1.20.1/1.20.1.json
but every one of the jars it points at is a desktop build, and the desktop
natives cannot load on bionic.  This script assembles the set that can:

    libraries/org/lwjgl/<mod>/3.3.1/<mod>-3.3.1.jar   the seven Java jars
    natives/linux/arm64/*.so                          Android (bionic) natives
    MANIFEST.json                                     paths, sizes, sha256
    README.txt                                        how a launcher installs it

What it deliberately does NOT ship is libglfw.so.  GLFW has to come from the
Strata core (compat/glfw is the layer that drives the core's present sink and
frame loop); a stock GLFW would open its own window and render behind the
surface the core owns.  The pack says so in MANIFEST.json and README.txt.

Every download is pinned by sha256.  This is a supply-chain boundary: the jars
run inside the game's class loader and the .so files run with the game's
privileges, so a silently changed artifact is worse than a failed build.
"""

import argparse
import hashlib
import io
import json
import os
import subprocess
import sys
import urllib.request
import zipfile

LWJGL_VERSION = "3.3.1"
ABI = "arm64-v8a"

MAVEN_BASE = "https://repo1.maven.org/maven2"
# The Android natives come from a third-party release because LWJGL itself
# ships no bionic build.  Pinned to the tag that matches 3.3.1.
NEXIRA_TAG = "lwjgl-3.3.1"
NEXIRA_NATIVES = "lwjgl-3.3.1-natives-android-arm64.jar"
NEXIRA_HOST_NATIVES = "nexira-host-natives-android-arm64.jar"
NEXIRA_BASE = "https://github.com/Kitty-Hivens/nexira-android-lwjgl/releases/download/" + NEXIRA_TAG + "/"

# module -> (bytes, sha256) of the Maven jar
JARS = {
    "lwjgl": (724243, "cf83f90e32fb973ff5edfca4ef35f55ca51bb70a579b6a1f290744f552e8e484"),
    "lwjgl-glfw": (128801, "08bbc34eb752f863e37f83ab1c7b0c22f7cb26d0f8fb0a4a4a8c6028ac45b385"),
    "lwjgl-jemalloc": (36601, "ee49fc0a8d9456452e54cd6f777823eda666e2c63fc14d65b2fd2cc2cfed5dbe"),
    "lwjgl-openal": (88237, "7325ee1b91a8a10c0626c69b557a88f2df6ac1bdca0e52e2a92d324249f2cad0"),
    "lwjgl-opengl": (921563, "e436d2144f3a36fff772fd64233316809b795f390defd4d55660fc686e7c2834"),
    "lwjgl-stb": (112380, "64e5ccce2fc7cbcf0c834a5be8642d9e2498ce3fe31c14ff1df741878a3f8121"),
    "lwjgl-tinyfd": (6767, "488f51ed95f0fac48d1d87cb0e3bac08c012dcbf6ef3c1688685d708cdbccd56"),
}

NEXIRA_JAR = (350830, "05f0b4147992775a19db7ae547a6ec4a0832aaba6b665923a10ca1ab9af50366")
NEXIRA_HOST_JAR = (9367325, "b06cf315373b307fadbd7c7305652f069f3b324df4502a59a63a1bcc57e112b1")

# path inside the natives jar / host jar -> file name in the pack
NATIVES = {
    "linux/arm64/org/lwjgl/liblwjgl.so": "liblwjgl.so",
    "linux/arm64/org/lwjgl/opengl/liblwjgl_opengl.so": "liblwjgl_opengl.so",
    "linux/arm64/org/lwjgl/stb/liblwjgl_stb.so": "liblwjgl_stb.so",
    "linux/arm64/org/lwjgl/tinyfd/liblwjgl_tinyfd.so": "liblwjgl_tinyfd.so",
}
HOST_NATIVES = {"linux/arm64/libopenal.so": "libopenal.so"}
# A jar is only a jar if the classes the game actually reaches for are inside.
JAR_MARKERS = {
    "lwjgl": "org/lwjgl/system/Library.class",
    "lwjgl-glfw": "org/lwjgl/glfw/GLFW.class",
    "lwjgl-jemalloc": "org/lwjgl/system/jemalloc/JEmalloc.class",
    "lwjgl-openal": "org/lwjgl/openal/AL.class",
    "lwjgl-opengl": "org/lwjgl/opengl/GL.class",
    "lwjgl-stb": "org/lwjgl/stb/STBTruetype.class",
    "lwjgl-tinyfd": "org/lwjgl/util/tinyfd/TinyFileDialogs.class",
}
# Every .so in the pack must be an AArch64 Android build: a glibc build would
# pass a size check and then fail to link on the device.
EM_AARCH64 = 0xB7


def log(message):
    print(message, flush=True)


def fetch(url, mirror):
    if mirror:
        url = mirror.rstrip("/") + "/" + url
    request = urllib.request.Request(url, headers={"User-Agent": "strata-lwjgl-pack"})
    with urllib.request.urlopen(request, timeout=180) as response:
        return response.read()


def pinned(name, data, expected_size, expected_sha):
    if expected_size is not None and len(data) != expected_size:
        raise SystemExit("%s: %d bytes, pinned size is %d" % (name, len(data), expected_size))
    digest = hashlib.sha256(data).hexdigest()
    if digest != expected_sha:
        raise SystemExit("%s: sha256 %s, pinned %s" % (name, digest, expected_sha))
    log("  ok   %-32s %8d bytes %s" % (name, len(data), digest[:16] + "..."))
    return digest


def check_elf(name, data):
    if not data.startswith(b"\x7fELF"):
        raise SystemExit("%s: not an ELF file" % name)
    if data[4] != 2:
        raise SystemExit("%s: not ELF64" % name)
    machine = int.from_bytes(data[18:20], "little")
    if machine != EM_AARCH64:
        raise SystemExit("%s: e_machine 0x%x, expected AArch64" % (name, machine))
    if int.from_bytes(data[16:18], "little") != 3:
        raise SystemExit("%s: not a shared object" % name)


def needed(name, path):
    """Return DT_NEEDED entries; an Android build needs liblog or libdl+libc."""
    try:
        out = subprocess.run(["readelf", "-d", path], capture_output=True, text=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    return [line.split("[")[1].split("]")[0] for line in out.splitlines() if "NEEDED" in line]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="out/lwjgl-pack")
    parser.add_argument("--mirror", default=os.environ.get("MIRROR_PREFIX", ""),
                        help="prefix for GitHub URLs; only needed when release assets are unreachable")
    args = parser.parse_args()

    staging = os.path.join(args.out, "strata-lwjgl-%s-%s" % (LWJGL_VERSION, ABI))
    if os.path.isdir(staging):
        import shutil
        shutil.rmtree(staging)
    os.makedirs(staging)

    files = []

    def record(rel, data, source, kind):
        target = os.path.join(staging, rel)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "wb") as handle:
            handle.write(data)
        files.append({
            "path": rel,
            "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
            "kind": kind,
            "source": source,
        })

    log("== java jars (%s) ==" % LWJGL_VERSION)
    for module, (size, sha) in sorted(JARS.items()):
        url = "%s/org/lwjgl/%s/%s/%s-%s.jar" % (MAVEN_BASE, module, LWJGL_VERSION, module, LWJGL_VERSION)
        data = fetch(url, "")
        digest = pinned(module, data, size, sha)
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            if JAR_MARKERS[module] not in archive.namelist():
                raise SystemExit("%s: jar does not contain %s" % (module, JAR_MARKERS[module]))
        record("libraries/org/lwjgl/%s/%s/%s-%s.jar" % (module, LWJGL_VERSION, module, LWJGL_VERSION),
               data, url, "java")
        del digest

    log("== android natives (%s) ==" % NEXIRA_TAG)
    natives_jar = fetch(NEXIRA_BASE + NEXIRA_NATIVES, args.mirror)
    pinned(NEXIRA_NATIVES, natives_jar, *NEXIRA_JAR)
    host_jar = fetch(NEXIRA_BASE + NEXIRA_HOST_NATIVES, args.mirror)
    pinned(NEXIRA_HOST_NATIVES, host_jar, *NEXIRA_HOST_JAR)

    directories = {}
    with zipfile.ZipFile(io.BytesIO(natives_jar)) as archive:
        for inside, name in sorted(NATIVES.items()):
            data = archive.read(inside)
            check_elf(name, data)
            record("natives/linux/arm64/" + name, data, NEXIRA_BASE + NEXIRA_NATIVES, "native")
            directories[name] = data
    with zipfile.ZipFile(io.BytesIO(host_jar)) as archive:
        for inside, name in sorted(HOST_NATIVES.items()):
            data = archive.read(inside)
            check_elf(name, data)
            record("natives/linux/arm64/" + name, data, NEXIRA_BASE + NEXIRA_HOST_NATIVES, "native")
            directories[name] = data

    log("== what the device will link against ==")
    for name in sorted(directories):
        path = os.path.join(staging, "natives/linux/arm64", name)
        deps = needed(name, path)
        if deps is None:
            log("  ..   %-24s (readelf unavailable, ELF header checked only)" % name)
            continue
        bionic = any(dep in ("liblog.so", "libandroid.so") for dep in deps) or "libc.so" in deps
        if not bionic:
            raise SystemExit("%s: no bionic dependency in %s" % (name, deps))
        log("  ok   %-24s <- %s" % (name, ", ".join(deps)))

    manifest = {
        "schema": 1,
        "name": "strata-lwjgl-pack",
        "lwjglVersion": LWJGL_VERSION,
        "abi": ABI,
        "javaVersion": 17,
        "notes": {
            "glfw": "not included on purpose: libglfw.so comes from the Strata core "
                    "(strata-native-%s.zip), because the GLFW the game uses must draw "
                    "into the surface the core owns" % ABI,
            "jemalloc": "the jar is shipped for the class loader; there is no Android "
                        "liblwjgl_jemalloc.so in this pack because LWJGL does not build "
                        "one and the game only asks for it if a system property enables it",
            "install": "copy natives/linux/arm64/*.so into the app's nativeLibraryDir, add "
                       "libraries/**/*.jar to the game class path, and point "
                       "java.library.path plus org.lwjgl.librarypath at nativeLibraryDir",
        },
        "files": files,
    }
    with open(os.path.join(staging, "MANIFEST.json"), "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, sort_keys=True)
        handle.write("\n")

    readme = (
        "strata-lwjgl-pack %s for %s\n"
        "\n"
        "Java jars: libraries/org/lwjgl/<module>/%s/<module>-%s.jar (seven modules)\n"
        "Natives:   natives/linux/arm64/*.so (Android bionic builds)\n"
        "\n"
        "Install: copy every natives/linux/arm64/*.so into nativeLibraryDir, add the jars\n"
        "to the game class path, and set java.library.path and org.lwjgl.librarypath to\n"
        "nativeLibraryDir. Library name for GL is libGL.so (Strata's path A layer), not\n"
        "libGL.so.1, so also set org.lwjgl.opengl.libname=libGL.so.\n"
        "\n"
        "libglfw.so is NOT in this pack: it comes from the Strata core so the game draws\n"
        "into the surface the core owns.\n"
        "\n"
        "Every file is pinned by sha256 in MANIFEST.json and again by tools/make_lwjgl_pack.py.\n"
    ) % (LWJGL_VERSION, ABI, LWJGL_VERSION, LWJGL_VERSION)
    with open(os.path.join(staging, "README.txt"), "w", encoding="utf-8") as handle:
        handle.write(readme)

    archive_name = "strata-lwjgl-%s-%s.zip" % (LWJGL_VERSION, ABI)
    archive_path = os.path.join(args.out, archive_name)
    with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for root, _, names in os.walk(staging):
            for name in sorted(names):
                full = os.path.join(root, name)
                rel = os.path.relpath(full, staging)
                info = zipfile.ZipInfo(rel, date_time=(1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                with open(full, "rb") as handle:
                    archive.writestr(info, handle.read())

    digest = hashlib.sha256(open(archive_path, "rb").read()).hexdigest()
    with open(archive_path + ".sha256", "w", encoding="utf-8") as handle:
        handle.write("%s  %s\n" % (digest, archive_name))
    log("")
    log("pack    %s (%d bytes)" % (archive_path, os.path.getsize(archive_path)))
    log("sha256  %s" % digest)
    log("files   %d" % (len(files) + 2))


if __name__ == "__main__":
    main()
