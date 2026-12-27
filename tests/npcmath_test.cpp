// The walking direction, the leash and the fall watch of npc.cpp.
#include "npcmath.h"
#include <cstdio>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static bool near(float a, float b) { return fabsf(a - b) < 1e-4f; }

int main() {
    using namespace pm;
    Vec3 v = npc_walk(0, 0, 1);  // yaw 0 looks along +Z
    CHECK(near(v.x, 0) && near(v.y, 0) && near(v.z, 1));
    v = npc_walk(0, 1, 0);
    CHECK(near(v.x, 1) && near(v.z, 0));
    v = npc_walk(1.5707963f, 0, 0.5f);  // half pushed, looking along +X
    CHECK(near(v.x, 0.5f) && near(v.z, 0));
    CHECK(near(len(npc_walk(0.7f, 1, 1)), 1));  // diagonals aren't faster

    bool held;
    Vec3 home{10, 0, 10};
    v = npc_leash({1, 0, 0}, {50, 5, 10}, home, 80, &held);
    CHECK(!held && near(v.x, 1));
    v = npc_leash({1, 0, 0}, {91, 5, 10}, home, 80, &held);
    CHECK(held && near(v.x, 0));
    v = npc_leash({-1, 0, 0}, {91, 5, 10}, home, 80, &held);
    CHECK(!held && near(v.x, -1));

    const float dt = 1 / 60.0f;
    FallWatch w;
    Vec3 p{0, 0, 0};
    w.reset(p);
    bool fell = false;
    for (int i = 0; i < 300; i++) {  // 5 s down a steep stair, at a run
        p.x += 5 * dt; p.y -= 3.5f * dt;
        fell |= w.frame(p, dt);
    }
    CHECK(!fell && near(w.safe.y, p.y));
    Vec3 edge = p;
    float vy = 0, t = 0;
    while (t < 5 && !fell) {  // then off a cliff
        vy -= 9.8f * dt; p.y += vy * dt; t += dt;
        fell = w.frame(p, dt);
    }
    CHECK(fell && t < 1.5f);
    CHECK(edge.y - w.safe.y < 1.2f);  // back to about the edge
    w.reset(edge);
    CHECK(!w.frame(edge, dt));

    printf(fails ? "npcmath: %d FAILED\n" : "npcmath: ok\n", fails);
    return fails != 0;
}
