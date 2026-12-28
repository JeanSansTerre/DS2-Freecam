// The stick deadzone in the game (deadzone.h has the sums). Unlike the rest of the mod it doesn't
// need the app to be open: it goes by its settings file, which the app writes.
#include "common.h"
#include "deadzone.h"

namespace pm {

// All of it in one value, so the game's thread never sees half a change: on, dead, anti.
static volatile LONG g_setting;
static volatile LONG g_applied;  // the game has read a stick through it since it was turned on

static bool read_setting(Deadzone* d) {
    if (!data_dir()[0]) return false;
    wchar_t path[MAX_PATH];
    if (lstrlenW(data_dir()) > MAX_PATH - 16) return false;
    lstrcpyW(path, data_dir());
    lstrcatW(path, L"deadzone.txt");
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char text[128];
    DWORD got = 0;
    const bool ok = ReadFile(h, text, sizeof text - 1, &got, nullptr);
    CloseHandle(h);
    text[ok ? got : 0] = 0;
    return deadzone_parse(text, d);
}

void deadzone_poll() {
    Deadzone d;
    if (read_setting(&d)) {
        const LONG now = d.on ? 1 << 16 | d.dead << 8 | d.anti : 0;
        if (now != g_setting) {
            if (!now) InterlockedExchange(&g_applied, 0);
            InterlockedExchange(&g_setting, now);
            if (now) logf("deadzone: on, %d%%, anti-deadzone %d%%", d.dead, d.anti);
            else logf("deadzone: off");
        }
    }
    if (g_setting) xinput_game_hook();

    static HANDLE signal;
    const bool working = g_setting && g_applied;
    if (working && !signal) {
        // Open to everyone, as the app's own mutex: only one of the two may run as administrator.
        SECURITY_DESCRIPTOR sd;
        InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
        SECURITY_ATTRIBUTES sa{sizeof sa, &sd, FALSE};
        signal = CreateMutexW(&sa, FALSE, DEADZONE_SIGNAL);
        logf("deadzone: the game's sticks go through it");
    } else if (!working && signal) {
        CloseHandle(signal);
        signal = nullptr;
    }
}

static void both_sticks(XINPUT_GAMEPAD* g, void (*f)(float&, float&, int), int percent) {
    auto one = [&](SHORT& sx, SHORT& sy) {
        auto clamp16 = [](float v) { return (SHORT)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); };
        float x = sx, y = sy;
        f(x, y, percent);
        sx = clamp16(x);
        sy = clamp16(y);
    };
    one(g->sThumbLX, g->sThumbLY);
    one(g->sThumbRX, g->sThumbRY);
}
LONG deadzone_before(XINPUT_GAMEPAD* g) {
    const LONG s = g_setting;
    if (s) both_sticks(g, deadzone_in, s >> 8 & 0xFF);
    return s;
}
void deadzone_after(XINPUT_GAMEPAD* g, LONG s) {
    if (!s) return;
    both_sticks(g, deadzone_out, s & 0xFF);
    if (!g_applied) InterlockedExchange(&g_applied, 1);
}

}  // namespace pm
