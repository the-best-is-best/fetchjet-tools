#include <windows.h>
#include "contract.h"
#include <cstdio>
#include <filesystem>
#include <new>

using namespace fjbrowser;

int main() {
    wchar_t module[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, module, MAX_PATH)) return 1;
    auto exe = std::filesystem::path(module).parent_path() / L"surface_fixture.exe";
    auto owner = CreateWindowW(L"STATIC", L"FetchJet private fixture", WS_OVERLAPPEDWINDOW,
        0, 0, 880, 640, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!owner) return 2;
    ShowWindow(owner, SW_SHOWNOACTIVATE);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Channel), nullptr);
    auto view = MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(Channel));
    if (!view) return 3;
    auto &ch = *new (view) Channel{};
    ch.window = reinterpret_cast<uintptr_t>(owner);
    ch.pid = GetCurrentProcessId();
    std::string url = "https://fixture.example/file.bin";
    ch.request.set(url);
    auto cmd = L"\"" + exe.wstring() + L"\" --fetchjet-browser-v1 " + std::to_wstring(reinterpret_cast<uintptr_t>(map));
    auto job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) return 4;
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof start;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    start.lpAttributeList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, size));
    if (!InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size) ||
        !UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   &map, sizeof map, nullptr, nullptr)) return 5;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                        CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &start.StartupInfo, &pi)) return 6;
    if (!AssignProcessToJobObject(job, pi.hProcess) || ResumeThread(pi.hThread) == DWORD(-1)) {
        TerminateProcess(pi.hProcess, 1);
        return 7;
    }
    DeleteProcThreadAttributeList(start.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, start.lpAttributeList);
    CloseHandle(pi.hThread);
    auto begin = GetTickCount64(), next = begin;
    int stage = 0;
    while (GetTickCount64()-begin < 30000 && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        std::atomic_ref(ch.heartbeat).fetch_add(1);
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        auto bar = FindWindowExW(owner, nullptr, L"FetchJetBrowserTabs", nullptr);
        if (std::atomic_ref(ch.ready).load() && bar && GetTickCount64() >= next && stage < 6) {
            int tabs[]{6,7,6,7,6,7};
            int buttons[]{4,6,7,5,4,4};
            auto target = GetDlgItem(bar, buttons[stage]);
            auto tab = GetDlgItem(bar, tabs[stage]);
            if (IsWindowVisible(tab) && !IsWindowEnabled(tab) && IsWindowVisible(target) && IsWindowEnabled(target)) {
                PostMessageW(target, BM_CLICK, 0, 0);
                next = GetTickCount64()+600;
                ++stage;
            }
        }
        Sleep(25);
    }
    DWORD status = 0;
    GetExitCodeProcess(pi.hProcess, &status);
    Review review;
    bool ok = stage == 6 && status == DWORD(Exit::offer) && review.begin(url) &&
        review.finish(ch, Exit::offer) == url && review.take(url) == url && review.take(url).empty();
    std::printf("%s native tabs, switch, close, attachment, one-shot review stage=%d exit=%lu\n",
                ok ? "PASS" : "FAIL", stage, status);
    CloseHandle(job);
    CloseHandle(pi.hProcess);
    UnmapViewOfFile(view);
    CloseHandle(map);
    DestroyWindow(owner);
    return ok ? 0 : 8;
}
