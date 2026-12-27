// The pad as photo mode reads it: straight from the system XInput, once per frame on
// the render thread, whatever the game itself is shown.
#include "common.h"
#include <math.h>

namespace pm {

volatile bool g_photo_mode = false;
static Pad g_pad;
static WORD g_real_buttons;  // the real pad only, for its own chord

static float stick(SHORT v, SHORT other, float dead) {
    // Radial-ish dead zone per axis, rescaled so the edge of the dead zone is 0.
    float f = v / 32767.0f;
    if (f < -1) f = -1;
    float a = fabsf(f);
    (void)other;
    if (a < dead) return 0;
    return (f > 0 ? 1 : -1) * (a - dead) / (1 - dead);
}

const Pad& pad_poll() {
    static float last_t;
    static LARGE_INTEGER freq, prev_t;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = prev_t.QuadPart ? float(now.QuadPart - prev_t.QuadPart) / float(freq.QuadPart) : 1 / 60.0f;
    prev_t = now;
    if (dt <= 0 || dt > 0.25f) dt = 1 / 60.0f;
    (void)last_t;

    XINPUT_STATE st = {};
    DWORD user = 0;
    bool ok = false;
    for (; user < 4; user++)
        if (real_get_state(user, &st) == ERROR_SUCCESS) { ok = true; break; }
    WORD prev = g_pad.buttons;
    WORD prev_real = g_real_buttons;
    g_pad = Pad{};
    g_real_buttons = 0;
    if (ok) {
        const XINPUT_GAMEPAD& g = st.Gamepad;
        g_pad.connected = true;
        g_pad.buttons = g.wButtons;
        g_real_buttons = g.wButtons;
        g_pad.pressed = g.wButtons & ~prev;
        g_pad.lx = stick(g.sThumbLX, g.sThumbLY, 0.24f);
        g_pad.ly = stick(g.sThumbLY, g.sThumbLX, 0.24f);
        g_pad.rx = stick(g.sThumbRX, g.sThumbRY, 0.26f);
        g_pad.ry = stick(g.sThumbRY, g.sThumbRX, 0.26f);
        g_pad.lt = g.bLeftTrigger > 30 ? (g.bLeftTrigger - 30) / 225.0f : 0;
        g_pad.rt = g.bRightTrigger > 30 ? (g.bRightTrigger - 30) / 225.0f : 0;
        g_pad.rise = g_pad.rt - g_pad.lt;
        g_pad.fast = (g.wButtons & XINPUT_GAMEPAD_B) ? 1.0f : 0.0f;
        g_pad.tab = ((g_pad.pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : 0) -
                    ((g_pad.pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) ? 1 : 0);
        const WORD held = g.wButtons, fresh = held & ~prev_real;
        const bool l3 = (held & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
        // The settings panel: L3+A, in either order, in every camera mode.
        const WORD l3_a = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_A;
        g_pad.panel = (held & l3_a) == l3_a && (fresh & l3_a);
        // Hide or show the character: LB while L3 is held. Not L3 while LB is held: that's a jump with the
        // shield up.
        g_pad.hide = l3 && (fresh & XINPUT_GAMEPAD_LEFT_SHOULDER);
        if (l3) g_pad.tab = 0;
        g_pad.step = !l3 && (held & XINPUT_GAMEPAD_Y);  // (L3+Y is DebugManager's)
        g_pad.undo = !l3 && (held & XINPUT_GAMEPAD_X);  // (ui.cpp: only while the settings are open)
        g_pad.reset = !l3 && (g_pad.pressed & XINPUT_GAMEPAD_A);
        if (g.wButtons || g_pad.lx || g_pad.ly || g_pad.rx || g_pad.ry || g_pad.lt || g_pad.rt) kbm_pad_used();

        // L3+R3, in either order: the next camera mode (freecam.cpp). The sticks are ignored during
        // it and L3+A, so clicking them doesn't nudge the picture.
        const WORD l3_r3 = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
        if ((held & l3_r3) == l3_r3 || (held & l3_a) == l3_a) g_pad.lx = g_pad.ly = g_pad.rx = g_pad.ry = 0;
        if ((held & l3_r3) == l3_r3 && (fresh & l3_r3)) {
            logf("input: L3+R3 pressed");
            freecam_cycle();
        }
    }
    kbm_poll(g_pad, prev, dt);  // keyboard and mouse: the same actions
    return g_pad;
}

}  // namespace pm
