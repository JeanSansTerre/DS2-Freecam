// The stick deadzone for normal play: the sums and the settings file, without Windows headers, so
// the app (updater/), the DLL and tests/deadzone_test.cpp share them.
//
// It does what the Durazno mod does with "LinearADZ" on. The game ignores each stick axis up to a
// large deadzone of its own. So the stick's small movements are dropped here first (Deadzone, round),
// and whatever is left starts just past the game's own deadzone (Anti-deadzone, on each axis).
#pragma once
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace pm {

struct Deadzone {
    bool on = false;
    int dead = 25, anti = 36;  // percent of the stick's reach
};
const int DEADZONE_MAX = 60;  // for both

inline int deadzone_clamp(int v) { return v < 0 ? 0 : v > DEADZONE_MAX ? DEADZONE_MAX : v; }

// A dead stick inside `dead` percent; from there on up to the full reach. Values in XInput units.
inline void deadzone_in(float& x, float& y, int dead) {
    const float mx = 32767.0f, d = mx * dead / 100.0f, l = sqrtf(x * x + y * y);
    if (dead <= 0) return;
    if (l <= d) { x = y = 0; return; }
    const float k = (l - d) * (mx / (mx - d)) / l;
    x *= k;
    y *= k;
}
// Each axis that isn't at rest starts at `anti` percent.
inline void deadzone_out(float& x, float& y, int anti) {
    const float mx = 32767.0f, a = mx * anti / 100.0f;
    auto one = [&](float c) {
        const float v = fabsf(c);
        if (v < 1) return 0.0f;
        float o = a + v * (mx - a) / mx;
        if (o > mx) o = mx;
        return c < 0 ? -o : o;
    };
    x = one(x);
    y = one(y);
}

// deadzone.txt, beside the mod's other settings. The app writes it, the DLL reads it.
inline int deadzone_format(const Deadzone& d, char* out, size_t n) {
    return snprintf(out, n, "on=%d\ndeadzone=%d\nantideadzone=%d\n", d.on ? 1 : 0, d.dead, d.anti);
}
// False: not a whole file of ours, *out is left as it was.
inline bool deadzone_parse(const char* text, Deadzone* out) {
    int on, dead, anti;
    if (sscanf(text, "on=%d deadzone=%d antideadzone=%d", &on, &dead, &anti) != 3) return false;
    out->on = on != 0;
    out->dead = deadzone_clamp(dead);
    out->anti = deadzone_clamp(anti);
    return true;
}

// Held by the DLL while the deadzone is really being applied to what the game reads; the app shows it.
#define DEADZONE_SIGNAL L"Local\\DS2FreecamDeadzoneOn"

}  // namespace pm
