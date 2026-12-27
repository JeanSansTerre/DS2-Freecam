// Travelling-shot maths, without Windows headers, so tests/shotmath_test.cpp can check it
// natively. A shot flies the camera from key A to key B in a straight line at a set speed.
#pragma once
#include "cammath.h"

namespace pm {

struct Key {
    Vec3 pos{};
    float yaw = 0, pitch = 0, roll = 0;  // radians, as in CamState
    float fov = 0.7679f;                 // vertical, radians
};

// How the view turns during a shot.
enum Pan { PAN_AUTO, PAN_FREE, PAN_HOLD, PAN_COUNT };
inline const char* pan_name(int p) {
    static const char* const names[PAN_COUNT] = {"A to B", "Right stick", "Keep A's view"};
    return p >= 0 && p < PAN_COUNT ? names[p] : "?";
}

const float PI_F = 3.14159265f;
inline float wrap_pi(float a) {
    while (a > PI_F) a -= 2 * PI_F;
    while (a < -PI_F) a += 2 * PI_F;
    return a;
}
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
// Slow start and end (smoothstep), or none.
inline float shot_ease(float t, bool ease) {
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    return ease ? t * t * (3 - 2 * t) : t;
}

// Seconds from A to B at `speed` m/s. A shot that barely moves (a pan on the spot) still
// gets time to turn: 30 degrees a second at speed 1, scaled with the speed.
inline float shot_duration(const Key& a, const Key& b, float speed) {
    if (speed < 0.01f) speed = 0.01f;
    float d = len(b.pos - a.pos) / speed;
    float turn_deg = (fabsf(wrap_pi(b.yaw - a.yaw)) + fabsf(b.pitch - a.pitch)) * 57.2958f;
    float t = turn_deg / (30.0f * speed);
    float r = d > t ? d : t;
    return r < 0.25f ? 0.25f : r;
}

// The camera at fraction t (0..1) of the way. pan_yaw / pan_pitch: the right stick's
// turning so far, added to the view (used with PAN_FREE).
inline Key shot_eval(const Key& a, const Key& b, float t, bool ease, int pan, float pan_yaw, float pan_pitch) {
    float e = shot_ease(t, ease);
    Key k;
    k.pos = a.pos + (b.pos - a.pos) * e;
    k.fov = lerpf(a.fov, b.fov, e);
    if (pan == PAN_AUTO) {
        k.yaw = wrap_pi(a.yaw + wrap_pi(b.yaw - a.yaw) * e);  // the short way round
        k.pitch = lerpf(a.pitch, b.pitch, e);
        k.roll = lerpf(a.roll, b.roll, e);
    } else {
        k.yaw = a.yaw;
        k.pitch = a.pitch;
        k.roll = a.roll;
    }
    if (pan == PAN_FREE) {
        k.yaw = wrap_pi(k.yaw + pan_yaw);
        k.pitch += pan_pitch;
        if (k.pitch > 1.55f) k.pitch = 1.55f;
        if (k.pitch < -1.55f) k.pitch = -1.55f;
    }
    return k;
}


// ---- Kinds of shot. Line: straight from A to B. Curve: from A to B bending sideways
// (bend: -1..1, the bulge as a fraction of the A-B distance; positive bends to the right of
// the A-to-B direction). Orbit me / Orbit B: circles a centre (the character, or point B),
// starting from A's distance and height, looking at the centre, `turn` radians round,
// to the right (dir 1) or left (dir -1).
enum ShotKind { KIND_LINE, KIND_CURVE, KIND_ORBIT_ME, KIND_ORBIT_B, KIND_COUNT };
inline const char* kind_name(int k) {
    static const char* const names[KIND_COUNT] = {"Straight A to B", "Curve A to B", "Orbit me", "Orbit point B"};
    return k >= 0 && k < KIND_COUNT ? names[k] : "?";
}
struct Path {
    int kind = KIND_LINE;
    float bend = 0.3f;      // Curve: sideways, -1..1 (positive: right)
    float rise = 0;         // Curve: up or down, -1..1 (positive: up), the same scale
    float turn = 2 * PI_F;  // Orbits: radians round
    int dir = 1;            // Orbits: 1 right, -1 left
};

inline Vec3 curve_ctrl(Vec3 a, Vec3 b, float bend, float rise = 0) {
    Vec3 d = b - a;
    Vec3 side = norm(Vec3{d.z, 0, -d.x});  // horizontal, to the right of A-to-B
    // A quadratic's peak is half its control's offset. Rise is straight up, scaled by the same distance.
    return a + d * 0.5f + side * (2 * bend * len(d)) + Vec3{0, 2 * rise * len(d), 0};
}
inline Vec3 curve_at(Vec3 a, Vec3 c, Vec3 b, float t) {
    float u = 1 - t;
    return a * (u * u) + c * (2 * u * t) + b * (t * t);
}
inline float curve_length(Vec3 a, Vec3 b, float bend, float rise = 0) {
    Vec3 c = curve_ctrl(a, b, bend, rise), prev = a;
    float l = 0;
    for (int i = 1; i <= 32; i++) {
        Vec3 p = curve_at(a, c, b, i / 32.0f);
        l += len(p - prev);
        prev = p;
    }
    return l;
}

// Looking from `from` at `at`.
inline void look_at(Vec3 from, Vec3 at, float& yaw, float& pitch) {
    Vec3 d = at - from;
    float h = sqrtf(d.x * d.x + d.z * d.z);
    yaw = atan2f(d.x, d.z);
    pitch = atan2f(d.y, h);
}

// Orbit radius (horizontal) of a start point around a centre.
inline float orbit_radius(Vec3 start, Vec3 centre) {
    float dx = start.x - centre.x, dz = start.z - centre.z;
    return sqrtf(dx * dx + dz * dz);
}

// Seconds for the whole path at `speed` m/s (orbits: along the circle).
inline float path_duration(const Path& p, const Key& a, const Key& b, Vec3 centre, float speed) {
    if (speed < 0.01f) speed = 0.01f;
    float d;
    if (p.kind == KIND_CURVE) d = curve_length(a.pos, b.pos, p.bend, p.rise) / speed;
    else if (p.kind == KIND_ORBIT_ME || p.kind == KIND_ORBIT_B) {
        float r = orbit_radius(a.pos, centre);
        if (r < 0.5f) r = 0.5f;
        d = p.turn * r / speed;
    } else return shot_duration(a, b, speed);
    return d < 0.25f ? 0.25f : d;
}

// The camera at fraction t of a path. `centre`: the orbit's centre now (the character's
// chest for Orbit me, B for Orbit point B); `start`: where an orbit begins (A, or for Orbit me
// A's place relative to the character, put back around the character's position now).
inline Key path_eval(const Path& p, const Key& a, const Key& b, Vec3 start, Vec3 centre, float t, bool ease, int pan,
                     float pan_yaw, float pan_pitch) {
    if (p.kind == KIND_LINE) return shot_eval(a, b, t, ease, pan, pan_yaw, pan_pitch);
    float e = shot_ease(t, ease);
    Key k;
    if (p.kind == KIND_CURVE) {
        k = shot_eval(a, b, t, ease, pan, pan_yaw, pan_pitch);  // the view as for a line
        k.pos = curve_at(a.pos, curve_ctrl(a.pos, b.pos, p.bend, p.rise), b.pos, e);
        return k;
    }
    float r = orbit_radius(start, centre);
    float h = start.y - centre.y;
    float th0 = atan2f(start.x - centre.x, start.z - centre.z);
    float th = th0 - p.dir * p.turn * e;  // dir 1: the camera moves to its right
    k.pos = {centre.x + sinf(th) * r, centre.y + h, centre.z + cosf(th) * r};
    k.fov = a.fov;
    look_at(k.pos, centre, k.yaw, k.pitch);
    if (pan == PAN_FREE) {
        k.yaw = wrap_pi(k.yaw + pan_yaw);
        k.pitch += pan_pitch;
        if (k.pitch > 1.55f) k.pitch = 1.55f;
        if (k.pitch < -1.55f) k.pitch = -1.55f;
    }
    return k;
}


// ---- The left stick we send during a shot (steady walking). The game seems to take a deadzone off
// each axis on its own (in game, walking stuck to up, down, left and right as the turned stick
// swept past them: four stops per orbit). This pre-widens each axis so that, after a deadzone of
// `dz` taken off and the rest rescaled, the game reads the direction we meant. A stick inside the
// deadzone as a whole is left alone (idle). Values in XInput units (-32768..32767).
inline void stick_undeadzone(float& x, float& y, float dz) {
    const float mx = 32767.0f;
    if (x * x + y * y < dz * dz) return;
    auto one = [&](float c) {
        float a = c < 0 ? -c : c;
        if (a < 1.0f) return 0.0f;
        float o = dz + a * (mx - dz) / mx;
        return c < 0 ? -o : o;
    };
    x = one(x);
    y = one(y);
}
// What a game with that per-axis deadzone reads (for the tests).
inline float stick_axis_read(float c, float dz) {
    const float mx = 32767.0f;
    float a = c < 0 ? -c : c;
    if (a <= dz) return 0;
    float o = (a - dz) / (mx - dz);
    if (o > 1) o = 1;
    return c < 0 ? -o : o;
}


// ---- A saved shot replayed around the character: everything turned about the vertical by `d`
// (the change in the character's facing) about the old anchor, then moved to the new one.
inline Vec3 turn_y(Vec3 v, float d) {
    float c = cosf(d), s = sinf(d);
    return {v.x * c + v.z * s, v.y, v.z * c - v.x * s};  // a yaw of y becomes y + d
}
inline Key key_moved(Key k, Vec3 from, Vec3 to, float d) {
    k.pos = to + turn_y(k.pos - from, d);
    k.yaw = wrap_pi(k.yaw + d);
    return k;
}

}  // namespace pm
