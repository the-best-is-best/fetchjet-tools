# FetchJet browser helper — Rust migration

This workspace is the BR-1 reference implementation. It is not yet enabled by FetchJet and must not be published as a production helper.

## Layout

| Path | Responsibility |
| --- | --- |
| `crates/fetchjet-core` | Shared v2 wire contract, origin validation, navigation and selection state |
| `crates/fetchjet-adapter` | Shared Wry fixture harness and test data |
| `windows` | WebView2 adapter entry point |
| `linux` | WebKitGTK adapter entry point; GTK embedding supports X11 and Wayland |
| `macos` | WKWebView adapter entry point |
| `src/main.rs` | Platform selection and contract self-check; no production WebView runtime yet |

The workspace pins Wry 0.58.2 and Tao 0.38.0 in Cargo.lock. Keep the policy and fixture implementation shared; target-specific code belongs in the smallest applicable adapter.

## Build and validate

Run commands from this directory on the target OS, using a compatible Rust toolchain and the native WebView runtime. Windows uses the installed WebView2 Runtime; Linux requires GTK3 and WebKitGTK 4.1 development libraries (tested on Ubuntu 26.04 WSL2/WSLg); macOS requires Xcode/Command Line Tools and WKWebView.

```sh
cargo test --locked -p fetchjet-core
cargo build --locked -p fetchjet-adapter-windows --features fixture-harness --bin fixture-harness
cargo build --locked -p fetchjet-adapter-linux --features fixture-harness --bin fixture-harness
cargo build --locked -p fetchjet-adapter-macos --features fixture-harness --bin fixture-harness
```

Build only the adapter matching the host. Run the resulting `target/debug/fixture-harness` (Windows: `fixture-harness.exe`). It uses synthetic fixtures, an isolated profile, cancels downloads and blocks external navigation. Windows uses its synthetic custom protocol; macOS and Linux use an ephemeral, loopback-only HTTP fixture to exercise genuine HTTP redirect and native download handling. All unknown fixture paths fail closed; no external endpoint, credential or real download is required.

## Acceptance evidence (2026-12-30)

| Host | Shared core | Native test harness |
| --- | --- | --- |
| Windows / WebView2 | 22/22 | 5/5, zero unexpected requests |
| macOS ARM64 / WKWebView | 22/22 | 5/5, zero unexpected requests |
| Ubuntu 26.04 WSL2/WSLg / WebKitGTK 2.52.6 | 22/22 | 5/5, zero unexpected requests |

Five harness checks: fixture page load, live DOM title, external navigation block, same-origin redirect, native download cancellation. This is a bounded test fixture, not full production acceptance. The Linux test was on WSLg (not a separate native Linux desktop); macOS and Linux custom-protocol redirect/download behavior was not supported by the original harness and is not claimed.

## Remaining release gates

- Connect live WebView events to v2 navigation/request correlation and validate embedded host integration.
- Preserve v1 and the C++ reference until replacement behavior is proven; C++ download event remains unresolved.
- Complete platform packaging, signed/hash-pinned artifacts and release acceptance before enabling downloads in FetchJet.

No test profile, built binaries or private data should be added to Git.
