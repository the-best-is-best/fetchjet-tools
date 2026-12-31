//! Linux adapter (WebKitGTK through wry). Platform identity only; the shared
//! wiring lives in `fetchjet-adapter`.

pub fn adapter_name() -> &'static str {
    "linux-webkitgtk"
}
