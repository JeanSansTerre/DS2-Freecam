// Keyboard and mouse for photo mode: the same actions as the pad, from keys and the mouse.
// Read once per frame on the render thread (kbm_poll adds them to the pad's state), only while
// the game's window is in the foreground. While photo mode is on, the game's own DirectInput
// keyboard and mouse are blanked (GetDeviceState / GetDeviceData hooks), so a key pressed for
// photo mode doesn't also act in the game; the mouse's movement and wheel are read there first.
#define DIRECTINPUT_VERSION 0x0800
#define INITGUID
#include "common.h"
#include "shots.h"
#include <dinput.h>
#include "MinHook.h"
#include <math.h>
#include <stdio.h>

namespace pm {

static volatile LONG g_dx, g_dy, g_wheel;  // mouse movement and wheel seen in the game's DirectInput reads
static volatile DWORD g_di_tick;           // when the last mouse read came through (0: none yet)
static bool g_kbm_last = false;            // the last input came from the keyboard or mouse

typedef HRESULT(STDMETHODCALLTYPE* GetStateFn)(IDirectInputDevice8W*, DWORD, LPVOID);
typedef HRESULT(STDMETHODCALLTYPE* GetDataFn)(IDirectInputDevice8W*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
static GetStateFn o_state_kb, o_state_ms;
static GetDataFn o_data_kb, o_data_ms;

// Wine (and Windows) give the keyboard and the mouse one IDirectInputDevice8 vtable, so the
// keyboard's hooks also see the mouse's reads: each read is sorted by the device's type.
enum DevKind { DEV_OTHER, DEV_KB, DEV_MOUSE, DEV_PAD };
static const char* narrow_name(const wchar_t* w) {
    static char buf[260];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr);
    return buf;
}
static DevKind dev_kind(IDirectInputDevice8W* d) {
    static IDirectInputDevice8W* seen[8];
    static DevKind kinds[8];
    static int count;
    for (int i = 0; i < count; i++)
        if (seen[i] == d) return kinds[i];
    DIDEVICEINSTANCEW info = {};
    info.dwSize = sizeof(info);
    DevKind k = DEV_OTHER;
    if (SUCCEEDED(d->GetDeviceInfo(&info))) {
        BYTE t = GET_DIDEVICE_TYPE(info.dwDevType);
        k = t == DI8DEVTYPE_KEYBOARD ? DEV_KB : t == DI8DEVTYPE_MOUSE ? DEV_MOUSE
            : (t == DI8DEVTYPE_GAMEPAD || t == DI8DEVTYPE_JOYSTICK || t == DI8DEVTYPE_1STPERSON) ? DEV_PAD : DEV_OTHER;
        logf("kbm: the game reads DirectInput device \"%s\" (type %d)", narrow_name(info.tszProductName), (int)t);
    }
    if (count < 8) {
        seen[count] = d;
        kinds[count++] = k;
    }
    return k;
}

// ---- steady walking during a shot. The game walks relative to the camera we hand it; for the
// pad, xinput_proxy.cpp turns the left stick back. The keyboard has only 8 directions, so the
// movement keys (by position: W A S D, Z Q S D on AZERTY) are turned the same way and rounded to
// the nearest of the 8, with some hysteresis so a direction on a boundary doesn't flicker.
// (Build-46 sent the keys through the pad's stick instead: the game then switched between the
// keyboard and the pad every frame, and the character jittered.)
static const BYTE WALK_DIK[4] = {DIK_W, DIK_A, DIK_S, DIK_D};  // bits 1 W, 2 A, 4 S, 8 D
static const LONG SECTOR_BITS[8] = {1, 1 | 8, 8, 4 | 8, 4, 4 | 2, 2, 1 | 2};  // 45-degree steps, clockwise from forward
static LONG g_real_keys;  // the movement keys actually held (data reads)
static LONG g_told_keys;  // the movement keys the game was told are held (data reads)
static int g_sector = -1;
static LONG turned_keys(LONG real) {
    float m[4];
    if (!camera_stick_map(m)) {
        g_sector = -1;
        return real;
    }
    float x = (float)(((real & 8) ? 1 : 0) - ((real & 2) ? 1 : 0)), y = (float)(((real & 1) ? 1 : 0) - ((real & 4) ? 1 : 0));
    if (x == 0 && y == 0) {
        g_sector = -1;
        return 0;
    }
    float tx = m[0] * x + m[1] * y, ty = m[2] * x + m[3] * y;
    float a = atan2f(tx, ty) * 57.29578f;  // 0 forward, 90 right
    if (a < 0) a += 360;
    if (g_sector >= 0) {
        float d = a - g_sector * 45.0f;
        while (d > 180) d -= 360;
        while (d < -180) d += 360;
        if (fabsf(d) < 22.5f + 8.0f) return SECTOR_BITS[g_sector];
    }
    g_sector = (int)(a / 45.0f + 0.5f) % 8;
    return SECTOR_BITS[g_sector];
}
static bool walk_active() {
    float m[4];
    return camera_stick_map(m);
}
static bool game_in_front();
// Steady, smooth keys (test): the keys walk through the pad's stick, so they aren't limited to 8
// directions. Build-46 did that and the character jittered, probably because the game switched
// between keyboard and pad each frame; so here the mouse is kept from the game as well.
// The movement keys held, for kbm_walk_vector: as the game's state reads and as its buffered
// reads see them. The game makes both kinds of read; build-53's log showed the keys' stick on only
// about half the pad reads, because each kind of read overwrote the one value with its own view
// (the buffered one saw no keys), and the character jittered between walking and stopping.
static volatile LONG g_state_keys, g_data_keys;
volatile LONG g_kb_reads;  // keyboard state reads during smooth keys (the walking log)  // the movement keys held, for kbm_walk_vector
static bool smooth_active() { return walk_active() && shots_walk_smooth_keys() && xinput_pad_live(); }
bool kbm_walk_vector(float* x, float* y) {
    if (!smooth_active()) return false;
    // From Windows' own key state, not from the game's keyboard reads: build-54's log still showed
    // the keys missing from about half the pad reads. (Scan codes to keys for this layout, so the
    // keys by position: Z Q S D on AZERTY.)
    static UINT vk[4];
    if (!vk[0])
        for (int i = 0; i < 4; i++) vk[i] = MapVirtualKeyW(WALK_DIK[i], MAPVK_VSC_TO_VK);
    LONG k = 0;
    if (game_in_front())
        for (int i = 0; i < 4; i++)
            if (vk[i] && (GetAsyncKeyState((int)vk[i]) & 0x8000)) k |= 1 << i;
    (void)g_state_keys;
    (void)g_data_keys;
    float fx = (float)(((k & 8) ? 1 : 0) - ((k & 2) ? 1 : 0)), fy = (float)(((k & 1) ? 1 : 0) - ((k & 4) ? 1 : 0));
    if (fx == 0 && fy == 0) return false;
    float l = sqrtf(fx * fx + fy * fy);
    *x = fx / l;
    *y = fy / l;
    return true;
}

static HRESULT state_read(GetStateFn orig, IDirectInputDevice8W* d, DWORD n, LPVOID p) {
    HRESULT r = orig(d, n, p);
    if (!(g_photo_mode || ui_panel_open()) && SUCCEEDED(r) && p && n >= 256 && walk_active() && dev_kind(d) == DEV_KB) {
        BYTE* keys = (BYTE*)p;
        LONG bits = 0;
        for (int i = 0; i < 4; i++)
            if (keys[WALK_DIK[i]] & 0x80) bits |= 1 << i;
        {  // (a read that sees none only counts once none has been seen for 80 ms: in case some reads come up empty)
            static DWORD seen;
            DWORD now = GetTickCount();
            if (bits) seen = now;
            if (bits || now - seen > 80) g_state_keys = bits;
        }
        if (smooth_active()) {  // for the log: other keys held while the movement keys walk through the stick
            static DWORD last;
            InterlockedIncrement(&g_kb_reads);
            if (GetTickCount() - last > 200) {
                last = GetTickCount();
                char held[96] = "";
                int w = 0;
                for (int i = 0; i < 256 && w < 80; i++)
                    if ((keys[i] & 0x80) && i != DIK_W && i != DIK_A && i != DIK_S && i != DIK_D) w += snprintf(held + w, sizeof held - w, " %02X", i);
                if (held[0]) logf("walking: other keys held:%s", held);
            }
        }
        LONG out = smooth_active() ? 0 : turned_keys(bits);
        for (int i = 0; i < 4; i++) keys[WALK_DIK[i]] = (out & (1 << i)) ? 0x80 : 0;
        return r;
    }
    if (!(g_photo_mode || ui_panel_open()) && SUCCEEDED(r) && p && smooth_active() && dev_kind(d) == DEV_MOUSE) {
        ZeroMemory(p, n);
        return r;
    }
    if (!(g_photo_mode || ui_panel_open()) || FAILED(r) || !p) return r;
    DevKind k = dev_kind(d);
    if (k == DEV_MOUSE && n >= sizeof(DIMOUSESTATE)) {
        const DIMOUSESTATE* m = (const DIMOUSESTATE*)p;
        InterlockedAdd(&g_dx, m->lX);
        InterlockedAdd(&g_dy, m->lY);
        InterlockedAdd(&g_wheel, m->lZ);
        g_di_tick = GetTickCount() | 1;
    }
    // A DirectInput controller (one the game doesn't see through XInput, e.g. some PlayStation
    // pads without Steam Input) reports "input lost" rather than zeros, which would read as
    // both sticks pushed to a corner.
    if (k == DEV_PAD) return DIERR_INPUTLOST;
    if (k != DEV_OTHER) ZeroMemory(p, n);
    return r;
}
static HRESULT data_read(GetDataFn orig, IDirectInputDevice8W* d, DWORD sz, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    const DWORD cap = n ? *n : 0;  // room in the game's buffer
    HRESULT r = orig(d, sz, p, n, f);
    if (SUCCEEDED(r) && p && n && sz >= sizeof(DIDEVICEOBJECTDATA) && dev_kind(d) == DEV_KB) {
        // The movement keys' events are taken out; then the game gets press and release events
        // for the turned keys, where they differ from what it was told last.
        DWORD out = 0;
        for (DWORD i = 0; i < *n; i++) {
            BYTE* e = (BYTE*)p + (size_t)i * sz;
            const DIDEVICEOBJECTDATA* ev = (const DIDEVICEOBJECTDATA*)e;
            int which = -1;
            for (int k = 0; k < 4; k++)
                if (ev->dwOfs == WALK_DIK[k]) which = k;
            if (which >= 0) {
                if (ev->dwData & 0x80) g_real_keys |= 1 << which;
                else g_real_keys &= ~(1 << which);
                continue;
            }
            if (out != i) memmove((BYTE*)p + (size_t)out * sz, e, sz);
            out++;
        }
        if (g_photo_mode || ui_panel_open()) {  // ours: the game gets nothing (what it was told stands)
            *n = 0;
            return r;
        }
        g_data_keys = g_real_keys;
        if (smooth_active()) {
            InterlockedIncrement(&g_kb_reads);
            for (DWORD i = 0; i < out; i++) {  // other key events reaching the game during smooth keys
                const DIDEVICEOBJECTDATA* ev = (const DIDEVICEOBJECTDATA*)((const BYTE*)p + (size_t)i * sz);
                static int n_logged;
                if (n_logged++ < 200) logf("walking: key %02X %s reaches the game", (unsigned)ev->dwOfs, (ev->dwData & 0x80) ? "down" : "up");
            }
        }
        LONG want = smooth_active() ? 0 : walk_active() ? turned_keys(g_real_keys) : g_real_keys;
        for (int k = 0; k < 4 && out < cap; k++) {
            LONG bit = 1 << k;
            if ((want & bit) == (g_told_keys & bit)) continue;
            DIDEVICEOBJECTDATA* ev = (DIDEVICEOBJECTDATA*)((BYTE*)p + (size_t)out * sz);
            memset(ev, 0, sz);
            ev->dwOfs = WALK_DIK[k];
            ev->dwData = (want & bit) ? 0x80 : 0;
            ev->dwTimeStamp = GetTickCount();
            g_told_keys ^= bit;
            out++;
        }
        *n = out;
        return r;
    }
    if (!(g_photo_mode || ui_panel_open()) || !p || !n || FAILED(r)) return r;
    DevKind k = dev_kind(d);
    if (k == DEV_MOUSE) {
        for (DWORD i = 0; i < *n; i++) {
            const DIDEVICEOBJECTDATA* e = (const DIDEVICEOBJECTDATA*)((const BYTE*)p + (size_t)i * sz);
            if (e->dwOfs == DIMOFS_X) InterlockedAdd(&g_dx, (LONG)e->dwData);
            else if (e->dwOfs == DIMOFS_Y) InterlockedAdd(&g_dy, (LONG)e->dwData);
            else if (e->dwOfs == DIMOFS_Z) InterlockedAdd(&g_wheel, (LONG)e->dwData);
        }
        if (*n) g_di_tick = GetTickCount() | 1;
    }
    if (k != DEV_OTHER) *n = 0;  // read (so they are consumed), report none
    return r;
}
static HRESULT STDMETHODCALLTYPE hk_state_kb(IDirectInputDevice8W* d, DWORD n, LPVOID p) { return state_read(o_state_kb, d, n, p); }
static HRESULT STDMETHODCALLTYPE hk_state_ms(IDirectInputDevice8W* d, DWORD n, LPVOID p) { return state_read(o_state_ms, d, n, p); }
static HRESULT STDMETHODCALLTYPE hk_data_kb(IDirectInputDevice8W* d, DWORD sz, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    return data_read(o_data_kb, d, sz, p, n, f);
}
static HRESULT STDMETHODCALLTYPE hk_data_ms(IDirectInputDevice8W* d, DWORD sz, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    return data_read(o_data_ms, d, sz, p, n, f);
}

static bool hook_slot(void* target, void* hook, void** orig) {
    MH_STATUS st = MH_CreateHook(target, hook, orig);
    if (st == MH_ERROR_ALREADY_CREATED) return true;  // the same function as the keyboard's: hooked already
    return st == MH_OK && MH_EnableHook(target) == MH_OK;
}

static void hook_device(IDirectInput8W* di, REFGUID guid, const char* what, void* hs, void** os, void* hd, void** od) {
    IDirectInputDevice8W* dev = nullptr;
    if (FAILED(di->CreateDevice(guid, &dev, nullptr)) || !dev) {
        logf("kbm: CreateDevice(%s) failed", what);
        return;
    }
    void** vt = *(void***)dev;
    bool ok = hook_slot(vt[9], hs, os);
    ok = hook_slot(vt[10], hd, od) && ok;
    logf("kbm: %s hooks %s", what, ok ? "in place" : "FAILED");
    dev->Release();
}

void kbm_init() {
    HMODULE m = GetModuleHandleW(L"dinput8.dll");
    if (!m) m = LoadLibraryW(L"dinput8.dll");
    typedef HRESULT(WINAPI * CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    CreateFn create = m ? (CreateFn)GetProcAddress(m, "DirectInput8Create") : nullptr;
    IDirectInput8W* di = nullptr;
    if (!create || FAILED(create(GetModuleHandleW(nullptr), 0x0800, IID_IDirectInput8W, (LPVOID*)&di, nullptr)) || !di) {
        logf("kbm: DirectInput not available: the game's keyboard is not blocked");
        return;
    }
    hook_device(di, GUID_SysKeyboard, "keyboard", (void*)hk_state_kb, (void**)&o_state_kb, (void*)hk_data_kb, (void**)&o_data_kb);
    hook_device(di, GUID_SysMouse, "mouse", (void*)hk_state_ms, (void**)&o_state_ms, (void*)hk_data_ms, (void**)&o_data_ms);
    di->Release();
}

// Movement keys go by where they sit on the keyboard, not by their letter: WASD on QWERTY is
// ZQSD on AZERTY. key_at turns a key position (scan code) into the key's code in the current layout.
UINT key_at(UINT sc) {
    UINT vk = MapVirtualKeyW(sc, MAPVK_VSC_TO_VK);
    return vk ? vk : sc;
}
char key_letter(UINT sc) {
    UINT ch = MapVirtualKeyW(key_at(sc), MAPVK_VK_TO_CHAR) & 0x7FFF;
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    return (ch > 32 && ch < 127) ? (char)ch : '?';
}

static bool game_in_front() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}
static bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool kbm_last_used() { return g_kbm_last; }
void kbm_pad_used() { g_kbm_last = false; }

// Adds the keyboard and mouse to `pad` (already holding the real pad, if any). `prev_buttons`
// is what it held last frame, to tell new presses.
void kbm_poll(Pad& pad, WORD prev_buttons, float dt) {
    static bool had_cur;
    static POINT base;  // where our SetCursorPos left the cursor
    static bool tab_prev, reset_prev, panel_prev;
    bool front = game_in_front();
    if (front && ui_panel_open() && down(VK_DELETE)) {
        pad.undo = true;
        g_kbm_last = true;
    }
    if (!g_photo_mode && front) {  // the game runs: H, and the panel's own keys while it's open
        bool open = ui_panel_open();
        bool panel = down(key_at(SC_H)), tab = open && down(VK_TAB);
        WORD b = 0;
        if (open) {
            if (down(VK_LEFT)) b |= XINPUT_GAMEPAD_DPAD_LEFT;
            if (down(VK_RIGHT)) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
            if (down(VK_UP)) b |= XINPUT_GAMEPAD_DPAD_UP;
            if (down(VK_DOWN)) b |= XINPUT_GAMEPAD_DPAD_DOWN;
        }
        if (panel && !panel_prev) pad.panel = true;
        if (tab && !tab_prev) pad.tab = 1;
        pad.buttons |= b;
        pad.pressed |= b & ~prev_buttons;
        if (panel || tab || b) g_kbm_last = true;
        panel_prev = panel;
        tab_prev = tab;
    }
    if (!g_photo_mode || !front) {
        had_cur = false;
        InterlockedExchange(&g_dx, 0);
        InterlockedExchange(&g_dy, 0);
        InterlockedExchange(&g_wheel, 0);
        return;
    }

    WORD b = 0;
    float lx = 0, ly = 0;
    if (down(key_at(SC_D))) lx += 1;
    if (down(key_at(SC_A))) lx -= 1;
    if (down(key_at(SC_W))) ly += 1;
    if (down(key_at(SC_S))) ly -= 1;
    if (down(VK_LEFT)) b |= XINPUT_GAMEPAD_DPAD_LEFT;
    if (down(VK_RIGHT)) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
    if (down(VK_UP)) b |= XINPUT_GAMEPAD_DPAD_UP;
    if (down(VK_DOWN)) b |= XINPUT_GAMEPAD_DPAD_DOWN;
    if (shots_menu_open()) b = 0;  // it reads its own keys
    float rise = (down(key_at(SC_E)) ? 1.0f : 0) - (down(key_at(SC_Q)) ? 1.0f : 0);
    float fast = down(VK_SPACE) ? 1.0f : 0, slow = down(VK_CONTROL) ? 1.0f : 0;
    bool step = down(key_at(SC_N));
    bool tab = down(VK_TAB), reset = down(VK_BACK) || down(key_at(SC_R)), panel = down(key_at(SC_H));
    bool tab_new = tab && !tab_prev, reset_new = reset && !reset_prev, panel_new = panel && !panel_prev;
    tab_prev = tab;
    reset_prev = reset;
    panel_prev = panel;

    // Mouse: the game's DirectInput movement when it is coming through, else the cursor's
    // movement from the window's centre (the cursor is put back there each frame).
    float mx = 0, my = 0;
    LONG wheel = InterlockedExchange(&g_wheel, 0);
    LONG ddx = InterlockedExchange(&g_dx, 0), ddy = InterlockedExchange(&g_dy, 0);
    bool di_live = g_di_tick && (GetTickCount() - g_di_tick) < 1000;
    if (shots_playing()) {
        // The shot parks the cursor in the screen's corner (shots.cpp): measured from the centre
        // that would read as a hard pull each frame, and turned the free camera straight down.
        had_cur = false;
    } else if (di_live) {
        mx = (float)ddx;
        my = (float)ddy;
    } else {
        HWND w = GetForegroundWindow();
        RECT rc;
        POINT c;
        if (GetClientRect(w, &rc)) {
            POINT mid = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
            ClientToScreen(w, &mid);
            if (GetCursorPos(&c)) {
                if (had_cur) {
                    mx = (float)(c.x - base.x);
                    my = (float)(c.y - base.y);
                }
                SetCursorPos(mid.x, mid.y);
                had_cur = GetCursorPos(&base) != 0;  // (if something holds it elsewhere, that's no movement)
            }
        }
    }
    // A stick value is a turning rate; a mouse delta in pixels over dt is one. 1400 px/s is a full stick.
    const float PX_PER_SEC = 1400.0f;
    float rx = dt > 0 ? mx / (dt * PX_PER_SEC) : 0, ry = dt > 0 ? -my / (dt * PX_PER_SEC) : 0;
    if (rx > 4) rx = 4;
    if (rx < -4) rx = -4;
    if (ry > 4) ry = 4;
    if (ry < -4) ry = -4;

    bool used = b || lx || ly || rise || fast || slow || tab || reset || panel || step || rx || ry || wheel;
    if (!used) return;
    g_kbm_last = true;
    pad.buttons |= b;
    pad.pressed |= b & ~prev_buttons;
    if (lx) pad.lx = lx;
    if (ly) pad.ly = ly;
    if (rx) pad.rx = rx;
    if (ry) pad.ry = ry;
    if (rise) pad.rise = rise;
    if (fast) pad.fast = fast;
    if (slow) pad.slow = slow;
    if (step) pad.step = true;
    if (tab_new) pad.tab = 1;
    if (reset_new) pad.reset = true;
    if (panel_new) pad.panel = true;
    pad.wheel += wheel / 120.0f;
}

}  // namespace pm
