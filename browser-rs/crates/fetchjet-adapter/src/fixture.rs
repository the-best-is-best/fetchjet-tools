//! Synthetic in-memory fixture content for the test-only runtime harness.
//! No file system, no network, no credentials: every response is a constant.

pub const ORIGIN: &str = "fetchjet://localhost";

pub struct Fixture {
    pub status: u16,
    pub content_type: &'static str,
    pub body: &'static [u8],
    pub extra_headers: &'static [(&'static str, &'static str)],
}

const PAGE: &[u8] = br#"<!doctype html><html><head><title>fixture</title></head><body>
<h1 id="title">fixture page</h1>
<a id="next" href="/next">next</a>
<a id="download" href="/download.bin">download</a>
<a id="external" href="https://external.example/evil">external</a>
<a id="redirect" href="/redirect">redirect</a>
<img id="img" src="/img.png">
<script src="/app.js"></script>
<iframe id="frame" src="/frame"></iframe>
</body></html>"#;

const NEXT: &[u8] = br#"<!doctype html><html><body><h1 id="title">next page</h1></body></html>"#;

const FRAME: &[u8] = br#"<!doctype html><html><body>frame</body></html>"#;

/// Returns the fixture for a request path, or `None` for anything unknown
/// (the caller must fail closed with 403).
pub fn lookup(path: &str) -> Option<Fixture> {
    let path = path.split(['?', '#']).next().unwrap_or("");
    match path {
        "/page" => Some(Fixture {
            status: 200,
            content_type: "text/html; charset=utf-8",
            body: PAGE,
            extra_headers: &[],
        }),
        "/next" => Some(Fixture {
            status: 200,
            content_type: "text/html; charset=utf-8",
            body: NEXT,
            extra_headers: &[],
        }),
        "/frame" => Some(Fixture {
            status: 200,
            content_type: "text/html; charset=utf-8",
            body: FRAME,
            extra_headers: &[],
        }),
        "/img.png" => Some(Fixture {
            status: 200,
            content_type: "image/png",
            body: b"PNGDATA",
            extra_headers: &[],
        }),
        "/app.js" => Some(Fixture {
            status: 200,
            content_type: "application/javascript",
            body: b"void 0;",
            extra_headers: &[],
        }),
        "/download.bin" => Some(Fixture {
            status: 200,
            content_type: "application/octet-stream",
            body: b"BINARY",
            extra_headers: &[("Content-Disposition", "attachment; filename=\"x.bin\"")],
        }),
        "/redirect" => Some(Fixture {
            status: 302,
            content_type: "text/plain",
            body: b"",
            extra_headers: &[("Location", "/next")],
        }),
        "/nocontent" => Some(Fixture {
            status: 204,
            content_type: "text/plain",
            body: b"",
            extra_headers: &[],
        }),
        // Automatic browser request for the fixture page; declared so it is
        // not treated as unexpected. Any other unknown path still fails closed.
        "/favicon.ico" => Some(Fixture {
            status: 204,
            content_type: "image/x-icon",
            body: b"",
            extra_headers: &[],
        }),
        _ => None,
    }
}
