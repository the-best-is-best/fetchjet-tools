#pragma once
#include <array>

namespace {
struct Tab {
    fjbrowser::Navigation navigation;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2_22> web;
    explicit Tab(const std::string &url) : navigation(url) {}
    void shutdown() {
        navigation.revoke();
        if (web) web->Stop();
        if (controller) controller->Close();
        web.Reset();
        controller.Reset();
    }
};

struct Toolbar {
    static constexpr int limit = 8;
    static constexpr int height = 36;
    std::array<HWND, limit+5> controls{};
    int pending = -1;

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Toolbar *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Toolbar *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == WM_COMMAND && HIWORD(w) == BN_CLICKED) {
            int i = LOWORD(w)-1;
            if (i >= 0 && i < int(self->controls.size()) && self->controls[i] == reinterpret_cast<HWND>(l))
                self->pending = i;
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    HWND create(HWND owner) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FetchJetBrowserTabs";
        wc.lpfnWndProc = proc;
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        if (!RegisterClassW(&wc)) return nullptr;
        auto hwnd = CreateWindowExW(0, wc.lpszClassName, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                    0, 0, 1, 1, owner, nullptr, wc.hInstance, this);
        if (!hwnd) return nullptr;
        constexpr const wchar_t *names[] = {L"←", L"→", L"↻", L"+", L"×", L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8"};
        for (int i=0; i<int(controls.size()); ++i) {
            controls[i] = CreateWindowExW(0, L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(INT_PTR(i+1)), wc.hInstance, nullptr);
            if (!controls[i]) {
                DestroyWindow(hwnd);
                return nullptr;
            }
        }
        return hwnd;
    }

    void layout(int width, int h, int selected, const auto &saved, bool enabled) {
        int step = (std::min)(width / int(controls.size()), h*3/2);
        for (int i=0; i<int(controls.size()); ++i) {
            bool visible = i<5 || selected==i-5 || saved[i-5];
            ShowWindow(controls[i], visible ? SW_SHOWNOACTIVATE : SW_HIDE);
            EnableWindow(controls[i], enabled && selected!=i-5);
            MoveWindow(controls[i], step*i, 0, step, h, TRUE);
        }
    }
};
}
