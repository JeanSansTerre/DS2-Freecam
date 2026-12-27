// The sums behind walking on the spot (spot.cpp), apart so tests/spotmath_test.cpp can check them.
#pragma once
#include "cammath.h"

namespace pm {

// Where the character is kept during a shot: the level place it had when the shot started. The
// height stays the game's, so it goes on standing on the ground.
struct SpotAnchor {
    float x = 0, z = 0;
    bool set = false;
    int moved = 0;     // times the place changed under us
    float widest = 0;  // metres: the most that was undone in a frame
    // `now`: where the character is; `next`: where the game is about to put it, corrected here.
    // Further off than any step or push, it was sent there (a warp, a lift): that's the new place.
    void hold(Vec3 now, Vec3& next) {
        if (!set) {
            x = now.x;
            z = now.z;
            set = true;
        }
        float d = len(Vec3{next.x - x, 0, next.z - z});
        if (!(d < 1.0f)) {
            x = next.x;
            z = next.z;
            moved++;
            return;
        }
        if (d > widest) widest = d;
        next.x = x;
        next.z = z;
    }
};

// The direction to walk in: level, straight ahead of the character, as long as the pace (0..1).
// False: it's facing straight up or down, or the game's numbers aren't there yet.
inline bool spot_direction(Vec3 facing, float pace, Vec3* out) {
    Vec3 f{facing.x, 0, facing.z};
    float l = len(f);
    if (!(l > 0.1f) || !(l < 10.0f)) return false;
    *out = f * (pace / l);
    return true;
}

}  // namespace pm
