// The stick deadzone in the game (deadzone.h has the sums). Unlike the rest of the mod it doesn't
// need the app to be open: it goes by its settings file, which the app writes.
#include "common.h"
#include "deadzone.h"

namespace pm {

// All of it in one value, so the game's thread never sees half a change: on, dead, anti.
static volatile LONG g_setting;
static volatile LONG g_applied;  // the game has read a stick through it since it was turned on

static bool read_setting(Deadzone* d) {
    char text[128];
    return read_data_file(L"deadzone.txt", text, sizeof text) && deadzone_parse(text, d);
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
    if (signal_app(&signal, DEADZONE_SIGNAL, g_setting && g_applied)) logf("deadzone: the game's sticks go through it");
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
