// The sums behind playing as an NPC (npc.cpp), apart so tests/npcmath_test.cpp can check them.
#pragma once
#include "cammath.h"

namespace pm {

// The left stick as a walking direction in the world, for a camera looking along yaw: a level
// vector, as long as the stick is pushed (1 at most).
inline Vec3 npc_walk(float yaw, float lx, float ly) {
    Vec3 v = look_dir(yaw, 0) * ly + yaw_right(yaw) * lx;
    float l = len(v);
    return l > 1 ? v * (1 / l) : v;
}

// The same, kept within `range` metres (level distance) of home: past it, only steps back towards
// home are left.
inline Vec3 npc_leash(Vec3 walk, Vec3 pos, Vec3 home, float range, bool* held = nullptr) {
    Vec3 out{pos.x - home.x, 0, pos.z - home.z};
    float d = len(out);
    bool away = d > range && walk.x * out.x + walk.z * out.z > 0;
    if (held) *held = away;
    return away ? Vec3{0, 0, 0} : walk;
}

// Notices a fall, and remembers the last place that wasn't one. Stairs and slopes go down slower
// than this, even at a run.
struct FallWatch {
    Vec3 safe{}, last{};
    float falling = 0;  // seconds
    bool started = false;
    void reset(Vec3 p) { safe = last = p; falling = 0; started = true; }
    // Each frame. True: falling for too long, go back to `safe`.
    bool frame(Vec3 p, float dt) {
        if (!started) reset(p);
        if (dt <= 0) return false;
        float vy = (p.y - last.y) / dt;
        last = p;
        if (vy > -4) {
            falling = 0;
            safe = p;
        } else if (vy < -7) {
            falling += dt;
        }
        return falling > 0.35f;
    }
};

}  // namespace pm
