#include <windows.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include "policy.h"
#include "ascii.h"
#include "tabs.h"
#ifdef FJ_SURFACE_FIXTURE
#include "surface_fixture.h"
#endif

#include <atomic>
#include <cwchar>
#include <memory>
#include <thread>

namespace {
using namespace fjbrowser;
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
static_assert(std::atomic_ref<std::int32_t>::is_always_lock_free);

std::wstring read(auto getter) {
    LPWSTR text = nullptr;
    auto hr = getter(&text);
    std::wstring value = SUCCEEDED(hr) && text ? text : L"";
    CoTaskMemFree(text);
    return value;
}

std::string ascii(auto getter) {
    return ascii_text(read(getter), capacity);
}

bool redirected() {
    for (auto key : {L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", L"WEBVIEW2_USER_DATA_FOLDER",
                     L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"WEBVIEW2_RELEASE_CHANNELS",
                     L"WEBVIEW2_CHANNEL_SEARCH_KIND", L"WEBVIEW2_RELEASE_CHANNEL_PREFERENCE",
                     L"WEBVIEW2_PIPE_FOR_SCRIPT_DEBUGGER", L"WEBVIEW2_WAIT_FOR_SCRIPT_DEBUGGER"})
        if (GetEnvironmentVariableW(key, nullptr, 0)) return true;
    for (auto root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        for (auto flag : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
            HKEY key = nullptr;
            auto rc = RegOpenKeyExW(root, L"Software\\Policies\\Microsoft\\Edge\\WebView2", 0, KEY_READ | flag, &key);
            if (key) RegCloseKey(key);
            if (rc != ERROR_FILE_NOT_FOUND && rc != ERROR_PATH_NOT_FOUND) return true;
        }
    }
    return false;
}

bool parent_process(DWORD pid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool match = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId()) {
            match = entry.th32ParentProcessID == pid;
            break;
        }
    }
    CloseHandle(snapshot);
    return match;
}

struct Surface : Tab {
    Channel &channel;
    HWND owner;
    HWND child = nullptr;
    Toolbar bar;
    std::array<std::unique_ptr<Tab>, Toolbar::limit> saved;
    int selected = 0;
    bool creating = true;
    int history = -1;
    bool create_tab();

    bool command(int action) {
        if (!web || creating || action < 0) return true;
        if (action < 3) {
            history = action;
            auto hr = action == 0 ? web->GoBack() : action == 1 ? web->GoForward() : web->Reload();
            if (FAILED(hr)) history = -1;
            return true;
        }
        int next = action-5;
        if (action == 3 || action == 4) {
            for (int i=0; i<Toolbar::limit; ++i)
                if (i != selected && bool(saved[i]) == (action == 4)) { next = i; break; }
            if (next < 0) return action == 3;
        } else if (next == selected || !saved[next]) return true;
        history = -1;
        if (FAILED(controller->put_IsVisible(FALSE))) return false;
        if (action == 4) shutdown();
        else saved[selected] = std::make_unique<Tab>(std::move(static_cast<Tab &>(*this)));
        selected = next;
        previous = {};
        if (!saved[next]) {
            static_cast<Tab &>(*this) = Tab(channel.request.get());
            creating = true;
            return position() && create_tab();
        }
        static_cast<Tab &>(*this) = std::move(*saved[next]);
        saved[next].reset();
        return position() && SUCCEEDED(controller->put_IsVisible(TRUE));
    }
    ComPtr<ICoreWebView2Environment> environment;
    Exit code = Exit::failure;
    bool done = false;
    RECT previous{};

    explicit Surface(Channel &ch) : Tab(ch.request.get()), channel(ch), owner(reinterpret_cast<HWND>(ch.window)) {}

    bool visible() const {
        DWORD pid = 0;
        return !done && !std::atomic_ref(channel.stop).load() &&
            GetWindowThreadProcessId(owner, &pid) && pid == channel.pid &&
            IsWindowVisible(owner) && !IsIconic(owner);
    }

    void finish(Exit status = Exit::failure) {
        navigation.revoke();
        done = true;
        code = status;
    }

    bool position() {
        RECT bounds{}, screen{};
        UINT dpi = GetDpiForWindow(owner);
        if (!dpi || !GetClientRect(owner, &bounds) || !GetWindowRect(owner, &screen)) return false;
        int top = MulDiv(toolbar, dpi, 96);
        bounds.bottom -= top;
        if (bounds.bottom <= 0 || bounds.right <= 0 || !IsWindow(child) || GetParent(child) != owner) return false;
        RECT target{screen.left, screen.top + top, bounds.right, bounds.bottom};
        if (EqualRect(&previous, &target)) return true;
        previous = target;
        if (!SetWindowPos(child, HWND_TOP, 0, top, bounds.right, bounds.bottom, SWP_NOACTIVATE)) return false;
        bounds.top = MulDiv(Toolbar::height, dpi, 96);
        if (bounds.bottom <= bounds.top) return false;
        bar.layout(bounds.right, bounds.top, selected, saved, !creating);
        return !controller || (SUCCEEDED(controller->put_Bounds(bounds)) &&
                              SUCCEEDED(controller->NotifyParentWindowPositionChanged()));
    }

    bool configure();
    bool start();

    void run() {
        if (!parent_process(channel.pid) || !visible() || redirected()) return;
        child = bar.create(owner);
        if (!child || !position() || !start()) return;
        auto birth = GetTickCount64();
        while (visible()) {
            auto now = GetTickCount64();
            if (expired(now - birth, web.Get() != nullptr) || !position()) break;
            if (!command(std::exchange(bar.pending, -1))) break;
            MSG msg{};
            for (int i = 0; i < 64 && !done && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
                if (msg.message == WM_QUIT) return;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!done && MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED) break;
        }
    }
    void close() {
        done = true;
        shutdown();
        for (auto &tab : saved) if (tab) tab->shutdown();
        environment.Reset();
        if (child) DestroyWindow(child);
    }
};

std::unique_ptr<Surface> active;
bool live() { return active && active->visible(); }

bool foreground(ICoreWebView2 *sender) {
    return live() && active->web && static_cast<ICoreWebView2 *>(active->web.Get()) == sender;
}

bool Surface::configure() {
    ComPtr<ICoreWebView2> core;
    ComPtr<ICoreWebView2Settings> base;
    ComPtr<ICoreWebView2Settings4> settings;
    ComPtr<ICoreWebView2Controller4> drag;
    if (FAILED(controller->put_IsVisible(FALSE)) ||
        FAILED(controller.As(&drag)) || FAILED(drag->put_AllowExternalDrop(FALSE)) ||
        FAILED(controller->get_CoreWebView2(&core)) || !core || FAILED(core.As(&web)) ||
        FAILED(web->get_Settings(&base)) || !base || FAILED(base.As(&settings)) ||
        FAILED(settings->put_IsScriptEnabled(FALSE)) || FAILED(settings->put_IsWebMessageEnabled(FALSE)) ||
        FAILED(settings->put_AreHostObjectsAllowed(FALSE)) || FAILED(settings->put_AreDevToolsEnabled(FALSE)) ||
        FAILED(settings->put_AreDefaultContextMenusEnabled(FALSE)) ||
        FAILED(settings->put_AreDefaultScriptDialogsEnabled(FALSE)) ||
        FAILED(settings->put_AreBrowserAcceleratorKeysEnabled(FALSE)) ||
        FAILED(settings->put_IsBuiltInErrorPageEnabled(FALSE)) ||
        FAILED(settings->put_IsPasswordAutosaveEnabled(FALSE)) ||
        FAILED(settings->put_IsGeneralAutofillEnabled(FALSE))) return false;

    EventRegistrationToken token{};
    auto starting = Callback<ICoreWebView2NavigationStartingEventHandler>(
        [](ICoreWebView2 *sender, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
            UINT64 id = 0;
            BOOL user = FALSE, redirect = FALSE;
            auto target = ascii([&](auto p) { return args->get_Uri(p); });
            if (!foreground(sender)) return args->put_Cancel(TRUE);
            auto command = std::exchange(active->history, -1);
            ComPtr<ICoreWebView2NavigationStartingEventArgs3> details;
            COREWEBVIEW2_NAVIGATION_KIND kind{};
            bool history = command >= 0 && SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&details))) &&
                SUCCEEDED(details->get_NavigationKind(&kind)) &&
                kind == (command == 2 ? COREWEBVIEW2_NAVIGATION_KIND_RELOAD : COREWEBVIEW2_NAVIGATION_KIND_BACK_OR_FORWARD);
            if (live() && SUCCEEDED(args->get_IsUserInitiated(&user)) &&
                SUCCEEDED(args->get_IsRedirected(&redirect)) && SUCCEEDED(args->get_NavigationId(&id)) &&
                active->navigation.start(target, id, user || history, redirect)) return S_OK;
            if (live()) active->finish();
            return args->put_Cancel(TRUE);
        });
    auto completed = Callback<ICoreWebView2NavigationCompletedEventHandler>(
        [](ICoreWebView2 *sender, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
            UINT64 id = 0;
            if (!foreground(sender)) return S_OK;
            if (FAILED(args->get_NavigationId(&id))) active->finish();
            else {
                COREWEBVIEW2_WEB_ERROR_STATUS error{};
                BOOL success = TRUE;
                bool aborted = SUCCEEDED(args->get_IsSuccess(&success)) && !success &&
                    SUCCEEDED(args->get_WebErrorStatus(&error)) &&
                    error == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED;
                active->navigation.completed(id, aborted);
            }
            return S_OK;
        });
    auto download = Callback<ICoreWebView2DownloadStartingEventHandler>(
        [](ICoreWebView2 *sender, ICoreWebView2DownloadStartingEventArgs *args) -> HRESULT {
            auto cancel = args->put_Cancel(TRUE);
            auto hide = SUCCEEDED(cancel) ? args->put_Handled(TRUE) : cancel;
            if (!foreground(sender)) return cancel;
            ComPtr<ICoreWebView2DownloadOperation> operation;
            std::string url;
            if (SUCCEEDED(cancel) && SUCCEEDED(hide) && SUCCEEDED(args->get_DownloadOperation(&operation)) && operation)
                url = ascii([&](auto p) { return operation->get_Uri(p); });
            bool offer = active->navigation.attachment(url) && active->channel.reply.set(url);
            active->finish(offer ? Exit::offer : Exit::failure);
            return cancel;
        });
    ComPtr<ICoreWebView2WebResourceResponse> denied;
    if (FAILED(environment->CreateWebResourceResponse(nullptr, 403, L"Forbidden", L"", &denied)) || !denied)
        return false;
    auto resources = Callback<ICoreWebView2WebResourceRequestedEventHandler>(
        [denied](ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args) -> HRESULT {
            ComPtr<ICoreWebView2WebResourceRequest> request;
            if (foreground(sender) && SUCCEEDED(args->get_Request(&request)) && request &&
                active->navigation.get(ascii([&](auto p) { return request->get_Method(p); }),
                                       ascii([&](auto p) { return request->get_Uri(p); }))) {
#ifdef FJ_SURFACE_FIXTURE
                return fixture_response(active->environment.Get(), args, active->selected);
#else
                return S_OK;
#endif
            }
            auto result = args->put_Response(denied.Get());
            if (FAILED(result) && live()) active->finish();
            return result;
        });
    return SUCCEEDED(web->add_NavigationStarting(starting.Get(), &token)) &&
        SUCCEEDED(web->add_NavigationCompleted(completed.Get(), &token)) &&
        SUCCEEDED(web->add_DownloadStarting(download.Get(), &token)) &&
        SUCCEEDED(web->add_WebResourceRequested(resources.Get(), &token)) &&
        SUCCEEDED(web->AddWebResourceRequestedFilterWithRequestSourceKinds(
            L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL)) &&
        SUCCEEDED(web->add_FrameNavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *a) { return a->put_Cancel(TRUE); }).Get(), &token)) &&
        SUCCEEDED(web->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *a) {
                return a->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            }).Get(), &token)) &&
        SUCCEEDED(web->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *a) { return a->put_Handled(TRUE); }).Get(), &token)) &&
        SUCCEEDED(web->add_LaunchingExternalUriScheme(Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2LaunchingExternalUriSchemeEventArgs *a) { return a->put_Cancel(TRUE); }).Get(), &token)) &&
        SUCCEEDED(web->add_BasicAuthenticationRequested(Callback<ICoreWebView2BasicAuthenticationRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2BasicAuthenticationRequestedEventArgs *a) { return a->put_Cancel(TRUE); }).Get(), &token)) &&
        SUCCEEDED(web->add_ClientCertificateRequested(Callback<ICoreWebView2ClientCertificateRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2ClientCertificateRequestedEventArgs *a) { return a->put_Cancel(TRUE); }).Get(), &token)) &&
        SUCCEEDED(web->add_ServerCertificateErrorDetected(Callback<ICoreWebView2ServerCertificateErrorDetectedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2ServerCertificateErrorDetectedEventArgs *a) {
                if (live()) active->finish();
                return a->put_Action(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL);
            }).Get(), &token)) &&
        SUCCEEDED(web->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *) -> HRESULT {
                if (live()) active->finish();
                return S_OK;
            }).Get(), &token));
}

bool Surface::start() {
    auto options = Make<CoreWebView2EnvironmentOptions>();
    ComPtr<ICoreWebView2EnvironmentOptions7> channels;
    ComPtr<ICoreWebView2EnvironmentOptions2> exclusive;
    if (!options || FAILED(options.As(&channels)) ||
        FAILED(channels->put_ReleaseChannels(COREWEBVIEW2_RELEASE_CHANNELS_STABLE)) ||
        FAILED(options.As(&exclusive)) || FAILED(exclusive->put_ExclusiveUserDataFolderAccess(TRUE)) ||
        FAILED(options->put_AllowSingleSignOnUsingOSPrimaryAccount(FALSE))) return false;
    auto version = ascii([&](auto p) {
        return GetAvailableCoreWebView2BrowserVersionStringWithOptions(nullptr, options.Get(), p);
    });
    if (!supported(version)) {
        finish(Exit::no_runtime);
        return false;
    }
#ifdef FJ_SURFACE_FIXTURE
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return false;
    auto folder = std::wstring(temp) + L"fj-surface-" + std::to_wstring(GetCurrentProcessId()) +
                  L"-" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return false;
#else
    auto folder = read([](auto p) { return SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, p); });
    if (folder.empty()) return false;
    folder += L"\\FetchJet\\BrowserTool-v1";
#endif
    auto created = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [](HRESULT hr, ICoreWebView2Environment *result) -> HRESULT {
            if (!live()) return S_OK;
            active->environment = result;
            if (FAILED(hr) || !result || !supported(ascii([&](auto p) { return result->get_BrowserVersionString(p); })) ||
                !active->create_tab()) active->finish();
            return S_OK;
        });
    return SUCCEEDED(CreateCoreWebView2EnvironmentWithOptions(nullptr, folder.c_str(), options.Get(), created.Get()));
}

bool Surface::create_tab() {
    auto view = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [](HRESULT hr, ICoreWebView2Controller *result) -> HRESULT {
            if (!live()) {
                if (result) result->Close();
                return S_OK;
            }
            active->controller = result;
            active->creating = false;
            active->previous = {};
            auto text = active->channel.request.get();
            std::wstring url(text.begin(), text.end());
            if (FAILED(hr) || !result || !active->configure() || !active->position() ||
                FAILED(result->put_IsVisible(TRUE)) || !live() || FAILED(active->web->Navigate(url.c_str()))) {
                active->finish();
                return S_OK;
            }
            ShowWindow(active->child, SW_SHOWNOACTIVATE);
            std::atomic_ref(active->channel.ready).store(1);
            return S_OK;
        });
    ComPtr<ICoreWebView2Environment10> env;
    ComPtr<ICoreWebView2ControllerOptions> profile;
    return SUCCEEDED(environment.As(&env)) && SUCCEEDED(env->CreateCoreWebView2ControllerOptions(&profile)) &&
        profile && SUCCEEDED(profile->put_IsInPrivateModeEnabled(TRUE)) &&
        SUCCEEDED(env->CreateCoreWebView2ControllerWithOptions(child, profile.Get(), view.Get()));
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    using namespace fjbrowser;
    constexpr int error = static_cast<int>(Exit::failure);
    BOOL managed = FALSE;
    constexpr std::wstring_view prefix = L"--fetchjet-browser-v1 ";
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        !IsProcessInJob(GetCurrentProcess(), nullptr, &managed) || !managed ||
        !args || !std::wstring_view(args).starts_with(prefix)) return error;
    std::wstring_view id(args + prefix.size());
    if (id.empty() || id.size() > 10 || id.find_first_not_of(L"0123456789") != id.npos) return error;
    auto file = reinterpret_cast<HANDLE>(std::wcstoull(id.data(), nullptr, 10));
    if (!file || file == INVALID_HANDLE_VALUE || !SetHandleInformation(file, HANDLE_FLAG_INHERIT, 0)) return error;
    auto ch = static_cast<Channel *>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Channel)));
    CloseHandle(file);
    if (!ch || !valid(*ch) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return error;
    std::jthread deadline([ch](std::stop_token stop) {
        auto pulse = std::atomic_ref(ch->heartbeat).load();
        auto start = GetTickCount64(), last = start;
        while (!stop.stop_requested()) {
            Sleep(100);
            auto now = GetTickCount64();
            auto tick = std::atomic_ref(ch->heartbeat).load();
            if (tick != pulse) { pulse = tick; last = now; }
            if (now - last > 5000 || expired(now - start, std::atomic_ref(ch->ready).load() == 1))
                TerminateProcess(GetCurrentProcess(), static_cast<UINT>(Exit::failure));
        }
    });
    active = std::make_unique<Surface>(*ch);
    active->run();
    active->close();
    auto code = active->code;
    active.reset();
    CoUninitialize();
    deadline.request_stop();
    deadline.join();
    UnmapViewOfFile(ch);
    return static_cast<int>(code);
}
