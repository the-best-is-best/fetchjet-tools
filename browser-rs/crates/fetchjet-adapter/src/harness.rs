//! Test-only runtime harness for the Rust adapter (wry 0.58.2).
//!
//! Bounded reference baseline: synthetic in-memory fixture only, incognito
//! WebView, all permissions/new-windows denied, downloads cancelled natively,
//! every non-fixture navigation blocked, no network and no persistent profile.

use std::borrow::Cow;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use fetchjet_core::policy::Browser;
use tao::event::{Event, WindowEvent};
use tao::event_loop::{ControlFlow, EventLoop};
use tao::window::WindowBuilder;
use wry::http::Response;
use wry::{NewWindowResponse, PageLoadEvent, PermissionResponse, WebView, WebViewBuilder};

use crate::fixture;

#[cfg(target_os = "windows")]
use wry::WebViewBuilderExtWindows;

const ORIGIN: &str = "fetchjet://localhost";
#[cfg(target_os = "windows")]
const BASE: &str = "https://fetchjet.localhost";
#[cfg(not(target_os = "windows"))]
const BASE: &str = "fetchjet://localhost";

#[cfg(any(target_os = "macos", target_os = "linux"))]
static LOOPBACK_BASE: std::sync::OnceLock<String> = std::sync::OnceLock::new();

fn base() -> &'static str {
    #[cfg(any(target_os = "macos", target_os = "linux"))]
    if let Some(url) = LOOPBACK_BASE.get() { return url; }
    BASE
}

/// Maps the platform-specific custom-protocol URL back to `fetchjet://localhost`.
fn normalize(url: &str) -> String {
    #[cfg(any(target_os = "macos", target_os = "linux"))]
    if let Some(rest) = url.strip_prefix(base()) {
        if rest.is_empty() || rest.starts_with('/') { return format!("{ORIGIN}{rest}"); }
    }
    url.replace("https://fetchjet.localhost", ORIGIN)
        .replace("http://fetchjet.localhost", ORIGIN)
}

fn path_of(url: &str) -> &str {
    let rest = url.strip_prefix(ORIGIN).unwrap_or(url);
    let rest = rest.split(['?', '#']).next().unwrap_or("");
    if rest.is_empty() { "/" } else { rest }
}

struct Shared {
    events: Vec<String>,
    checks: Vec<(bool, String)>,
    step: usize,
    step_started: Instant,
    title: Option<String>,
    external_blocked: bool,
    download_seen: bool,
    unexpected: Vec<String>,
    done: bool,
}

impl Shared {
    fn event(&mut self, text: String) {
        if self.events.len() < 200 {
            self.events.push(text);
        }
    }
    fn check(&mut self, ok: bool, name: &str) {
        self.checks.push((ok, name.to_string()));
    }
}

// WKURLSchemeHandler returns an HTTP-shaped response but does not implement
// standard HTTP redirect/download transitions. On macOS/Linux, use a real
// ephemeral loopback HTTP origin to exercise native WebView HTTP and download policies. Test feature only; never used by a production adapter.
#[cfg(any(target_os = "macos", target_os = "linux"))]
fn start_http_fixture(shared: Arc<Mutex<Shared>>) -> std::io::Result<String> {
    use std::io::{Read, Write};
    use std::net::TcpListener;
    let listener = TcpListener::bind((std::net::Ipv4Addr::LOCALHOST, 0))?;
    let address = listener.local_addr()?.to_string();
    listener.set_nonblocking(true)?;
    let host = address.clone();
    std::thread::spawn(move || {
        let limit = Instant::now() + Duration::from_secs(40);
        while Instant::now() < limit {
            if shared.lock().unwrap().done { break; }
            let (mut stream, peer) = match listener.accept() {
                Ok(connection) => connection,
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                    std::thread::sleep(Duration::from_millis(10)); continue;
                }
                Err(_) => break,
            };
            if !peer.ip().is_loopback() { continue; }
            let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
            let _ = stream.set_write_timeout(Some(Duration::from_secs(2)));
            let mut request = Vec::new();
            let mut chunk = [0u8; 1024];
            while request.len() < 8192 && !request.windows(4).any(|w| w == b"\r\n\r\n") {
                match stream.read(&mut chunk) { Ok(0) | Err(_) => break, Ok(n) => request.extend_from_slice(&chunk[..n]), }
            }
            // WebKit may preconnect or close a speculative socket before sending any HTTP bytes.
            // This is not an HTTP request; retain evidence separately, and still reject every unknown request.
            if request.is_empty() { shared.lock().unwrap().event("loopback:empty-connection".into()); continue; }
            let request = std::str::from_utf8(&request).unwrap_or("");
            let mut lines = request.split("\r\n");
            let mut words = lines.next().unwrap_or("").split_ascii_whitespace();
            let method = words.next().unwrap_or("");
            let path = words.next().unwrap_or("");
            let version = words.next();
            let hosts = lines.take_while(|line| !line.is_empty()).filter_map(|line| line.split_once(':'))
                .filter(|(key, _)| key.eq_ignore_ascii_case("host")).map(|(_, value)| value.trim()).collect::<Vec<_>>();
            let valid = request.len() <= 8192 && request.contains("\r\n\r\n") && method == "GET" && path.starts_with('/') &&
                matches!(version, Some("HTTP/1.1" | "HTTP/1.0")) && words.next().is_none() && hosts == [host.as_str()];
            let f = if valid { fixture::lookup(path) } else { None };
            if let Some(f) = f {
                let reason = match f.status { 200 => "OK", 204 => "No Content", 302 => "Found", _ => "Response" };
                let mut header = format!("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Security-Policy: default-src 'self'; frame-src 'self'\r\n", f.status, reason, f.content_type, f.body.len());
                for (key, value) in f.extra_headers { header.push_str(&format!("{key}: {value}\r\n")); }
                header.push_str("\r\n");
                let _ = stream.write_all(header.as_bytes()).and_then(|_| stream.write_all(f.body));
            } else {
                shared.lock().unwrap().unexpected.push(path.to_string());
                let _ = stream.write_all(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            }
        }
    });
    Ok(format!("http://{address}"))
}

pub fn run() -> i32 {
    let shared = Arc::new(Mutex::new(Shared {
        events: Vec::new(),
        checks: Vec::new(),
        step: 0,
        step_started: Instant::now(),
        title: None,
        external_blocked: false,
        download_seen: false,
        unexpected: Vec::new(),
        done: false,
    }));

    #[cfg(any(target_os = "macos", target_os = "linux"))]
    match start_http_fixture(shared.clone()) {
        Ok(url) => { let _ = LOOPBACK_BASE.set(url); }
        Err(err) => { println!("harness: loopback fixture failed: {err}"); return 3; }
    }

    // The policy model is exercised alongside the live engine. Fixture mode is
    // test-only and never used by production constructors.
    let mut browser = Browser::for_fixture(ORIGIN, &format!("{}/page", base()));
    let _ = &mut browser;

    let event_loop = EventLoop::new();
    let window = match WindowBuilder::new()
        .with_title("fetchjet-fixture-harness")
        .with_visible(false)
        .with_inner_size(tao::dpi::LogicalSize::new(640.0, 480.0))
        .build(&event_loop)
    {
        Ok(window) => window,
        Err(err) => {
            println!("harness: window creation failed: {err}");
            return 3;
        }
    };

    let s = shared.clone();
    let builder = WebViewBuilder::new()
        .with_incognito(true)
        .with_clipboard(false)
        .with_devtools(false)
        .with_hotkeys_zoom(false)
        .with_custom_protocol("fetchjet".into(), move |_id, request| {
            let uri = request.uri().to_string();
            let path = path_of(&normalize(&uri)).to_string();
            match fixture::lookup(&path) {
                Some(f) => {
                    let mut b = Response::builder()
                        .status(f.status)
                        .header("Content-Type", f.content_type);
                    for (k, v) in f.extra_headers {
                        b = b.header(*k, *v);
                    }
                    b.body(Cow::Borrowed(f.body)).unwrap_or_else(|_| forbidden())
                }
                None => {
                    s.lock().unwrap().unexpected.push(path);
                    forbidden()
                }
            }
        })
        .with_navigation_handler({
            let s = shared.clone();
            move |url| {
                let norm = normalize(&url);
                let allowed = norm == ORIGIN || norm.strip_prefix(ORIGIN).is_some_and(|rest| rest.starts_with('/'));
                let mut st = s.lock().unwrap();
                if allowed {
                    st.event(format!("nav:allow:{norm}"));
                } else {
                    st.event(format!("nav:block:{url}"));
                    st.external_blocked = true;
                }
                allowed
            }
        })
        .with_permission_handler({
            let s = shared.clone();
            move |kind| {
                s.lock().unwrap().event(format!("permission:deny:{kind:?}"));
                PermissionResponse::Deny
            }
        })
        .with_new_window_req_handler({
            let s = shared.clone();
            move |url, _features| {
                s.lock().unwrap().event(format!("popup:deny:{url}"));
                NewWindowResponse::Deny
            }
        })
        .with_download_started_handler({
            let s = shared.clone();
            move |url, _path| {
                let mut st = s.lock().unwrap();
                st.event(format!("download:cancel:{url}"));
                st.download_seen = true;
                false // wry calls SetCancel(true): native cancel, not hide
            }
        })
        .with_ipc_handler({
            let s = shared.clone();
            move |request| {
                s.lock().unwrap().event(format!("ipc:ignored:{}", request.body().len()));
            }
        })
        .with_on_page_load_handler({
            let s = shared.clone();
            move |event, url| {
                let norm = normalize(&url);
                let tag = match event {
                    PageLoadEvent::Started => "started",
                    PageLoadEvent::Finished => "finished",
                };
                s.lock().unwrap().event(format!("load:{tag}:{norm}"));
            }
        });

    #[cfg(target_os = "windows")]
    let builder = builder.with_https_scheme(true);

    let initial = format!("{}/page", base());
    let builder = builder.with_url(&initial);
    #[cfg(not(target_os = "linux"))]
    let result = builder.build(&window);
    #[cfg(target_os = "linux")]
    let result = {
        use tao::platform::unix::WindowExtUnix;
        use wry::WebViewBuilderExtUnix;
        let Some(container) = window.default_vbox() else {
            println!("harness: GTK container unavailable");
            return 3;
        };
        builder.build_gtk(container)
    };
    let webview: WebView = match result {
        Ok(webview) => webview,
        Err(err) => {
            println!("harness: webview creation failed: {err}");
            return 3;
        }
    };

    let tick = shared.clone();
    event_loop.run(move |event, _, control_flow| {
        if let Event::WindowEvent {
            event: WindowEvent::CloseRequested,
            ..
        } = event
        {
            *control_flow = ControlFlow::ExitWithCode(1);
            return;
        }
        if !matches!(event, Event::NewEvents(_) | Event::MainEventsCleared) {
            return;
        }
        let mut st = tick.lock().unwrap();
        if st.done {
            return;
        }
        let elapsed = st.step_started.elapsed();
        let mut next_step = false;
        match st.step {
            0 => {
                if st.events.iter().any(|e| e == "load:finished:fetchjet://localhost/page") {
                    st.check(true, "initial fixture page loaded");
                    next_step = true;
                } else if elapsed > Duration::from_secs(15) {
                    st.check(false, "initial fixture page loaded (timeout)");
                    next_step = true;
                }
            }
            1 => {
                if let Some(title) = st.title.clone() {
                    st.check(title == "fixture", "document title read from live DOM");
                    next_step = true;
                } else if elapsed > Duration::from_secs(5) {
                    st.check(false, "document title read from live DOM (timeout)");
                    next_step = true;
                }
            }
            2 => {
                if elapsed > Duration::from_millis(1200) {
                    let blocked = st.external_blocked;
                    st.check(blocked, "external navigation blocked");
                    next_step = true;
                }
            }
            3 => {
                let landed = st.events.iter().any(|e| e == "load:finished:fetchjet://localhost/next");
                if landed || elapsed > Duration::from_secs(4) {
                    st.check(landed, "same-origin redirect landed on /next");
                    next_step = true;
                }
            }
            4 => {
                if st.download_seen || elapsed > Duration::from_secs(5) {
                    let seen = st.download_seen;
                    st.check(seen, "download event reached and was cancelled");
                    next_step = true;
                }
            }
            _ => {}
        }
        if next_step {
            st.step += 1;
            st.step_started = Instant::now();
            let step = st.step;
            drop(st);
            match step {
                1 => {
                    let t = tick.clone();
                    let _ = webview.evaluate_script_with_callback("document.title", move |value| {
                        let cleaned = value.trim_matches('"').to_string();
                        t.lock().unwrap().title = Some(cleaned);
                    });
                }
                2 => {
                    let _ = webview.load_url("https://external.example/evil");
                }
                3 => {
                    let _ = webview.load_url(&format!("{}/redirect", base()));
                }
                4 => {
                    let _ = webview.load_url(&format!("{}/download.bin", base()));
                }
                5 => {
                    let mut st = tick.lock().unwrap();
                    st.done = true;
                    let failures = st.checks.iter().filter(|(ok, _)| !ok).count();
                    for (ok, name) in &st.checks {
                        println!("{} {}", if *ok { "PASS" } else { "FAIL" }, name);
                    }
                    for e in &st.events {
                        println!("event: {e}");
                    }
                    for u in &st.unexpected {
                        println!("unexpected-request: {u}");
                    }
                    println!(
                        "checks={} failures={} unexpected_requests={}",
                        st.checks.len(),
                        failures,
                        st.unexpected.len()
                    );
                    let code = if failures == 0 && st.unexpected.is_empty() { 0 } else { 1 };
                    *control_flow = ControlFlow::ExitWithCode(code);
                    return;
                }
                _ => {}
            }
        }
        *control_flow = ControlFlow::WaitUntil(Instant::now() + Duration::from_millis(50));
    });
}

fn forbidden() -> Response<Cow<'static, [u8]>> {
    Response::builder()
        .status(403)
        .header("Content-Type", "text/plain")
        .body(Cow::Borrowed(&b"forbidden"[..]))
        .expect("static response")
}
