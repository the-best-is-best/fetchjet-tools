// Test-only WebView2 runtime harness for the v2 NavigationAdapter.
//
// Synthetic in-memory fixtures only. Every page request is intercepted by
// WebResourceRequested; only https://fixture.example fixtures are served and
// anything else is answered 403. No real network, credentials, persistent
// profile or live downloads. This executable is never linked into
// FetchJetBrowser and does not activate any production gate.
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <shlwapi.h>

#include "adapter_v2.h"
#include "policy.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace fjbrowser::v2;

namespace {

constexpr const char* kSite = "https://fixture.example";
constexpr const char* kHome = "https://fixture.example/";
constexpr const char* kPage = "https://fixture.example/page";
constexpr const char* kNext = "https://fixture.example/next";

int checks = 0;
int failures = 0;

void check(bool condition, const char* what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

std::string narrow(const std::wstring& w) {
    std::string out;
    for (wchar_t c : w) {
        if (c < 32 || c > 126) return {};
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string read_text(auto getter) {
    LPWSTR text = nullptr;
    auto hr = getter(&text);
    std::wstring value = SUCCEEDED(hr) && text ? text : L"";
    CoTaskMemFree(text);
    return narrow(value);
}

struct Fixture {
    int status = 200;
    std::wstring reason = L"OK";
    std::wstring headers = L"Content-Type: text/html\r\n";
    std::string body;
};

std::map<std::string, Fixture> fixtures;

void install_fixtures() {
    fixtures["/"] = {200, L"OK", L"Content-Type: text/html\r\n",
                     "<html><body>home</body></html>"};
    fixtures["/page"] = {200, L"OK", L"Content-Type: text/html\r\n",
                         "<html><body>page<img src='/img.png'>"
                         "<img src='https://external.example/x.png'>"
                         "<script src='/app.js'></script>"
                         "<script src='https://external.example/x.js'></script>"
                         "<iframe src='/frame'></iframe>"
                         "<script>window.open('/popup');</script></body></html>"};
    fixtures["/next"] = {200, L"OK", L"Content-Type: text/html\r\n",
                         "<html><body>next</body></html>"};
    fixtures["/img.png"] = {200, L"OK", L"Content-Type: image/png\r\n", "PNGDATA"};
    fixtures["/app.js"] = {200, L"OK", L"Content-Type: application/javascript\r\n", "void 0;"};
    fixtures["/frame"] = {200, L"OK", L"Content-Type: text/html\r\n", "<html>frame</html>"};
    fixtures["/download.bin"] = {200, L"OK",
                                 L"Content-Type: application/octet-stream\r\n"
                                 L"Content-Disposition: attachment; filename=\"x.bin\"\r\n",
                                 "BINARY"};
}

struct State {
    ComPtr<ICoreWebView2Environment> env;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2_22> web;
    std::unique_ptr<Browser> browser;
    std::unique_ptr<NavigationAdapter> adapter;
    bool ready = false;
    HRESULT init_hr = E_FAIL;
    std::string init_step = "start";
    int allowed_requests = 0;
    int blocked_requests = 0;
    int canceled_frames = 0;
    int denied_permissions = 0;
    int handled_popups = 0;
    std::unique_ptr<fjbrowser::Navigation> legacy;
    bool attachment = false;
    int downloads = 0;
    bool download_cancel_ok = false;
    bool download_handled = false;
    std::wstring download_path;
    std::wstring download_dir;
    std::string last_blocked_uri;
    Result download_result;
    std::vector<std::string> events;
};

State g;

void log_event(const std::string& text) {
    if (g.events.size() < 400) g.events.push_back(text);
}

const char* status_name(Status s) {
    switch (s) {
    case Status::ok: return "ok";
    case Status::rejected: return "rejected";
    case Status::stale: return "stale";
    case Status::duplicate: return "duplicate";
    case Status::busy: return "busy";
    case Status::unsupported: return "unsupported";
    case Status::cancelled: return "cancelled";
    case Status::failed: return "failed";
    case Status::offer: return "offer";
    }
    return "?";
}

std::string current_source() {
    if (!g.web) return {};
    return read_text([&](auto p) { return g.web->get_Source(p); });
}

HRESULT make_response(ICoreWebView2Environment* env, const Fixture& f,
                      ICoreWebView2WebResourceResponse** out) {
    ComPtr<IStream> stream;
    if (!f.body.empty()) {
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(f.body.data()),
                                        static_cast<UINT>(f.body.size())));
        if (!stream) return E_OUTOFMEMORY;
    }
    return env->CreateWebResourceResponse(stream.Get(), f.status, f.reason.c_str(),
                                          f.headers.c_str(), out);
}

bool pump_until(const std::function<bool()>& done, DWORD timeout_ms) {
    const auto start = GetTickCount64();
    while (!done()) {
        if (GetTickCount64() - start > timeout_ms) return false;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
    return true;
}

void pump_for(DWORD ms) {
    const auto start = GetTickCount64();
    while (GetTickCount64() - start < ms) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

std::wstring wide(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

bool configure() {
    ComPtr<ICoreWebView2> core;
    ComPtr<ICoreWebView2Settings> base;
    ComPtr<ICoreWebView2Settings4> settings;
    if (FAILED(g.controller->get_CoreWebView2(&core)) || !core || FAILED(core.As(&g.web)) || !g.web ||
        FAILED(g.web->get_Settings(&base)) || !base || FAILED(base.As(&settings)) ||
        FAILED(settings->put_IsScriptEnabled(TRUE)) ||
        FAILED(settings->put_IsWebMessageEnabled(FALSE)) ||
        FAILED(settings->put_AreHostObjectsAllowed(FALSE)) ||
        FAILED(settings->put_AreDevToolsEnabled(FALSE)) ||
        FAILED(settings->put_AreDefaultContextMenusEnabled(FALSE)) ||
        FAILED(settings->put_AreDefaultScriptDialogsEnabled(FALSE)) ||
        FAILED(settings->put_AreBrowserAcceleratorKeysEnabled(FALSE)) ||
        FAILED(settings->put_IsBuiltInErrorPageEnabled(FALSE)) ||
        FAILED(settings->put_IsPasswordAutosaveEnabled(FALSE)) ||
        FAILED(settings->put_IsGeneralAutofillEnabled(FALSE))) return false;

    EventRegistrationToken token{};
    auto starting = Callback<ICoreWebView2NavigationStartingEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            if (!g.adapter) return args->put_Cancel(TRUE);
            auto uri = read_text([&](auto p) { return args->get_Uri(p); });
            UINT64 id = 0;
            BOOL redirect = FALSE;
            if (FAILED(args->get_NavigationId(&id)) || FAILED(args->get_IsRedirected(&redirect)))
                return args->put_Cancel(TRUE);
            if (g.legacy && !g.legacy->start(uri, id, false, redirect != FALSE)) return args->put_Cancel(TRUE);
            auto r = g.adapter->on_navigation_starting(id, uri, redirect != FALSE, true);
            log_event("start id=" + std::to_string(id) + " redirect=" +
                      std::to_string(redirect != FALSE) + " uri=" + uri +
                      " -> " + status_name(r.status));
            return r.status == Status::ok ? S_OK : args->put_Cancel(TRUE);
        });
    auto source_changed = Callback<ICoreWebView2SourceChangedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2SourceChangedEventArgs* args) -> HRESULT {
            BOOL is_new = FALSE;
            if (SUCCEEDED(args->get_IsNewDocument(&is_new)) && g.adapter) {
                auto r = g.adapter->on_source_changed(is_new != FALSE);
                log_event("source new=" + std::to_string(is_new != FALSE) + " -> " +
                          status_name(r.status));
            }
            return S_OK;
        });
    auto content = Callback<ICoreWebView2ContentLoadingEventHandler>(
        [](ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs* args) -> HRESULT {
            UINT64 id = 0;
            BOOL error = FALSE;
            if (SUCCEEDED(args->get_NavigationId(&id)) && SUCCEEDED(args->get_IsErrorPage(&error)) &&
                g.adapter) {
                auto r = g.adapter->on_content_loading(id, error != FALSE);
                log_event("content id=" + std::to_string(id) + " error=" +
                          std::to_string(error != FALSE) + " -> " + status_name(r.status));
            }
            return S_OK;
        });
    auto completed = Callback<ICoreWebView2NavigationCompletedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            UINT64 id = 0;
            BOOL success = FALSE;
            COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
            if (SUCCEEDED(args->get_NavigationId(&id)) && SUCCEEDED(args->get_IsSuccess(&success)) &&
                SUCCEEDED(args->get_WebErrorStatus(&status)) && g.adapter) {
                if (g.legacy) g.legacy->completed(id, !success && status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED);
                auto r = g.adapter->on_navigation_completed(id, success != FALSE,
                                                            static_cast<std::int32_t>(status));
                log_event("completed id=" + std::to_string(id) + " ok=" +
                          std::to_string(success != FALSE) + " err=" +
                          std::to_string(static_cast<int>(status)) + " -> " +
                          status_name(r.status));
            }
            return S_OK;
        });
    auto resources = Callback<ICoreWebView2WebResourceRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            ComPtr<ICoreWebView2WebResourceRequest> request;
            if (FAILED(args->get_Request(&request)) || !request) return E_FAIL;
            auto method = read_text([&](auto p) { return request->get_Method(p); });
            auto uri = read_text([&](auto p) { return request->get_Uri(p); });
            const std::string_view site(kSite);
            auto it = fixtures.end();
            if (method == "GET" && uri.starts_with(site)) {
                auto path = uri.substr(site.size());
                it = fixtures.find(path);
            }
            if (it != fixtures.end()) {
                ++g.allowed_requests;
                ComPtr<ICoreWebView2WebResourceResponse> response;
                if (FAILED(make_response(g.env.Get(), it->second, &response)) || !response)
                    return E_FAIL;
                return args->put_Response(response.Get());
            }
            ++g.blocked_requests;
            g.last_blocked_uri = uri;
            Fixture denied{403, L"Forbidden", L"Content-Type: text/plain\r\n", "blocked"};
            ComPtr<ICoreWebView2WebResourceResponse> response;
            if (FAILED(make_response(g.env.Get(), denied, &response)) || !response) return E_FAIL;
            return args->put_Response(response.Get());
        });
    auto download = Callback<ICoreWebView2DownloadStartingEventHandler>(
        [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
            ++g.downloads;
            g.download_path = g.download_dir + L"\\download.bin";
            args->put_ResultFilePath(g.download_path.c_str());
            auto cancel = args->put_Cancel(TRUE);
            g.download_cancel_ok = SUCCEEDED(cancel);
            if (SUCCEEDED(cancel)) g.download_handled = SUCCEEDED(args->put_Handled(TRUE));
            std::string url;
            ComPtr<ICoreWebView2DownloadOperation> operation;
            if (SUCCEEDED(args->get_DownloadOperation(&operation)) && operation)
                url = read_text([&](auto p) { return operation->get_Uri(p); });
            if (g.legacy && g.download_handled)
                g.attachment = g.legacy->attachment(url) && !g.legacy->attachment(url);
            if (g.adapter) g.download_result = g.adapter->on_download_starting(url, g.download_cancel_ok);
            log_event("download url=" + url + " cancel=" + std::to_string(g.download_cancel_ok));
            return cancel;
        });
    auto frame = Callback<ICoreWebView2NavigationStartingEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            ++g.canceled_frames;
            return args->put_Cancel(TRUE);
        });
    auto permission = Callback<ICoreWebView2PermissionRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
            ++g.denied_permissions;
            return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
        });
    auto popup = Callback<ICoreWebView2NewWindowRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            ++g.handled_popups;
            return args->put_Handled(TRUE);
        });
    auto external = Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
        [](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* args) -> HRESULT {
            return args->put_Cancel(TRUE);
        });
    auto basic = Callback<ICoreWebView2BasicAuthenticationRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2BasicAuthenticationRequestedEventArgs* args) -> HRESULT {
            return args->put_Cancel(TRUE);
        });
    auto client_cert = Callback<ICoreWebView2ClientCertificateRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2ClientCertificateRequestedEventArgs* args) -> HRESULT {
            return args->put_Cancel(TRUE);
        });
    auto server_cert = Callback<ICoreWebView2ServerCertificateErrorDetectedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2ServerCertificateErrorDetectedEventArgs* args) -> HRESULT {
            return args->put_Action(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL);
        });
    return SUCCEEDED(g.web->add_NavigationStarting(starting.Get(), &token)) &&
           SUCCEEDED(g.web->add_SourceChanged(source_changed.Get(), &token)) &&
           SUCCEEDED(g.web->add_ContentLoading(content.Get(), &token)) &&
           SUCCEEDED(g.web->add_NavigationCompleted(completed.Get(), &token)) &&
           SUCCEEDED(g.web->add_WebResourceRequested(resources.Get(), &token)) &&
           SUCCEEDED(g.web->AddWebResourceRequestedFilterWithRequestSourceKinds(
               L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
               COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL)) &&
           SUCCEEDED(g.web->add_DownloadStarting(download.Get(), &token)) &&
           SUCCEEDED(g.web->add_FrameNavigationStarting(frame.Get(), &token)) &&
           SUCCEEDED(g.web->add_PermissionRequested(permission.Get(), &token)) &&
           SUCCEEDED(g.web->add_NewWindowRequested(popup.Get(), &token)) &&
           SUCCEEDED(g.web->add_LaunchingExternalUriScheme(external.Get(), &token)) &&
           SUCCEEDED(g.web->add_BasicAuthenticationRequested(basic.Get(), &token)) &&
           SUCCEEDED(g.web->add_ClientCertificateRequested(client_cert.Get(), &token)) &&
           SUCCEEDED(g.web->add_ServerCertificateErrorDetected(server_cert.Get(), &token));
}

bool start_webview(HWND parent, const std::wstring& folder) {
    auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    ComPtr<ICoreWebView2EnvironmentOptions7> channels;
    ComPtr<ICoreWebView2EnvironmentOptions2> exclusive;
    if (!options || FAILED(options.As(&channels)) || FAILED(options.As(&exclusive)) ||
        FAILED(channels->put_ReleaseChannels(COREWEBVIEW2_RELEASE_CHANNELS_STABLE)) ||
        FAILED(exclusive->put_ExclusiveUserDataFolderAccess(TRUE)) ||
        FAILED(options->put_AllowSingleSignOnUsingOSPrimaryAccount(FALSE))) return false;

    auto created = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [parent](HRESULT hr, ICoreWebView2Environment* result) -> HRESULT {
            if (FAILED(hr) || !result) {
                g.init_hr = FAILED(hr) ? hr : E_FAIL;
                g.init_step = "environment";
                return S_OK;
            }
            g.env = result;
            ComPtr<ICoreWebView2Environment10> env;
            ComPtr<ICoreWebView2ControllerOptions> profile;
            if (FAILED(g.env.As(&env)) || FAILED(env->CreateCoreWebView2ControllerOptions(&profile)) ||
                !profile || FAILED(profile->put_IsInPrivateModeEnabled(TRUE))) {
                g.init_hr = E_FAIL;
                g.init_step = "profile";
                return S_OK;
            }
            auto view = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [](HRESULT hr2, ICoreWebView2Controller* controller) -> HRESULT {
                    if (FAILED(hr2) || !controller) {
                        g.init_hr = FAILED(hr2) ? hr2 : E_FAIL;
                        g.init_step = "controller";
                        return S_OK;
                    }
                    g.controller = controller;
                    if (!configure()) {
                        g.init_hr = E_FAIL;
                        g.init_step = "configure";
                        return S_OK;
                    }
                    g.ready = true;
                    return S_OK;
                });
            auto rc = env->CreateCoreWebView2ControllerWithOptions(parent, profile.Get(), view.Get());
            if (FAILED(rc)) {
                g.init_hr = rc;
                g.init_step = "create-controller";
            }
            return S_OK;
        });
    auto rc = CreateCoreWebView2EnvironmentWithOptions(nullptr, folder.c_str(), options.Get(),
                                                       created.Get());
    if (FAILED(rc)) {
        g.init_hr = rc;
        g.init_step = "create-environment";
        return false;
    }
    return pump_until([] { return g.ready || g.init_hr != E_FAIL || g.init_step != "start"; },
                      20000) && g.ready;
}

Message request(std::uint64_t id, Command command, std::string origin_value = {},
                std::string url = {}, std::string selection = {}) {
    Message m;
    m.request_id = id;
    m.command = command;
    m.status = Status::ok;
    m.origin = std::move(origin_value);
    m.url = std::move(url);
    m.selection = std::move(selection);
    return m;
}

Result submit(const Message& m, bool gesture = false) { return g.adapter->submit(m, gesture); }

// Waits until the adapter is idle again (or terminal) after a navigation.
bool settle(DWORD timeout_ms = 8000) {
    return pump_until([] {
        return g.browser->phase() != Phase::navigating;
    }, timeout_ms);
}

bool navigate_and_settle(std::uint64_t id, const std::string& url, bool gesture = false) {
    auto r = submit(request(id, Command::navigate, kSite, url), gesture);
    if (r.status != Status::ok) return false;
    if (FAILED(g.web->Navigate(wide(url).c_str()))) return false;
    return settle();
}

bool run_scenarios() {
    // 1. Initial state: nothing committed before a real navigation.
    check(g.browser->document_generation() == 0, "initial generation is zero");
    check(g.browser->current_url().empty(), "initial URL empty");
    check(!g.browser->has_committed_document(), "no committed document at start");
    check(g.adapter->on_navigation_completed(999, true, 0).status == Status::stale,
          "unsolicited completion is stale");

    // 2. Allowed navigate commits the visible document.
    check(navigate_and_settle(1, kPage), "navigate /page commits");
    check(g.browser->current_url() == kPage, "committed URL is /page");
    check(g.browser->document_generation() == 1, "generation 1 after first commit");
    check(g.browser->history_size() == 1, "history has one entry");
    check(g.browser->phase() == Phase::idle, "idle after commit");

    // 3. Resources: same-origin img/js allowed; external img/js blocked 403;
    //    iframe navigation canceled; popup handled.
    check(g.allowed_requests >= 2, "same-origin resources were served");
    check(g.blocked_requests >= 2, "external resources were blocked");
    check(g.last_blocked_uri.starts_with("https://external.example/"),
          "blocked request was the external resource");
    check(g.canceled_frames >= 1, "iframe navigation canceled");
    check(g.handled_popups >= 1, "popup handled");

    // 4. Redirect: a fixture that answers 302 must not commit.
    fixtures["/redirect"] = {302, L"Found", L"Location: https://fixture.example/next\r\n", ""};
    check(navigate_and_settle(2, std::string(kSite) + "/redirect", true), "redirect settles");
    check(g.browser->current_url() == kPage, "redirect did not change visible URL");
    check(g.browser->document_generation() == 1, "redirect did not advance generation");

    // 5. 204/no content: completion without a new document must not commit.
    fixtures["/nocontent"] = {204, L"No Content", L"\r\n", ""};
    check(navigate_and_settle(3, std::string(kSite) + "/nocontent", true), "204 settles");
    check(g.browser->current_url() == kPage, "204 did not change visible URL");
    check(g.browser->document_generation() == 1, "204 did not advance generation");

    // 6. Navigate to /next, then back, forward, reload.
    check(navigate_and_settle(4, kNext, true), "navigate /next commits");
    check(g.browser->current_url() == kNext, "visible URL is /next");
    check(g.browser->document_generation() == 2, "generation 2");
    check(g.browser->history_size() == 2, "history has two entries");

    check(submit(request(5, Command::back)).status == Status::ok, "back accepted");
    check(g.browser->current_url() == kNext, "back is not optimistic");
    g.web->GoBack();
    check(settle(), "back settles");
    check(g.browser->current_url() == kPage, "back committed /page");
    check(g.browser->document_generation() == 3, "back advanced generation");

    check(submit(request(6, Command::forward)).status == Status::ok, "forward accepted");
    check(g.browser->current_url() == kPage, "forward is not optimistic");
    g.web->GoForward();
    check(settle(), "forward settles");
    check(g.browser->current_url() == kNext, "forward committed /next");
    check(g.browser->document_generation() == 4, "forward advanced generation");

    check(submit(request(7, Command::reload)).status == Status::ok, "reload accepted");
    check(g.browser->current_url() == kNext, "reload is not optimistic");
    g.web->Reload();
    check(settle(), "reload settles");
    check(g.browser->current_url() == kNext, "reload committed /next");
    check(g.browser->document_generation() == 5, "reload advanced generation");
    check(g.browser->history_size() == 2, "reload did not duplicate history");

    // 7. Failed reload: fixture switched to 204, visible document unchanged.
    fixtures["/next"] = {204, L"No Content", L"\r\n", ""};
    check(submit(request(8, Command::reload)).status == Status::ok, "failed reload accepted");
    g.web->Reload();
    check(settle(), "failed reload settles");
    check(g.browser->current_url() == kNext, "failed reload kept visible URL");
    check(g.browser->document_generation() == 5, "failed reload kept generation");
    fixtures["/next"] = {200, L"OK", L"Content-Type: text/html\r\n",
                         "<html><body>next</body></html>"};

    // 8. Failed go-back: /page switched to 204.
    fixtures["/page"] = {204, L"No Content", L"\r\n", ""};
    check(submit(request(9, Command::back)).status == Status::ok, "failed back accepted");
    g.web->GoBack();
    check(settle(), "failed back settles");
    check(g.browser->current_url() == kNext, "failed back kept visible URL");
    check(g.browser->document_generation() == 5, "failed back kept generation");
    fixtures["/page"] = {200, L"OK", L"Content-Type: text/html\r\n",
                         "<html><body>page</body></html>"};

    // 9. Unexpected direct Navigate is canceled and never commits.
    g.web->Navigate(L"https://external.example/evil");
    pump_for(600);
    check(g.browser->current_url() == kNext, "unexpected navigate did not commit");
    check(g.browser->document_generation() == 5, "unexpected navigate kept generation");

    // 10. Stop during a pending navigation cancels it; later callbacks are stale.
    check(submit(request(10, Command::navigate, kSite, kPage, {}), true).status == Status::ok,
          "navigate for stop accepted");
    g.web->Navigate(wide(kPage).c_str());
    pump_for(50);
    check(submit(request(11, Command::stop)).status == Status::cancelled, "stop cancels pending");
    g.web->Stop();
    pump_for(400);
    check(g.browser->current_url() == kNext, "stop kept visible URL");
    check(g.browser->document_generation() == 5, "stop kept generation");
    check(g.adapter->on_navigation_completed(1, true, 0).status == Status::stale,
          "stale completion after stop rejected");

    // 11. Selection offer and exact one-shot handoff.
    const std::string selection = "Selected text";
    auto offered = submit(request(12, Command::select, kSite, {}, selection));
    check(offered.status == Status::offer, "selection offered on committed document");
    check(g.browser->phase() == Phase::selecting, "selecting phase");
    check(submit(request(13, Command::navigate, kSite, kPage, {}), true).status == Status::busy,
          "navigation blocked while selection pending");
    auto taken = g.browser->take_handoff(12, kSite, selection);
    check(taken.has_value() && *taken == selection, "handoff exact and one-shot");
    check(!g.browser->take_handoff(12, kSite, selection).has_value(), "second handoff refused");

    // 12. Download: cancel succeeds before Handled; no file written.
    g.legacy = std::make_unique<fjbrowser::Navigation>(std::string(kSite) + "/download.bin");
    check(navigate_and_settle(14, std::string(kSite) + "/download.bin", true),
          "download navigate settles");
    check(pump_until([] { return g.downloads != 0; }, 8000) && g.downloads == 1, "download event observed");
    check(g.attachment, "ABI 1 exact one-shot attachment after completion");
    check(g.download_cancel_ok, "download cancel succeeded");
    check(g.download_handled, "download handled only after cancel");
    check(g.download_result.cancel_required, "download result requires cancel");
    check(!g.download_result.handoff_allowed, "download handoff denied without selection");
    check(g.download_path.empty() || !std::filesystem::exists(g.download_path),
          "no download file written");

    // 13. Terminal cancel; later callbacks are stale.
    check(submit(request(15, Command::cancel)).status == Status::cancelled, "terminal cancel");
    check(g.browser->phase() == Phase::terminal, "terminal phase");
    check(g.adapter->on_navigation_completed(1, true, 0).status == Status::failed,
          "completion after terminal cancel rejected");

    return failures == 0;
}

} // namespace

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    install_fixtures();

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FjHarnessV2";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"harness", WS_OVERLAPPEDWINDOW,
                                  0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) {
        std::printf("FAIL: window\n");
        return 1;
    }

    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    std::wstring folder = std::wstring(temp) + L"fj-harness-v2-" +
                          std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(folder);
    g.download_dir = folder;

    if (!start_webview(window, folder)) {
        std::printf("BLOCKER: webview init failed at step=%s hr=0x%08lX\n",
                    g.init_step.c_str(), static_cast<unsigned long>(g.init_hr));
        if (g.controller) g.controller->Close();
        CoUninitialize();
        return 2;
    }

    g.browser = std::make_unique<Browser>(kSite);
    g.adapter = std::make_unique<NavigationAdapter>(*g.browser, current_source);

    run_scenarios();

    std::printf("checks=%d failures=%d allowed=%d blocked=%d frames=%d popups=%d downloads=%d\n",
                checks, failures, g.allowed_requests, g.blocked_requests, g.canceled_frames,
                g.handled_popups, g.downloads);
    if (failures != 0) {
        std::printf("--- events ---\n");
        for (const auto& e : g.events) std::printf("%s\n", e.c_str());
    }
    if (g.controller) g.controller->Close();
    g.web.Reset();
    g.controller.Reset();
    g.env.Reset();
    DestroyWindow(window);
    CoUninitialize();
    return failures == 0 ? 0 : 1;
}
