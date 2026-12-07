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
    // libstrata.so's *dynamic* symbol table. --exclude-libs,ALL (which rustc applies
    // to the C++ static archive) plus the cdylib version script hide every archive
    // symbol, and neither --export-dynamic-symbol nor an extra --version-script can
    // override that. The only reliable exemption is a #[no_mangle] Rust wrapper,
    // which rustc always exports: the C++ definitions are renamed *_impl (see
    // ffi.rs) and lib.rs provides the public stratum_* wrappers. Keep those in sync
    // with what compat/glfw imports (readelf --dyn-syms libglfw.so | grep " UND ").

    // Rust is the outer shell; the C++ core is linked statically into libstrata.so.
    println!("cargo:rustc-link-lib=static=c++_static");
    println!("cargo:rustc-link-lib=log");
    println!("cargo:rustc-link-lib=android");
    println!("cargo:rustc-link-lib=EGL");
    println!("cargo:rustc-link-lib=GLESv3");
    println!("cargo:rerun-if-changed={}", core.display());
    println!("cargo:rerun-if-changed={}", include.display());
}