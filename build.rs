use std::process::Command;

fn pkg_config(option: &str) -> Vec<String> {
    let result =
        Command::new(std::env::var_os("PKG_CONFIG").unwrap_or_else(|| "pkg-config".into()))
            .arg(option)
            .args(include_str!("native/packages.txt").split_whitespace())
            .output()
            .expect("install pkg-config to locate the native libraries");
    assert!(
        result.status.success(),
        "pkg-config {option}: {}",
        String::from_utf8_lossy(&result.stderr)
    );
    shlex::split(&String::from_utf8(result.stdout).expect("non-UTF-8 pkg-config output"))
        .expect("unbalanced quoting in pkg-config output")
}

fn main() {
    for var in [
        "PKG_CONFIG",
        "PKG_CONFIG_PATH",
        "PKG_CONFIG_LIBDIR",
        "PKG_CONFIG_SYSROOT_DIR",
    ] {
        println!("cargo::rerun-if-env-changed={var}");
    }
    println!("cargo::rerun-if-changed=native");
    println!("cargo::rerun-if-changed=src");
    let mut build = cc::Build::new();
    build
        .std("c17")
        .define("ORBIT_RUST_ENTRY", "1")
        .warnings(true)
        .extra_warnings(true)
        .flag("-Wpedantic")
        .file("src/orbit_settings.c")
        .file("src/settings_font.c")
        .file("src/settings_preview.c")
        .file("src/settings_theme.c")
        .files(include_str!("native/sources.txt").split_whitespace());
    for flag in pkg_config("--cflags") {
        build.flag(flag);
    }
    build.compile("orbit_native");

    // Preserve pkg-config order: layer-shell must load before GTK.
    for flag in pkg_config("--libs") {
        println!("cargo::rustc-link-arg={flag}");
    }
    println!("cargo::rustc-link-arg=-lm");
}
