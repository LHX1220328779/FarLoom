use std::{env, path::PathBuf, process::Command};
fn main() {
    assert_eq!(env::var("CARGO_CFG_TARGET_OS").unwrap(), "linux");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let object = out.join("files.o");
    let mut compiler = Command::new(env::var_os("CXX").unwrap_or_else(|| "c++".into()));
    if env::var_os("CARGO_FEATURE_TEST_SUPPORT").is_some() { compiler.arg("-DFARLOOM_FILES_TEST_SUPPORT"); }
    let status = compiler.args(["-std=c++17", "-O2", "-fPIC", "-fvisibility=hidden", "-Wall", "-Wextra", "-pthread", "-Inative/vendor", "-c", "native/bridge.cpp", "-o"])
        .arg(&object).status().expect("C++ compiler for existing native filesystem core");
    assert!(status.success(), "native filesystem core compile failed");
    let status = Command::new("ar").arg("crs").arg(out.join("libfarloom_files_native.a"))
        .arg(object).status().expect("archive native filesystem core");
    assert!(status.success());
    println!("cargo:rustc-link-search=native={}", out.display());
    for library in ["static=farloom_files_native", "stdc++", "crypto"] {
        println!("cargo:rustc-link-lib={library}");
    }
    for file in ["native/bridge.cpp", "native/filetransfercore.h", "native/filetransferprotocol.h", "native/vendor/nlohmann/json.hpp"] {
        println!("cargo:rerun-if-changed={file}");
    }
}
