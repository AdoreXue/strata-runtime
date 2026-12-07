use std::path::PathBuf;

fn main() {
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.join("..").join("..");
    let core = root.join("core").join("src");
    let include = root.join("include");

    let sources = [
        "log.cpp",
        "runtime.cpp",
        "stats.cpp",
        "elf_scan.cpp",
        "capabilities.cpp",
        "present_target.cpp",
        "sink_egl.cpp",
        "plugin.cpp",
        "host_api.cpp",
        "frame_loop.cpp",
        "abi.cpp",
        "jni_bridge.cpp",
        "jvm.cpp",
    ];

    let mut build = cc::Build::new();
    build
        .cpp(true)
        .std("c++17")
        .include(&include)
        .include(&core)
        .flag_if_supported("-fno-rtti")
        .flag_if_supported("-fvisibility=hidden")
        .flag_if_supported("-Wall")
        .flag_if_supported("-Wextra");

    for source in sources {
        build.file(core.join(source));
    }
    build.compile("strata_core");

    // A stable SONAME matters here: libglfw.so carries a DT_NEEDED on the core,
    // and the loader has to match it against the library the app already loaded
    // (System.loadLibrary("strata")). Without it the linker records whatever
    // path we happened to pass at link time.
    println!("cargo:rustc-link-arg=-Wl,-soname,libstrata.so");

    // libglfw.so (ADR-0016 / G13) resolves the core's C ABI at dlopen time through
    // libstrata.so's *dynamic* symbol table. rustc links the C++ core as a static
    // archive with --exclude-libs,ALL, which hides every archive symbol from
    // .dynsym even though STRATUM_API marks it visibility("default"). Naming each
    // exported C entry point with --export-dynamic-symbol is the documented
    // exemption: symbols named there are not hidden by --exclude-libs. Without
    // this, loading libglfw.so fails with "cannot locate symbol
    // stratum_runtime_abi_string". Keep this list in sync with the symbols
    // compat/glfw actually imports (check: readelf --dyn-syms libglfw.so | grep UND).
    for sym in [
        "stratum_runtime_abi_string",
        "stratum_runtime_current_presenter",
        "stratum_presenter_begin_frame",
        "stratum_presenter_resize",
        "stratum_presenter_present",
        "stratum_presenter_get_size",
        "stratum_presenter_refresh_hz",
        "stratum_frame_loop_start",
        "stratum_frame_loop_stop",
        "stratum_frame_loop_stats",
    ] {
        println!("cargo:rustc-link-arg=-Wl,--export-dynamic-symbol={sym}");
    }

    // Rust is the outer shell; the C++ core is linked statically into libstrata.so.
    println!("cargo:rustc-link-lib=static=c++_static");
    println!("cargo:rustc-link-lib=log");
    println!("cargo:rustc-link-lib=android");
    println!("cargo:rustc-link-lib=EGL");
    println!("cargo:rustc-link-lib=GLESv3");
    println!("cargo:rerun-if-changed={}", core.display());
    println!("cargo:rerun-if-changed={}", include.display());
}