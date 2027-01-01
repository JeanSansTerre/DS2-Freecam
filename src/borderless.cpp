// Borderless window: while the game is in windowed mode, its window loses its title bar and edges and fills the
// screen it's on. Nothing in the game's code changes, these are Windows' own calls on its window, and switched off
// the window is as it was.
//
// Any resolution will do: Direct3D stretches the picture over the window's inside. If the picture has another shape
// than the screen, the window still covers the screen, but its inside is as much of it as the picture's shape allows,
// in the middle, and the rest is black.
//
// The game makes its window again when its display settings change, so this looks at it twice a second. Full screen
// is left alone: that is the game's (and Direct3D's), and the window counts again when it's back to windowed.
#include "common.h"
#include "fixes.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <stdlib.h>

namespace pm {

static const LONG EDGES = WS_CAPTION | WS_THICKFRAME;
// The thin raised or sunken edges that are left without these.
static const LONG EX_EDGES = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE;
static const int MOST_TRIES = 6;

static HWND g_window;  // the one we changed; what it had before:
static LONG g_style, g_ex;
static RECT g_rect;
static SIZE g_frame;  // how much bigger than its inside it was

// The black bars. The game's window does this on its own thread, in our procedure, which goes in front of the game's
// only for a picture of another shape.
static WNDPROC g_proc;            // the game's
static volatile bool g_barred;
static RECT g_screen, g_picture;  // where the window is then, and its inside

static bool framed(HWND w) { return (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; }
static LONG width(const RECT& r) { return r.right - r.left; }
static LONG height(const RECT& r) { return r.bottom - r.top; }

// The biggest window of this program that isn't a message box or another window's.
static BOOL CALLBACK look_at_window(HWND w, LPARAM best) {
    DWORD pid = 0;
    wchar_t name[16];
    RECT r, b;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    if ((GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) || !GetWindowRect(w, &r)) return TRUE;
    if (GetClassNameW(w, name, 16) && !lstrcmpW(name, L"#32770")) return TRUE;
    HWND* out = (HWND*)best;
    if (!*out || (GetWindowRect(*out, &b) && width(r) * height(r) > width(b) * height(b))) *out = w;
    return TRUE;
}

static bool full_screen() {  // Direct3D's own, in front
    QUERY_USER_NOTIFICATION_STATE s;
    return SUCCEEDED(SHQueryUserNotificationState(&s)) && s == QUNS_RUNNING_D3D_FULL_SCREEN;
}

static LRESULT CALLBACK bars_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    RECT at;
    if (g_barred && w == g_window) {
        if (m == WM_NCCALCSIZE) {
            RECT* r = (RECT*)lp;  // (with wp it's the first of three, at the same place)
            if (EqualRect(r, &g_screen)) {
                *r = g_picture;
                return 0;
            }
        } else if (m == WM_NCPAINT && GetWindowRect(w, &at) && EqualRect(&at, &g_screen)) {
            if (HDC dc = GetWindowDC(w)) {
                RECT all = at, in = g_picture;
                OffsetRect(&all, -at.left, -at.top);
                OffsetRect(&in, -at.left, -at.top);
                ExcludeClipRect(dc, in.left, in.top, in.right, in.bottom);
                FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
                ReleaseDC(w, dc);
            }
            return 0;
        } else if (m == WM_NCHITTEST && !PtInRect(&g_picture, {(short)LOWORD(lp), (short)HIWORD(lp)})) {
            return HTBORDER;  // a click there does nothing
        }
    }
    return IsWindowUnicode(w) ? CallWindowProcW(g_proc, w, m, wp, lp) : CallWindowProcA(g_proc, w, m, wp, lp);
}
static WNDPROC set_proc(HWND w, WNDPROC p) {
    return (WNDPROC)(IsWindowUnicode(w) ? SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)p) : SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)p));
}
static WNDPROC get_proc(HWND w) {
    return (WNDPROC)(IsWindowUnicode(w) ? GetWindowLongPtrW(w, GWLP_WNDPROC) : GetWindowLongPtrA(w, GWLP_WNDPROC));
}
static void covers_screen(HWND w, bool on) {  // the taskbar goes behind it, though its inside is smaller than the screen
    static ITaskbarList2* bar;
    if (!bar && on) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskbarList2, (void**)&bar))) bar = nullptr;
        else if (FAILED(bar->HrInit())) bar->Release(), bar = nullptr;
    }
    if (bar) bar->MarkFullscreenWindow(w, on);
}
static void bars(bool on) {  // before the window's place is set, which is when they count
    static HWND behind;      // the window our procedure is in
    if (on && behind != g_window) {
        g_proc = get_proc(g_window);
        behind = g_window;
        set_proc(g_window, bars_proc);
    }
    if (on != g_barred) covers_screen(g_window, on);
    g_barred = on;
    // If someone else's has come in front of ours since, ours stays and only passes everything on.
    if (!on && behind == g_window && behind && get_proc(g_window) == bars_proc) {
        set_proc(g_window, g_proc);
        behind = nullptr;
    }
}

// The size of the game's picture, from the inside of its window. Windows doesn't let a window with a title bar be
// taller than the screen, so a picture about that tall may have lost a little: then it's the screen's mode that fits.
static bool is_mode(const wchar_t* screen, SIZE* s) {
    LONG best = 0;
    DEVMODEW d{};
    d.dmSize = sizeof d;
    for (DWORD i = 0; EnumDisplaySettingsW(screen, i, &d); i++) {
        const LONG h = (LONG)d.dmPelsHeight;
        if ((LONG)d.dmPelsWidth == s->cx && h >= s->cy && h * 100 <= s->cy * 106 && (!best || h < best)) best = h;
    }
    if (best) s->cy = best;
    return best != 0;
}
static RECT place(const MONITORINFOEXW& m, SIZE s) {
    const RECT& all = m.rcMonitor;
    const LONG w = width(all), h = height(all);
    const bool sure = is_mode(m.szDevice, &s);
    if (s.cx <= 0 || s.cy <= 0) return all;
    const LONGLONG a = (LONGLONG)s.cx * h, b = (LONGLONG)s.cy * w;  // a > b: wider than the screen
    if (llabs(a - b) * 100 <= (sure ? 1 : 6) * (a > b ? a : b)) return all;
    RECT r = all;
    if (a > b) {
        const LONG in = MulDiv(w, s.cy, s.cx);
        r.top += (h - in) / 2;
        r.bottom = r.top + in;
    } else {
        const LONG in = MulDiv(h, s.cx, s.cy);
        r.left += (w - in) / 2;
        r.right = r.left + in;
    }
    return r;
}

static void change(HWND w, LONG style, LONG ex, const RECT& r) {
    SetWindowLongW(w, GWL_EXSTYLE, ex);
    SetWindowLongW(w, GWL_STYLE, style);
    SetWindowPos(w, nullptr, r.left, r.top, width(r), height(r), SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void put_back() {
    bars(false);
    const LONG style = GetWindowLongW(g_window, GWL_STYLE), ex = GetWindowLongW(g_window, GWL_EXSTYLE);
    change(g_window, style | (g_style & EDGES), ex | (g_ex & EX_EDGES), g_rect);
    logf("borderless window: off, the window is as it was");
}

// True while the game's window is borderless through this.
bool borderless_poll(bool on) {
    static HWND seen;      // with its edges, last time, and where
    static RECT seen_at;
    static int tries;
    static bool was;
    if (on != was) tries = 0, seen = nullptr;
    was = on;
    if (g_window && !IsWindow(g_window)) {
        g_window = nullptr;
        g_barred = false;
    }
    if (!on && !g_window) return false;

    HWND w = g_window;
    if (!w) EnumWindows(look_at_window, (LPARAM)&w);
    // Not now: it's looked at again in half a second. A window that doesn't answer would hold us up.
    if (!w || !IsWindowVisible(w) || IsIconic(w) || IsHungAppWindow(w)) return false;
    if (full_screen()) {
        if (g_barred) {
            bars(false);
            SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        return false;
    }
    RECT r;
    MONITORINFOEXW m{};
    m.cbSize = sizeof m;
    if (!GetWindowRect(w, &r) || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &m)) return false;
    const bool edges = framed(w), fills = EqualRect(&r, &m.rcMonitor);

    if (!on) {
        if (!edges) put_back();
        else bars(false);  // the game has made it its own again
        g_window = nullptr;
        return false;
    }
    if (!edges && !g_window) return false;  // the game has it without edges itself: full screen
    if (!edges && fills) {
        tries = 0;
        return true;
    }
    if (edges && fills) return false;  // on its way to full screen
    if (edges && (seen != w || !EqualRect(&r, &seen_at))) {  // new, or being moved: once it stays the same
        seen = w;
        seen_at = r;
        return false;
    }
    if (tries > MOST_TRIES) return false;
    if (++tries > MOST_TRIES) {
        logf("borderless window: the game keeps changing its window back, so it's left alone");
        return false;
    }
    const LONG style = GetWindowLongW(w, GWL_STYLE), ex = GetWindowLongW(w, GWL_EXSTYLE);
    RECT before{}, after{};
    GetClientRect(w, &before);
    SIZE s{before.right, before.bottom};
    if (edges) {
        g_window = w;
        g_style = style;
        g_ex = ex;
        g_rect = r;
        g_frame = {width(r) - s.cx, height(r) - s.cy};
    } else {  // the game gave it a new size: for its picture, or with the edges it thinks are there
        const SIZE less{width(r) - g_frame.cx, height(r) - g_frame.cy};
        SIZE mode = s = {width(r), height(r)};
        if (!is_mode(m.szDevice, &mode) || mode.cy != s.cy) s = less;
    }
    g_screen = m.rcMonitor;
    g_picture = place(m, s);
    bars(!EqualRect(&g_picture, &g_screen));
    change(w, style & ~EDGES, ex & ~EX_EDGES, m.rcMonitor);
    GetClientRect(w, &after);
    logf("borderless window: on, the picture went from %ldx%ld to %ldx%ld", s.cx, s.cy, after.right, after.bottom);
    return !framed(w) && GetWindowRect(w, &r) && EqualRect(&r, &m.rcMonitor);
}

}  // namespace pm
