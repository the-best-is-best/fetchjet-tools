//! FetchJet browser helper — Rust migration milestone 1.
//!
//! This binary is intentionally UI-less: it reports the platform adapter and
//! verifies the shared contract module. The native WebView runtime harness is
//! a separate test-only binary (`fixture-harness` feature) in the platform
//! adapter crate, so production never carries the harness.

#[cfg(target_os = "windows")]
use fetchjet_adapter_windows as platform;
#[cfg(target_os = "linux")]
use fetchjet_adapter_linux as platform;
#[cfg(target_os = "macos")]
use fetchjet_adapter_macos as platform;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--self-check") {
        let ok = fetchjet_core::self_check();
        println!("self-check: {}", if ok { "ok" } else { "FAILED" });
        std::process::exit(if ok { 0 } else { 1 });
    }
    println!(
        "fetchjet-helper {} adapter={} abi=v2",
        env!("CARGO_PKG_VERSION"),
        platform::adapter_name()
    );
}
