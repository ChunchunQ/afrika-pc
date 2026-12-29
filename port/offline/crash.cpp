#include "crash.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

extern "C" void (*g_nobk_guest_exit)(int code);      // ppu_hle.cpp

namespace nobk::boot {
namespace fs = std::filesystem;
namespace {
fs::path g_user;
std::string g_title;
bool g_tell = false;
HANDLE g_go = nullptr, g_done = nullptr;
EXCEPTION_POINTERS *g_what = nullptr;
DWORD g_thread = 0;
volatile LONG g_once = 0;
LPTOP_LEVEL_EXCEPTION_FILTER g_before = nullptr;

std::string system_text() {
    std::ostringstream o;
    o << "version " << (version().empty() ? "development build" : version()) << "\n";
    OSVERSIONINFOW v{sizeof v};
    using Get = LONG(WINAPI *)(OSVERSIONINFOW *);
    if (auto get = reinterpret_cast<Get>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) get(&v);
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    o << "Windows " << v.dwMajorVersion << "." << v.dwMinorVersion << "." << v.dwBuildNumber << (wine ? " (Wine / Proton)" : "") << "\n";
    char cpu[128] = {};
    DWORD n = sizeof cpu;
    RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu, &n);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    MEMORYSTATUSEX m{sizeof m};
    GlobalMemoryStatusEx(&m);
    o << "processor " << cpu << ", " << si.dwNumberOfProcessors << " threads; memory " << (m.ullTotalPhys >> 20) << " MB, " << (m.ullAvailPhys >> 20) << " MB free\n";
    DISPLAY_DEVICEA d{sizeof d};
    for (DWORD i = 0; EnumDisplayDevicesA(nullptr, i, &d, 0); ++i)
        if (d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) {
            DEVMODEA dm{};
            dm.dmSize = sizeof dm;
            EnumDisplaySettingsA(d.DeviceName, ENUM_CURRENT_SETTINGS, &dm);
            o << "screen " << dm.dmPelsWidth << "x" << dm.dmPelsHeight << " " << dm.dmDisplayFrequency << " Hz on " << d.DeviceString << "\n";
        }
    return o.str();
}

void write_report() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"%04d-%02d-%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::error_code ec;
    const fs::path dir = g_user / "crash";
    fs::create_directories(dir, ec);
    const EXCEPTION_RECORD *r = g_what->ExceptionRecord;
    const auto at = reinterpret_cast<std::uintptr_t>(r->ExceptionAddress);
    HMODULE mod = nullptr;
    wchar_t file[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(at), &mod)) GetModuleFileNameW(mod, file, MAX_PATH);
    if (std::FILE *f = _wfopen((dir / (std::wstring(name) + L".txt")).c_str(), L"wb")) {
        std::fprintf(f, "%s stopped: %s 0x%08lX at %s+0x%llX, thread %lu\n", g_title.c_str(), (r->ExceptionCode >> 16) == 0xE000 ? "the game ended itself," : "exception", r->ExceptionCode, fs::path(file).filename().string().c_str(),
                     static_cast<unsigned long long>(at - reinterpret_cast<std::uintptr_t>(mod)), g_thread);
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
            std::fprintf(f, "%s address 0x%llX\n", r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading", static_cast<unsigned long long>(r->ExceptionInformation[1]));
        std::fprintf(f, "%s\n---- the end of the log\n", system_text().c_str());
        std::fflush(stderr);
        if (std::FILE *l = _wfopen((g_user / "log.txt").c_str(), L"rb")) {
            std::fseek(l, 0, SEEK_END);
            const long size = std::ftell(l), from = size > 32768 ? size - 32768 : 0;
            std::fseek(l, from, SEEK_SET);
            std::string s(static_cast<std::size_t>(size - from), '\0');
            s.resize(std::fread(s.data(), 1, s.size(), l));
            std::fwrite(s.data(), 1, s.size(), f);
            std::fclose(l);
        }
        std::fclose(f);
    }
    using Write = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    HMODULE help = LoadLibraryW(L"dbghelp.dll");
    if (auto write = help ? reinterpret_cast<Write>(GetProcAddress(help, "MiniDumpWriteDump")) : nullptr) {
        const HANDLE f = CreateFileW((dir / (std::wstring(name) + L".dmp")).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        MINIDUMP_EXCEPTION_INFORMATION x{g_thread, g_what, FALSE};
        write(GetCurrentProcess(), GetCurrentProcessId(), f, MINIDUMP_TYPE(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules), &x, nullptr, nullptr);
        CloseHandle(f);
    }
    if (g_tell) {
        const std::wstring text = std::wstring(g_title.begin(), g_title.end()) + L" has stopped working.\n\nThe report is here:\n" + (dir / name).wstring() + L".txt\n\nPut it into an issue on the project's page and it can be fixed.";
        MessageBoxW(nullptr, text.c_str(), L"Afrika", MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
    }
}

LONG WINAPI on_crash(EXCEPTION_POINTERS *e) {
    if (InterlockedExchange(&g_once, 1)) { Sleep(INFINITE); return EXCEPTION_EXECUTE_HANDLER; }   // a second thread falls while the first is written down
    g_what = e;
    g_thread = GetCurrentThreadId();
    SetEvent(g_go);                                  // on another thread: this one's stack may be full
    WaitForSingleObject(g_done, INFINITE);
    return g_before ? g_before(e) : EXCEPTION_EXECUTE_HANDLER;
}
// The game gives up by itself (its own abort): no exception of the PC's, so nobody would know why the window went away.
void on_guest_exit(int code) {
    if (InterlockedExchange(&g_once, 1)) return;
    static CONTEXT c;
    static EXCEPTION_RECORD r;
    static EXCEPTION_POINTERS e{&r, &c};
    RtlCaptureContext(&c);
    r.ExceptionCode = 0xE0000000u | DWORD(code & 0xFFFF);
    r.ExceptionAddress = reinterpret_cast<void *>(&on_guest_exit);
    Sleep(200);                                      // the log is written every 50 ms
    g_what = &e;
    g_thread = GetCurrentThreadId();
    SetEvent(g_go);
    WaitForSingleObject(g_done, INFINITE);
}
}  // namespace

std::string version() {
    std::wstring s(32768, L'\0');
    s.resize(GetModuleFileNameW(nullptr, s.data(), DWORD(s.size())));
    std::ifstream f(fs::path(s).parent_path() / "resources" / "nobk_version.txt");
    std::string line;
    while (std::getline(f, line)) if (line.rfind("version ", 0) == 0) return line.substr(8);
    return {};
}
void report_system() {
    std::istringstream in(system_text());
    for (std::string l; std::getline(in, l);) std::fprintf(stderr, "[report] %s\n", l.c_str());
}
void crash_reports(const std::wstring &userdata, const char *title, bool tell) {
    g_user = userdata; g_title = title; g_tell = tell;
    g_nobk_guest_exit = on_guest_exit;
    g_go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread([] { WaitForSingleObject(g_go, INFINITE); write_report(); SetEvent(g_done); }).detach();
    std::thread([] {                                 // the engine sets its own filter while it starts: ours goes on top of it
        Sleep(5000);
        const auto before = SetUnhandledExceptionFilter(on_crash);
        if (before != on_crash) g_before = before;
        if (const char *s = std::getenv("NOBK_CRASH_AFTER")) { Sleep(DWORD(std::atoi(s)) * 1000); *reinterpret_cast<volatile int *>(std::uintptr_t(0x10)) = 1; }   // a test of the report
    }).detach();
    SetUnhandledExceptionFilter(on_crash);
}
}  // namespace nobk::boot
