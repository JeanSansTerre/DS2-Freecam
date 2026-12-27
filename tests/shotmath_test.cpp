// Native checks of the travelling-shot maths (src/shotmath.h).
#include "shotmath.h"
#include <stdio.h>
#include <stdlib.h>
using namespace pm;
static int fails;
static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
static bool near_(float a, float b, float e = 1e-4f) { return fabsf(a - b) < e; }
int main() {
    Key a, b;
    a.pos = {0, 0, 0}; b.pos = {10, 0, 0};
    a.yaw = 3.0f; b.yaw = -3.0f;  // 0.28 rad apart the short way, across +-pi
    check(near_(shot_duration(a, b, 2.0f), 5.0f), "10 m at 2 m/s is 5 s");
    Key m = shot_eval(a, b, 0.5f, false, PAN_AUTO, 0, 0);
    check(near_(m.pos.x, 5), "halfway position");
    check(fabsf(fabsf(m.yaw) - PI_F) < 0.01f, "yaw turns the short way round");
    Key e0 = shot_eval(a, b, 0, true, PAN_AUTO, 0, 0), e1 = shot_eval(a, b, 1, true, PAN_AUTO, 0, 0);
    check(near_(e0.pos.x, 0) && near_(e1.pos.x, 10), "ends are A and B");
    check(near_(shot_ease(0.5f, true), 0.5f) && shot_ease(0.1f, true) < 0.1f, "ease starts slow");
    Key h = shot_eval(a, b, 0.7f, false, PAN_HOLD, 1, 1);
    check(near_(h.yaw, a.yaw), "hold keeps A's view");
    Key f = shot_eval(a, b, 0.7f, false, PAN_FREE, 0.1f, 5);
    check(near_(f.pitch, 1.55f), "free pan pitch is clamped");
    Key c = a; c.yaw = a.yaw + 0.5236f;  // turn 30 degrees on the spot
    check(near_(shot_duration(a, c, 1.0f), 1.0f, 0.01f), "a pan on the spot gets time to turn");
    // Curve: ends at A and B; halfway it bulges by bend x distance to the right of A-to-B.
    {
        Key ca, cb;
        ca.pos = {0, 0, 0}; cb.pos = {0, 0, 10};  // heading +Z: right is +X
        Path cp; cp.kind = KIND_CURVE; cp.bend = 0.3f;
        Key m0 = path_eval(cp, ca, cb, ca.pos, {}, 0, false, PAN_AUTO, 0, 0);
        Key m1 = path_eval(cp, ca, cb, ca.pos, {}, 1, false, PAN_AUTO, 0, 0);
        Key mh = path_eval(cp, ca, cb, ca.pos, {}, 0.5f, false, PAN_AUTO, 0, 0);
        check(near_(m0.pos.z, 0) && near_(m1.pos.z, 10), "curve ends at A and B");
        check(near_(mh.pos.x, 3, 1e-3f) && near_(mh.pos.z, 5, 1e-3f), "curve bulges 30% to the right halfway");
        check(curve_length(ca.pos, cb.pos, 0.3f) > 10.5f, "curve is longer than the line");
    }
    // Orbit: starts at A, keeps radius and height, looks at the centre, a full turn comes back.
    {
        Key oa; oa.pos = {0, 2, -5};
        Vec3 c{0, 1, 0};
        Path op; op.kind = KIND_ORBIT_B; op.turn = 2 * PI_F; op.dir = 1;
        Key o0 = path_eval(op, oa, oa, oa.pos, c, 0, false, PAN_AUTO, 0, 0);
        Key oq = path_eval(op, oa, oa, oa.pos, c, 0.25f, false, PAN_AUTO, 0, 0);
        Key o1 = path_eval(op, oa, oa, oa.pos, c, 1, false, PAN_AUTO, 0, 0);
        check(near_(o0.pos.x, 0, 1e-3f) && near_(o0.pos.z, -5, 1e-3f) && near_(o0.pos.y, 2), "orbit starts at A");
        check(near_(o1.pos.x, 0, 1e-3f) && near_(o1.pos.z, -5, 1e-3f), "a full orbit comes back to A");
        check(near_(orbit_radius(oq.pos, c), 5, 1e-3f) && near_(oq.pos.y, 2), "orbit keeps radius and height");
        Vec3 f = look_dir(oq.yaw, oq.pitch), to = norm(c - oq.pos);
        check(dot(f, to) > 0.999f, "orbit looks at the centre");
        // Facing +Z from -Z, the camera's right is +X: a quarter turn to the right ends at x=+5.
        check(near_(oq.pos.x, 5, 1e-3f), "orbit direction 1 moves to the camera's right");
        check(near_(path_duration(op, oa, oa, c, 1.0f), 2 * PI_F * 5, 1e-2f), "orbit time is arc length / speed");
    }
    // Curve up/down: halfway it is lifted by rise x distance, sideways untouched.
    {
        Key ca, cb;
        ca.pos = {0, 0, 0}; cb.pos = {0, 0, 10};
        Path cp; cp.kind = KIND_CURVE; cp.bend = 0; cp.rise = 0.2f;
        Key mh = path_eval(cp, ca, cb, ca.pos, {}, 0.5f, false, PAN_AUTO, 0, 0);
        Key m1 = path_eval(cp, ca, cb, ca.pos, {}, 1, false, PAN_AUTO, 0, 0);
        check(near_(mh.pos.y, 2, 1e-3f) && near_(mh.pos.x, 0, 1e-3f), "curve rises 20% halfway");
        check(near_(m1.pos.y, 0) && near_(m1.pos.z, 10), "rising curve still ends at B");
    }
    // Steady walking's stick: through a per-axis deadzone, every direction comes out as meant.
    {
        const float dz = 7849;
        float worst = 0;
        for (int i = 0; i < 360; i++) {
            float a = i * PI_F / 180;
            float x = sinf(a) * 32000, y = cosf(a) * 32000;
            stick_undeadzone(x, y, dz);
            float rx = stick_axis_read(x, dz), ry = stick_axis_read(y, dz);
            float got = atan2f(rx, ry), d = got - a;
            while (d > PI_F) d -= 2 * PI_F;
            while (d < -PI_F) d += 2 * PI_F;
            if (fabsf(d) > worst) worst = fabsf(d);
        }
        check(worst < 0.02f, "stick direction survives a per-axis deadzone");
        float ix = 3000, iy = 2000;
        stick_undeadzone(ix, iy, dz);
        check(ix == 3000 && iy == 2000, "an idle stick is left alone");
    }
    // A shot moved around the character: the same offset seen from the character, turned with it.
    {
        Key k; k.pos = {0, 1, 5}; k.yaw = 0;  // 5 m in front (+Z), looking further on
        Key m = key_moved(k, {0, 0, 0}, {10, 0, 10}, PI_F / 2);  // character now at 10,10 facing +X
        check(near_(m.pos.x, 15, 1e-3f) && near_(m.pos.z, 10, 1e-3f) && near_(m.pos.y, 1), "moved shot keeps its place relative to the character");
        Vec3 f = look_dir(m.yaw, 0);
        check(near_(f.x, 1, 1e-3f), "moved shot turns its view with the character");
    }
    if (!fails) printf("shotmath: all passed\n");
    return fails ? 1 : 0;
}
