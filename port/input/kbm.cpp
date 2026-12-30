#include "kbm.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "libs/input/cellPad.h"

namespace nobk::kbm {
namespace {
Config g_config;
HWND g_window = nullptr;
WNDPROC g_old = nullptr;
std::atomic<bool> g_blocked{false}, g_focused{false}, g_clicked{false}, g_clipped{false};
std::mutex g_mutex;
float g_x = 0, g_y = 0;
int g_wheel = 0;
std::atomic<ULONGLONG> g_moved{0};

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_INPUT: {
        RAWINPUT in;
        UINT size = sizeof in;
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) == UINT(-1) || in.header.dwType != RIM_TYPEMOUSE || g_blocked || GetForegroundWindow() != w) break;
        const RAWMOUSE &r = in.data.mouse;
        std::lock_guard<std::mutex> l(g_mutex);
        if (r.usFlags & MOUSE_MOVE_ABSOLUTE) {           // a remote desktop, a tablet
            static LONG x, y;
            static bool had = false;
            if (had) g_x += (r.lLastX - x) * 1920 / 65536.0f, g_y += (r.lLastY - y) * 1080 / 65536.0f;
            x = r.lLastX; y = r.lLastY; had = true;
        } else g_x += float(r.lLastX), g_y += float(r.lLastY);
        if (r.usButtonFlags & RI_MOUSE_WHEEL) g_wheel += short(r.usButtonData);
        if (r.lLastX || r.lLastY || r.usButtonFlags) g_moved = GetTickCount64();
        break;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: g_clicked = true; break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && !g_blocked && GetForegroundWindow() == w) { SetCursor(nullptr); return TRUE; }
        break;
    }
    return CallWindowProcA(g_old, w, m, wp, lp);
}
BOOL CALLBACK find(HWND w, LPARAM) {
    DWORD pid = 0;
    char name[64] = "";
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !GetClassNameA(w, name, sizeof name) || std::strcmp(name, "ps3recomp_d3d12_engine")) return TRUE;
    g_window = w;
    return FALSE;
}
void clip() {                                            // after a click the pointer stays in the window, until the panel opens or another window comes
    if (!active()) {
        if (g_clipped.exchange(false)) ClipCursor(nullptr);
        if (!g_focused) g_clicked = false;
        return;
    }
    RECT r;
    if (!GetClientRect(g_window, &r)) return;
    MapWindowPoints(g_window, nullptr, reinterpret_cast<POINT *>(&r), 2);
    MONITORINFO mi{sizeof mi};
    const bool whole = GetMonitorInfoA(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &mi) && !std::memcmp(&mi.rcMonitor, &r, sizeof r);
    if (!g_clicked && !whole) return;                    // a window: the player may be on the way to its frame
    RECT now;
    if (GetClipCursor(&now) && !std::memcmp(&now, &r, sizeof r)) return;
    ClipCursor(&r);
    g_clipped = true;
}
// NOBK_KBM_TEST=<file>: "<steps a second to the right> <down> <wheel> <key in hex> ..." while the file says so, for runs without a hand. The wheel's
// steps come once for each change of the file.
int g_test[8];
void test(const char *file) {
    static float x, y;
    static ULONGLONG last, next;
    static int wheel_was;
    const ULONGLONG t = GetTickCount64();
    if (t >= next) {
        next = t + 20;
        if (std::FILE *f = std::fopen(file, "r")) {
            int wheel = 0;
            std::memset(g_test, 0, sizeof g_test);
            if (std::fscanf(f, "%f %f %d", &x, &y, &wheel) == 3) for (int &k : g_test) if (std::fscanf(f, "%x", &k) != 1) break;
            std::fclose(f);
            std::lock_guard<std::mutex> l(g_mutex);
            if (wheel != wheel_was) g_wheel += (wheel - wheel_was) * WHEEL_DELTA, wheel_was = wheel;
        }
    }
    if (last && active()) { std::lock_guard<std::mutex> l(g_mutex); g_x += x * float(t - last) / 1000; g_y += y * float(t - last) / 1000; if (x || y) g_moved = t; }
    last = t;
}
const char *const g_test_file = std::getenv("NOBK_KBM_TEST");
int poll(void *, int focused, CellPadHostInput *out) {
    if (!g_window) {
        EnumWindows(find, 0);
        if (g_window) {
            g_old = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(proc)));
            const RAWINPUTDEVICE d{1, 2, 0, g_window};   // the mouse; its usual messages still come, for the panel
            const BOOL ok = RegisterRawInputDevices(&d, 1, sizeof d);
            std::fprintf(stderr, "[kbm] window %p%s\n", static_cast<void *>(g_window), ok ? "" : ", no raw mouse");
        }
    }
    g_focused = focused != 0 || g_test_file;
    if (g_test_file) test(g_test_file);
    if (!g_test_file) clip();
    if (!active()) return 0;
    if (down(VK_MENU)) return 0;                         // Alt+Tab, Alt+Enter: not the game's
    State s;
    for (const Key &k : g_config.keys) if (down(k.vk)) s.buttons |= k.button;
    s.forward = down(g_config.forward); s.back = down(g_config.back); s.left = down(g_config.left); s.right = down(g_config.right);
    const bool used = s.buttons || s.forward || s.back || s.left || s.right || GetTickCount64() - g_moved < 100;
    if (g_config.poll) g_config.poll(s);
    out->buttons = s.buttons;
    int x = int(s.right) - int(s.left), y = int(s.back) - int(s.forward);
    const int full = int((x && y ? 90 : 127) * s.amount);  // a stick goes round
    out->lx = std::uint8_t(128 + x * full); out->ly = std::uint8_t(128 + y * full);
    out->l2 = s.buttons & CELL_PAD_CTRL_L2 ? 255 : 0;
    out->r2 = s.buttons & CELL_PAD_CTRL_R2 ? 255 : 0;
    return used;
}
}  // namespace

void start(const Config &c) {
    if (std::getenv("PAD_NO_KEYBOARD")) return;
    g_config = c;
    cellPad_set_host_input(poll, nullptr);
}
void block(bool on) { g_blocked = on; }
bool active() { return g_focused && !g_blocked; }
bool down(int vk) {
    if (g_test_file) { for (const int k : g_test) if (k == vk) return true; return false; }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
void take(float &dx, float &dy) {
    std::lock_guard<std::mutex> l(g_mutex);
    dx = g_x; dy = g_y; g_x = g_y = 0;
}
int wheel() {
    std::lock_guard<std::mutex> l(g_mutex);
    const int n = g_wheel / WHEEL_DELTA;
    g_wheel -= n * WHEEL_DELTA;
    return n;
}
}  // namespace nobk::kbm
