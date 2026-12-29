/*
 * ps3recomp - Windows native OSK host (PS3RECOMP_NATIVE_OSK_WIN32)
 *
 * A small text window: the title's prompt, one edit field, OK and Cancel. The
 * shared lifecycle in osk_native.c owns guest state and sysutil events; this
 * file only shows the request and reports the answer. Each dialog runs on its
 * own thread with its own message loop, so the game keeps drawing behind it.
 *
 * PS3RECOMP_OSK_AUTO=1 answers OK at once with the request's initial text (or
 * PS3RECOMP_OSK_INITIAL_TEXT), for unattended runs.
 */
#include "osk_native.h"
#if defined(PS3RECOMP_NATIVE_OSK) && defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

enum { ID_EDIT = 100 };
#define WM_OSK_CLOSE (WM_APP + 1)

static HWND volatile s_window;           /* the open dialog, for close from the guest thread */
static volatile LONG64 s_window_token;

int (*ps3_osk_port_open)(const OskNativeRequest* request);
void (*ps3_osk_port_close)(void);

int osk_native_available(void) { return 1; }

static LRESULT CALLBACK osk_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    OskNativeRequest* rq = (OskNativeRequest*)GetWindowLongPtrW(w, GWLP_USERDATA);
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            WCHAR text[513];
            int n = GetDlgItemTextW(w, ID_EDIT, text, 513);
            if (rq) osk_native_did_finish(rq->token, LOWORD(wp) == IDOK ? 0 : 1, (const uint16_t*)text, (uint32_t)n);
            DestroyWindow(w);
        }
        return 0;
    case WM_CLOSE:
        if (rq) osk_native_did_finish(rq->token, 1, NULL, 0);
        DestroyWindow(w);
        return 0;
    case WM_OSK_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static HWND osk_child(HWND parent, const WCHAR* cls, const WCHAR* text, DWORD style, int id,
                      int x, int y, int cx, int cy, HFONT font)
{
    HWND c = CreateWindowExW(cls[0] == L'E' ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, cx, cy, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static DWORD WINAPI osk_thread(LPVOID param)
{
    OskNativeRequest* rq = (OskNativeRequest*)param;
    static ATOM cls;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!cls) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = osk_proc; wc.hInstance = inst; wc.lpszClassName = L"ps3recomp_osk";
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        cls = RegisterClassW(&wc);
    }
    const int cx = 460, cy = 170;
    RECT r = {0, 0, cx, cy}, area;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&r, style, FALSE);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int w = r.right - r.left, h = r.bottom - r.top;
    HWND win = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, L"ps3recomp_osk", L"", style,
                               area.left + (area.right - area.left - w) / 2,
                               area.top + (area.bottom - area.top - h) / 2, w, h, NULL, NULL, inst, NULL);
    if (!win) {
        osk_native_did_open(rq->token);
        osk_native_did_finish(rq->token, 1, NULL, 0);
        free(rq);
        return 0;
    }
    SetWindowLongPtrW(win, GWLP_USERDATA, (LONG_PTR)rq);
    HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    osk_child(win, L"STATIC", (const WCHAR*)rq->message, SS_NOPREFIX, 0, 16, 12, cx - 32, 48, font);
    HWND edit = osk_child(win, L"EDIT", (const WCHAR*)rq->initial,
                          WS_TABSTOP | ES_AUTOHSCROLL | ((rq->panels & 0x20000000u) ? ES_PASSWORD : 0),
                          ID_EDIT, 16, 66, cx - 32, 32, font);
    SendMessageW(edit, EM_SETLIMITTEXT, rq->limit, 0);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    osk_child(win, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, cx - 232, 118, 100, 36, font);
    osk_child(win, L"BUTTON", L"Cancel", WS_TABSTOP, IDCANCEL, cx - 116, 118, 100, 36, font);

    s_window = win;
    InterlockedExchange64(&s_window_token, (LONG64)rq->token);
    osk_native_did_open(rq->token);
    ShowWindow(win, SW_SHOW);
    SetForegroundWindow(win);
    SetFocus(edit);
    if (!osk_native_is_open(rq->token)) PostMessageW(win, WM_OSK_CLOSE, 0, 0);   /* aborted meanwhile */

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(win, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    InterlockedExchange64(&s_window_token, 0);
    s_window = NULL;
    DeleteObject(font);
    free(rq);
    return 0;
}

void osk_native_open(const OskNativeRequest* request)
{
    const char* a = getenv("PS3RECOMP_OSK_AUTO");
    if (a && atoi(a)) {
        uint32_t n = 0;
        while (n < 512 && request->initial[n]) n++;
        osk_native_did_open(request->token);
        osk_native_did_finish(request->token, 0, request->initial, n);
        return;
    }
    if (ps3_osk_port_open && ps3_osk_port_open(request)) return;
    OskNativeRequest* copy = (OskNativeRequest*)malloc(sizeof *copy);
    HANDLE t = NULL;
    if (copy) { *copy = *request; t = CreateThread(NULL, 0, osk_thread, copy, 0, NULL); }
    if (t) { CloseHandle(t); return; }
    free(copy);
    osk_native_did_open(request->token);
    osk_native_did_finish(request->token, 1, NULL, 0);
}

void osk_native_close(uint64_t token)
{
    if (ps3_osk_port_close) ps3_osk_port_close();
    HWND w = s_window;
    if (w && (uint64_t)s_window_token == token) PostMessageW(w, WM_OSK_CLOSE, 0, 0);
}

void osk_native_confirm(uint64_t token)
{
    HWND w = s_window;
    if (w && (uint64_t)s_window_token == token) PostMessageW(w, WM_COMMAND, IDOK, 0);
}
#endif
