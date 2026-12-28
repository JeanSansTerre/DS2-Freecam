// Native checks of the stick deadzone (src/deadzone.h).
#include "deadzone.h"
using namespace pm;
static int fails;
static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
static void both(float& x, float& y, int dead, int anti) {
    deadzone_in(x, y, dead);
    deadzone_out(x, y, anti);
}
int main() {
    const float mx = 32767;
    float x = 0, y = 0;
    both(x, y, 25, 36);
    check(x == 0 && y == 0, "a stick at rest stays at rest");
    x = 5000; y = -5000;  // 21.6%
    both(x, y, 25, 36);
    check(x == 0 && y == 0, "drift inside the deadzone is dropped");
    x = 0.26f * mx; y = 0;
    both(x, y, 25, 36);
    check(x > 0.36f * mx && x < 0.38f * mx && y == 0, "just past it, the stick starts past the game's own deadzone");
    x = -mx; y = 0;
    both(x, y, 25, 36);
    check(fabsf(x + mx) < 2 && y == 0, "full tilt stays full tilt");
    x = 0.8f * mx; y = -0.8f * mx;  // further out than a circle
    both(x, y, 25, 36);
    check(x <= mx && y >= -mx && x == -y, "diagonals stay diagonal and in range");
    // What Durazno's own formula gives for a push of (12000, 20000) at 25.2% / 36.1%.
    {
        const float d = 0.252f * mx, a = 0.361f * mx, l = sqrtf(12000.f * 12000 + 20000.f * 20000);
        const float k = (l - d) * (mx / (mx - d)) / l;
        const float wx = 12000 * k * (mx - a) / mx + a, wy = 20000 * k * (mx - a) / mx + a;
        x = 12000; y = 20000;
        both(x, y, 25, 36);
        check(fabsf(x - wx) < 120 && fabsf(y - wy) < 120, "as Durazno does it");
    }
    x = 1234; y = -4321;
    both(x, y, 0, 0);
    check(fabsf(x - 1234) < 1 && fabsf(y + 4321) < 1, "0 and 0 change nothing");

    Deadzone d, r;
    char t[128];
    d.on = true; d.dead = 22; d.anti = 40;
    deadzone_format(d, t, sizeof t);
    check(deadzone_parse(t, &r) && r.on && r.dead == 22 && r.anti == 40, "the settings come back as saved");
    check(!deadzone_parse("on=0\ndeadz", &r) && r.on && r.dead == 22, "half a file changes nothing");
    check(deadzone_parse("on=1\r\ndeadzone=500\r\nantideadzone=-3\r\n", &r) && r.dead == DEADZONE_MAX && r.anti == 0, "wild values are kept in range");
    if (!fails) printf("deadzone ok\n");
    return fails;
}
