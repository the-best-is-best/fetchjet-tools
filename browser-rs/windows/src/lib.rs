//! Windows adapter (WebView2 through wry). Platform identity only; the shared
//! wiring lives in `fetchjet-adapter`.

pub fn adapter_name() -> &'static str {
    "windows-webview2"
}
