#!/bin/bash
# Builds the two asset packs the host app installs on first launch.
#
#   make_pack.sh jre <jre.tar.xz | jre-dir> <version> <out-dir>
#   make_pack.sh classes <classes-dir> <version> <out-dir>
#
# Output is always <out-dir>/<kind>/{pack.zip,pack.sha256,version.txt}, which is
# exactly what JreInstaller expects under assets/. The zip is plain deflate: the
# app inflates it with java.util.zip and never needs a native xz binary.
set -euo pipefail

kind="${1:?kind (jre|classes) required}"
src="${2:?source required}"
version="${3:?version required}"
out="${4:?out dir required}"

[ -e "$src" ] || { echo "no such source: $src" >&2; exit 1; }
mkdir -p "$out/$kind"
# The zip step runs with cwd parked at the pack root, so an absolute output path
# is mandatory (relative paths silently resolve into the temp tree).
out="$(cd "$out" && pwd)"

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
root="$work/root"
mkdir -p "$root"

case "$kind" in
  jre)
    if [ -d "$src" ]; then
      cp -a "$src/." "$root/"
    else
      tar -xJf "$src" -C "$root"
    fi
    # The upgradeable pieces of the JRE are not needed to run an app and cost
    # tens of megabytes inside the APK.
    rm -rf "$root/src.zip" "$root/lib/src.zip" "$root/demo" "$root/man" "$root/include" "$root/jmods"
    if [ ! -f "$root/lib/server/libjvm.so" ] && [ ! -f "$root/lib/client/libjvm.so" ] && [ ! -f "$root/lib/libjvm.so" ]; then
      echo "::error::pack does not look like a JRE (libjvm.so missing): $src" >&2
      exit 1
    fi

    # Shared objects belong in jniLibs so the linker can map them straight out of
    # the APK (ADR-0012 §3); everything else stays in the asset pack. The default
    # keeps them in both places so a device test can exercise either layout.
    mode="${STRATA_JRE_LIBS:-both}"
    case "$mode" in
      both|jni|assets) ;;
      *) echo "::error::STRATA_JRE_LIBS must be both|jni|assets" >&2; exit 1 ;;
    esac
    if [ "$mode" != "assets" ]; then
      mkdir -p "$out/jniLibs/arm64-v8a"
      ( cd "$root" && find . -type f -name '*.so' -printf '%P\n' ) > "$work/libs"
      while IFS= read -r rel; do
        base="$(basename "$rel")"
        if [ -e "$out/jniLibs/arm64-v8a/$base" ]; then
          # jniLibs is flat per ABI, so a shared basename is a real collision —
          # unless both files are byte-identical, which is the normal case for
          # lib/libjsig.so vs lib/server/libjsig.so. Identical copies are simply
          # deduplicated; only genuinely different libraries are an error.
          if cmp -s "$root/$rel" "$out/jniLibs/arm64-v8a/$base"; then
            echo "note: $rel is identical to jniLibs/arm64-v8a/$base, deduplicated"
            # "jni" layout means no .so anywhere in the asset pack: the deduped
            # copy has to go too, not just the one that was copied out.
            if [ "$mode" = "jni" ]; then rm -f "$root/$rel"; fi
            continue
          fi
          echo "::error::two different JRE libraries share the basename $base: $rel" >&2
          exit 1
        fi
        cp "$root/$rel" "$out/jniLibs/arm64-v8a/$base"
        if [ "$mode" = "jni" ]; then
          rm -f "$root/$rel"
        fi
      done < "$work/libs"
      echo "jniLibs: $(wc -l < "$work/libs") shared objects, $(cat "$out/jniLibs/arm64-v8a/"*.so 2>/dev/null | wc -c) bytes total"
    fi
    ;;
  classes)
    cp -a "$src/." "$root/"
    ;;
  *)
    echo "unknown kind: $kind" >&2
    exit 1
    ;;
esac

# Deterministic-ish zip: sorted names, fixed timestamps, so the same input gives
# the same pack.zip and a rebuild does not invalidate every installed device.
( cd "$root" && find . -type f -printf '%P\n' | LC_ALL=C sort > "$work/files" )
mkdir -p "$out/$kind"
rm -f "$out/$kind/pack.zip"
( cd "$root" && zip -q -9 -X -@ "$out/$kind/pack.zip" < "$work/files" )

if command -v sha256sum >/dev/null 2>&1; then
  ( cd "$out/$kind" && sha256sum pack.zip | cut -d' ' -f1 ) > "$out/$kind/pack.sha256"
else
  ( cd "$out/$kind" && shasum -a 256 pack.zip | cut -d' ' -f1 ) > "$out/$kind/pack.sha256"
fi
printf '%s\n' "$version" > "$out/$kind/version.txt"

echo "$kind pack: $(du -h "$out/$kind/pack.zip" | cut -f1) ($(wc -c < "$out/$kind/pack.zip") bytes), $(wc -l < "$work/files") files, sha256 $(cat "$out/$kind/pack.sha256")"
