#!/usr/bin/env bash
# Builds and runs the host-side tests. Linux only: no NDK, no JVM, no EGL.
#   ./test/host/run.sh
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "${here}/../.." && pwd)"
out="${root}/build/host"
mkdir -p "${out}"

CXX="${CXX:-g++}"
CXXFLAGS=(-std=c++17 -O2 -g -Wall -Wextra -pthread -fno-omit-frame-pointer)
INCLUDES=(-I"${root}/include" -I"${root}/core/src")

echo "== plugin fixtures =="
"${CXX}" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -shared -fPIC \
    "${here}/stub_egl.cpp" -o "${out}/libstubegl.so"
"${CXX}" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -shared -fPIC \
    "${here}/fake_plugin.cpp" -o "${out}/libstratum_fake_plugin.so"
# The bad plugin imports eglSwapBuffers; linked against the stub so dlopen
# succeeds and the audit (not the dynamic loader) is what rejects it.
"${CXX}" "${CXXFLAGS[@]}" "${INCLUDES[@]}" -shared -fPIC \
    "${here}/bad_plugin.cpp" -L"${out}" -lstubegl -Wl,-rpath,'$ORIGIN' \
    -o "${out}/libstratum_bad_plugin.so"

echo "== core sources (EGL-free subset) =="
SOURCES=(
    "${here}/abi_shim.cpp"
    "${root}/core/src/log.cpp"
    "${root}/core/src/runtime.cpp"
    "${root}/core/src/stats.cpp"
    "${root}/core/src/elf_scan.cpp"
    "${root}/core/src/capabilities.cpp"
    "${root}/core/src/present_target.cpp"
    "${root}/core/src/plugin.cpp"
    "${root}/core/src/host_api.cpp"
    "${root}/core/src/frame_loop.cpp"
)

"${CXX}" "${CXXFLAGS[@]}" "${INCLUDES[@]}" \
    "${here}/main.cpp" "${SOURCES[@]}" -ldl -o "${out}/host_tests"

echo "== glfw compat layer (against a stub presenter) =="
# The layer ships as its own shared object, but its logic is plain C++: compile
# it into a test binary and drive it with stub_strata.cpp.
"${CXX}" "${CXXFLAGS[@]}" "${INCLUDES[@]}" \
    -I"${root}/compat/glfw/include" -I"${root}/compat/glfw/src" \
    "${here}/glfw_tests.cpp" "${here}/stub_strata.cpp" \
    "${root}/compat/glfw/src/glfw_compat.cpp" -ldl -o "${out}/glfw_tests"

echo "== run =="
cd "${out}"
./glfw_tests
exec ./host_tests ./libstratum_fake_plugin.so ./libstratum_bad_plugin.so
