// The direction and the anchor of spot.cpp.
#include "spotmath.h"
#include <cstdio>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static bool near(float a, float b) { return fabsf(a - b) < 1e-4f; }

int main() {
    using namespace pm;
    Vec3 d;
    CHECK(spot_direction({0, 0, 1}, 1, &d) && near(d.x, 0) && near(d.y, 0) && near(d.z, 1));
    CHECK(spot_direction({0.6f, 0.5f, 0.8f}, 0.3f, &d) && near(d.y, 0) && near(len(d), 0.3f) && near(d.x / d.z, 0.75f));
    CHECK(!spot_direction({0, 1, 0}, 1, &d));
    CHECK(!spot_direction({NAN, 0, 1}, 1, &d));

    // Ten seconds of running at 5 m/s: every step is undone, and the height is the game's.
    SpotAnchor a;
    Vec3 pos{10, 2, -4};
    for (int i = 0; i < 600; i++) {
        Vec3 next = pos + Vec3{5 / 60.0f, 0.001f, 0};
        a.hold(pos, next);
        pos = next;
    }
    CHECK(near(pos.x, 10) && near(pos.z, -4) && fabsf(pos.y - 2.6f) < 0.01f);
    CHECK(a.moved == 0 && near(a.widest, 5 / 60.0f));

    // Pushed by an enemy between two updates: back to the same place.
    pos.x += 0.4f;
    Vec3 next = pos;
    a.hold(pos, next);
    CHECK(near(next.x, 10));

    // Sent somewhere else: that's the new place, not dragged back.
    pos = {60, 2, 5};
    next = pos;
    a.hold(pos, next);
    CHECK(near(next.x, 60) && near(next.z, 5) && a.moved == 1);
    next = {60.1f, 2, 5};
    a.hold(pos, next);
    CHECK(near(next.x, 60));

    if (!fails) printf("spotmath: ok\n");
    return fails != 0;
}
