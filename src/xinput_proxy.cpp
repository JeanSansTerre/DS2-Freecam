// xinput1_3.dll proxy. DarkSoulsII.exe imports XInputGetState (ordinal 2) and
// XInputSetState (ordinal 3) from xinput1_3.dll, so a DLL of that name in the game
// folder loads with the game (under Proton, add the launch option
// WINEDLLOVERRIDES="xinput1_3=n,b" %command%). Every call goes on to the system XInput;
// while photo mode is on the game gets a neutral pad.
#include "common.h"
#include "shots.h"
#include "MinHook.h"

namespace pm {

typedef DWORD(WINAPI* GetStateFn)(DWORD, XINPUT_STATE*);
typedef DWORD(WINAPI* SetStateFn)(DWORD, XINPUT_VIBRATION*);
typedef DWORD(WINAPI* GetCapsFn)(DWORD, DWORD, XINPUT_CAPABILITIES*);
typedef void(WINAPI* EnableFn)(BOOL);
typedef DWORD(WINAPI* GetGuidsFn)(DWORD, GUID*, GUID*);
typedef DWORD(WINAPI* GetBatteryFn)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
typedef DWORD(WINAPI* GetKeystrokeFn)(DWORD, DWORD, PXINPUT_KEYSTROKE);

static HMODULE g_real;
static GetStateFn p_get_state, p_get_state_ex;
static SetStateFn p_set_state;
static GetCapsFn p_get_caps;
static EnableFn p_enable;
static GetGuidsFn p_get_guids;
static GetBatteryFn p_get_battery;
static GetKeystrokeFn p_get_keystroke;

static HMODULE load_system(const wchar_t* name) {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n > MAX_PATH - 32) return nullptr;
    path[n++] = L'\\';
    lstrcpyW(path + n, name);
    return LoadLibraryW(path);
}

// Tests in the game showed the game still getting the pad while ours was blanked, so it
// doesn't (only) read it through this proxy. The system XInput DLLs' GetState are hooked too,
// so any reader in the process sees the filtered pad; our own reads use the originals.
volatile LONG g_proxy_calls, g_sys_calls;
// A log from build-31: 0 calls came through either, though the pad works. Steam's overlay
// replaces the start of every XInputGetState, ours included, and answers itself. So the game's own
// import is pointed at hk_game_read, which filters whatever comes back.
volatile LONG g_game_reads;
static GetStateFn o_game_read;
static thread_local bool g_in_game_read;  // the inner functions leave the filtering to it
static void filter(DWORD user, XINPUT_STATE* st);
static GetStateFn o_sys14, o_sys14ex, o_sys910;
static DWORD WINAPI hk_sys14(DWORD u, XINPUT_STATE* st) {
    InterlockedIncrement(&g_sys_calls);
    DWORD r = o_sys14(u, st);
    if (r == ERROR_SUCCESS && st && !g_in_game_read) filter(u, st);
    return r;
}
static DWORD WINAPI hk_sys14ex(DWORD u, XINPUT_STATE* st) {
    InterlockedIncrement(&g_sys_calls);
    DWORD r = o_sys14ex(u, st);
    if (r == ERROR_SUCCESS && st && !g_in_game_read) filter(u, st);
    return r;
}
static DWORD WINAPI hk_sys910(DWORD u, XINPUT_STATE* st) {
    InterlockedIncrement(&g_sys_calls);
    DWORD r = o_sys910(u, st);
    if (r == ERROR_SUCCESS && st && !g_in_game_read) filter(u, st);
    return r;
}
static HMODULE load_system(const wchar_t* name);
static void hook_one(HMODULE m, LPCSTR fn, void* hk, GetStateFn* orig, const char* what) {
    void* t = m ? (void*)GetProcAddress(m, fn) : nullptr;
    if (!t) return;
    bool ok = MH_CreateHook(t, hk, (void**)orig) == MH_OK && MH_EnableHook(t) == MH_OK;
    logf("xinput: system %s hook %s", what, ok ? "in place" : "FAILED");
}
static void hook_system_xinput() {
    HMODULE x14 = load_system(L"xinput1_4.dll");
    HMODULE x910 = load_system(L"xinput9_1_0.dll");
    hook_one(x14, "XInputGetState", (void*)hk_sys14, &o_sys14, "xinput1_4 GetState");
    hook_one(x14, (LPCSTR)100, (void*)hk_sys14ex, &o_sys14ex, "xinput1_4 GetStateEx");
    hook_one(x910, "XInputGetState", (void*)hk_sys910, &o_sys910, "xinput9_1_0 GetState");
    // Our own reads (and the proxy's) go to the originals, unfiltered.
    if (g_real == x14 && o_sys14) {
        p_get_state = o_sys14;
        if (o_sys14ex) p_get_state_ex = o_sys14ex;
    } else if (g_real == x910 && o_sys910) {
        p_get_state = o_sys910;
    }
}

bool xinput_init() {
    if (g_real) return true;
    // xinput1_4 first: same API, and no clash with this DLL's own module name.
    const wchar_t* names[] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
    for (auto* n : names) {
        HMODULE h = load_system(n);
        if (h && h != GetModuleHandleW(L"xinput1_3.dll")) {
            g_real = h;
            logf("xinput: using system %ls", n);
            break;
        }
    }
    if (!g_real) {
        logf("xinput: no system XInput found");
        return false;
    }
    p_get_state = (GetStateFn)GetProcAddress(g_real, "XInputGetState");
    p_get_state_ex = (GetStateFn)GetProcAddress(g_real, (LPCSTR)100);
    p_set_state = (SetStateFn)GetProcAddress(g_real, "XInputSetState");
    p_get_caps = (GetCapsFn)GetProcAddress(g_real, "XInputGetCapabilities");
    p_enable = (EnableFn)GetProcAddress(g_real, "XInputEnable");
    p_get_guids = (GetGuidsFn)GetProcAddress(g_real, "XInputGetDSoundAudioDeviceGuids");
    p_get_battery = (GetBatteryFn)GetProcAddress(g_real, "XInputGetBatteryInformation");
    p_get_keystroke = (GetKeystrokeFn)GetProcAddress(g_real, "XInputGetKeystroke");
    return p_get_state != nullptr;
}

static void filter(DWORD user, XINPUT_STATE* st);
static DWORD WINAPI hk_game_read(DWORD user, XINPUT_STATE* st) {
    InterlockedIncrement(&g_game_reads);
    g_in_game_read = true;
    DWORD r = o_game_read(user, st);
    g_in_game_read = false;
    if (r == ERROR_SUCCESS && st) filter(user, st);
    return r;
}

// The game imports XInputGetState by ordinal (2) from xinput1_3.dll.
static void hook_game_import() {
    uint8_t* b = (uint8_t*)game_base();
    auto* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress) {
        for (auto* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + dir.VirtualAddress); d->Name; d++) {
            if (lstrcmpiA((const char*)(b + d->Name), "xinput1_3.dll") || !d->OriginalFirstThunk) continue;
            auto* name = (IMAGE_THUNK_DATA*)(b + d->OriginalFirstThunk);
            auto* slot = (IMAGE_THUNK_DATA*)(b + d->FirstThunk);
            for (; name->u1.AddressOfData; name++, slot++) {
                if (!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) || IMAGE_ORDINAL(name->u1.Ordinal) != 2) continue;
                DWORD old;
                if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) break;
                o_game_read = (GetStateFn)slot->u1.Function;
                InterlockedExchangePointer((void* volatile*)&slot->u1.Function, (void*)hk_game_read);
                VirtualProtect(slot, sizeof *slot, old, &old);
                logf("xinput: the game's own read hooked");
                return;
            }
        }
    }
    logf("xinput: the game's own read not found");
}

void xinput_hooks() {
    hook_system_xinput();
    hook_game_import();
}

DWORD real_get_state(DWORD user, XINPUT_STATE* st) {
    if (!p_get_state && !xinput_init()) return ERROR_DEVICE_NOT_CONNECTED;
    return p_get_state(user, st);
}

// What the game sees: nothing while our free camera is on or a menu of ours is open; otherwise
// the pad as it is, less our L3+R3, L3+A and L3+LB (LB pressed while L3 is held). A button that was ours stays hidden until it's let
// go (or closing the shot menu with B would dodge). L3+Y goes through: it's DebugManager's camera
// modes (its debug dash, L3+R3, is taken over). R3+D-pad is in shots.cpp.
static volatile DWORD g_pad_tick;
bool xinput_pad_live() {
    DWORD t = g_pad_tick;
    return t && GetTickCount() - t < 500;
}
static void filter(DWORD user, XINPUT_STATE* st) {
    if (!mod_on()) return;
    static volatile WORD hidden_by[XUSER_MAX_COUNT];  // per pad: an idle second pad mustn't clear it
    volatile WORD& hidden = hidden_by[user % XUSER_MAX_COUNT];
    const WORD b = st->Gamepad.wButtons;
    static volatile WORD last_by[XUSER_MAX_COUNT];
    const WORD fresh = b & ~last_by[user % XUSER_MAX_COUNT];
    last_by[user % XUSER_MAX_COUNT] = b;
    const bool ours = g_photo_mode || shots_menu_open() || ui_panel_open();
    WORD h = ours ? b : (WORD)(hidden & b);
    if ((b & XINPUT_GAMEPAD_LEFT_THUMB) && (b & XINPUT_GAMEPAD_A)) h |= XINPUT_GAMEPAD_A;
    if ((b & XINPUT_GAMEPAD_LEFT_THUMB) && (fresh & XINPUT_GAMEPAD_LEFT_SHOULDER)) h |= XINPUT_GAMEPAD_LEFT_SHOULDER;
    const WORD l3_r3 = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    if ((b & l3_r3) == l3_r3) {
        h |= l3_r3;
        shots_r3_used();  // no lock-on when R3 is let go
    }
    hidden = h;
    if (ours) {
        ZeroMemory(&st->Gamepad, sizeof st->Gamepad);
        return;
    }
    st->Gamepad.wButtons &= ~h;
    float m[4];
    g_pad_tick = GetTickCount() | 1;
    if (camera_stick_map(m)) {  // a shot plays: walking stays on the game's camera, not the shot's view
        float x = st->Gamepad.sThumbLX, y = st->Gamepad.sThumbLY;
        float kx, ky;
        bool keys = kbm_walk_vector(&kx, &ky);
        if (keys) {  // Steady, smooth keys: the movement keys as a full stick
            x = kx * 32767;
            y = ky * 32767;
        }
        auto clamp16 = [](float v) { return (SHORT)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); };
        st->Gamepad.sThumbLX = clamp16(m[0] * x + m[1] * y);
        st->Gamepad.sThumbLY = clamp16(m[2] * x + m[3] * y);
        // The walking log (smooth keys only): 5 times a second, what the game was sent and how often it read.
        static LONG reads, keyless;
        static DWORD last;
        reads++;
        if (!keys) keyless++;
        if (shots_walk_smooth_keys() && GetTickCount() - last > 200) {
            extern volatile LONG g_kb_reads;
            Vec3 p{};
            camera_player_pos(&p);
            logf("walking: pad %d (keys %d) stick %d %d, buttons %04X, %ld pad reads (%ld without the keys) / %ld keyboard reads, at %.2f %.2f",
                 (int)user, (int)keys, st->Gamepad.sThumbLX, st->Gamepad.sThumbLY, st->Gamepad.wButtons, reads, keyless,
                 InterlockedExchange(&g_kb_reads, 0), p.x, p.z);
            reads = keyless = 0;
            last = GetTickCount();
        }
    }
    shots_hide_from_game(user, &st->Gamepad.wButtons);  // X + D-pad, and the shot menu's buttons
    npc_hide_from_game(&st->Gamepad.wButtons);
}

}  // namespace pm

using namespace pm;

extern "C" {

DWORD WINAPI PM_XInputGetState(DWORD user, XINPUT_STATE* st) {
    InterlockedIncrement(&g_proxy_calls);
    DWORD r = real_get_state(user, st);
    if (r == ERROR_SUCCESS && st && !g_in_game_read) filter(user, st);
    return r;
}

DWORD WINAPI PM_XInputGetStateEx(DWORD user, XINPUT_STATE* st) {
    InterlockedIncrement(&g_proxy_calls);
    if (!p_get_state && !xinput_init()) return ERROR_DEVICE_NOT_CONNECTED;
    DWORD r = (p_get_state_ex ? p_get_state_ex : p_get_state)(user, st);
    if (r == ERROR_SUCCESS && st && !g_in_game_read) filter(user, st);
    return r;
}

DWORD WINAPI PM_XInputSetState(DWORD user, XINPUT_VIBRATION* v) {
    if (!p_set_state && !xinput_init()) return ERROR_DEVICE_NOT_CONNECTED;
    return p_set_state ? p_set_state(user, v) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI PM_XInputGetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES* c) {
    if (!p_get_caps && !xinput_init()) return ERROR_DEVICE_NOT_CONNECTED;
    return p_get_caps ? p_get_caps(user, flags, c) : ERROR_DEVICE_NOT_CONNECTED;
}

void WINAPI PM_XInputEnable(BOOL on) {
    if (!p_enable) xinput_init();
    if (p_enable) p_enable(on);
}

DWORD WINAPI PM_XInputGetDSoundAudioDeviceGuids(DWORD user, GUID* render, GUID* capture) {
    if (!p_get_guids) xinput_init();
    if (!p_get_guids) return ERROR_DEVICE_NOT_CONNECTED;
    return p_get_guids(user, render, capture);
}

DWORD WINAPI PM_XInputGetBatteryInformation(DWORD user, BYTE type, XINPUT_BATTERY_INFORMATION* b) {
    if (!p_get_battery) xinput_init();
    if (!p_get_battery) return ERROR_DEVICE_NOT_CONNECTED;
    return p_get_battery(user, type, b);
}

DWORD WINAPI PM_XInputGetKeystroke(DWORD user, DWORD reserved, PXINPUT_KEYSTROKE k) {
    if (!p_get_keystroke) xinput_init();
    if (!p_get_keystroke) return ERROR_DEVICE_NOT_CONNECTED;
    if (g_photo_mode || ui_panel_open()) return ERROR_EMPTY;
    return p_get_keystroke(user, reserved, k);
}

}  // extern "C"
