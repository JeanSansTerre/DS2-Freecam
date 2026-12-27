// Copying an NPC's pose onto the player, without Windows headers, so tests/posecopy_test.cpp can
// check it natively. npcpose.cpp is the game side.
//
// The game's skeletons name their bones, with the same names for the player and for NPCs. A pose is
// one transform per bone, relative to its parent: rotation, position, scale. A bone's place in the
// model is parent * local (q = parent.q * q, p = parent.p + parent.q turns p).
//
// Recorded: for each bone the player also has, its rotation in the model, and how far it has moved
// from where the skeleton has it at rest. Played back: the player's bones get those rotations, and
// keep their own lengths; the hips and the spine's root also move as the NPC's do, scaled by how
// high the hips are. So a sitting NPC's pose sits, whatever the two heights are.
#pragma once
#include "posemath.h"
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>

namespace pm {

struct V3 { float x, y, z; };
inline V3 v3_add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 v3_sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 v3_mul(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float v3_len(V3 a) { return sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); }

inline Quat quat_conj(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline V3 quat_rot(Quat q, V3 v) {
    Quat r = quat_mul(quat_mul(q, {v.x, v.y, v.z, 0}), quat_conj(q));
    return {r.x, r.y, r.z};
}
inline float quat_dot(Quat a, Quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline float quat_angle(Quat a, Quat b) {
    float d = fabsf(quat_dot(a, b));
    return d >= 1 ? 0 : 2 * acosf(d);
}
inline Quat quat_lerp(Quat a, Quat b, float t) {  // the short way round
    float k = quat_dot(a, b) < 0 ? -t : t;
    return quat_norm({a.x * (1 - t) + b.x * k, a.y * (1 - t) + b.y * k, a.z * (1 - t) + b.z * k, a.w * (1 - t) + b.w * k});
}
inline V3 v3_lerp(V3 a, V3 b, float t) { return v3_add(v3_mul(a, 1 - t), v3_mul(b, t)); }

struct BoneX {  // rotation and position
    Quat q;
    V3 p;
};
inline BoneX bone_mul(const BoneX& parent, const BoneX& local) {
    return {quat_mul(parent.q, local.q), v3_add(parent.p, quat_rot(parent.q, local.p))};
}
inline BoneX bone_lerp(const BoneX& a, const BoneX& b, float t) { return {quat_lerp(a.q, b.q, t), v3_lerp(a.p, b.p, t)}; }

struct Skel {
    std::vector<std::string> names;
    std::vector<int> parent;   // -1: a root; otherwise an earlier bone
    std::vector<BoneX> rest;   // relative to the parent
    int n() const { return (int)names.size(); }
    int find(const std::string& name) const {
        for (int i = 0; i < n(); i++)
            if (names[i] == name) return i;
        return -1;
    }
    bool ok() const {
        if (names.empty() || parent.size() != names.size() || rest.size() != names.size()) return false;
        for (int i = 0; i < n(); i++)
            if (parent[i] >= i) return false;
        return true;
    }
    std::vector<BoneX> place(const std::vector<BoneX>& local) const {
        std::vector<BoneX> g(local.size());
        for (int i = 0; i < n(); i++) g[i] = parent[i] < 0 ? local[i] : bone_mul(g[parent[i]], local[i]);
        return g;
    }
    float hips() const {  // how far the hips are from the model's origin, at rest
        int i = find("Pelvis");
        return i < 0 ? 0 : v3_len(place(rest)[i].p);
    }
};

struct PoseClip {
    static constexpr float FPS = 30;
    int id = 0;             // the NPC's ChrParam id
    std::string name;       // as the Pose tab shows it
    float hips = 0;         // the NPC's Skel::hips
    std::vector<std::string> bones;
    std::vector<BoneX> x;   // frame by frame, a transform for each bone: q in the model, p moved from rest (model axes)
    int nb() const { return (int)bones.size(); }
    int frames() const { return bones.empty() ? 0 : (int)(x.size() / bones.size()); }
    float length() const { return frames() / FPS; }
    BoneX at(float t, int bone) const {  // seconds, looping
        int n = frames();
        float f = t * FPS;
        f -= floorf(f / n) * n;
        int a = (int)f % n;
        return bone_lerp(x[(size_t)a * nb() + bone], x[(size_t)((a + 1) % n) * nb() + bone], f - floorf(f));
    }
};

// Which of an NPC's bones to record (those the player also has), and then a frame at a time.
struct PoseRecorder {
    Skel npc;
    std::vector<int> bone;       // recorded bone -> NPC bone
    std::vector<bool> shared;    // NPC bone: the player has it
    void begin(const Skel& s, const Skel& player, PoseClip& out) {
        npc = s;
        bone.clear();
        shared.assign(s.n(), false);
        out.bones.clear();
        out.x.clear();
        out.hips = s.hips();
        for (int i = 0; i < s.n(); i++) {
            if (player.find(s.names[i]) < 0 || s.find(s.names[i]) != i) continue;
            shared[i] = true;
            bone.push_back(i);
            out.bones.push_back(s.names[i]);
        }
    }
    void frame(const std::vector<BoneX>& local, PoseClip& out) const {
        std::vector<BoneX> g(npc.n());  // here p: moved from rest, with that of the parents the player doesn't have
        for (int i = 0; i < npc.n(); i++) {
            int p = npc.parent[i];
            V3 moved = v3_sub(local[i].p, npc.rest[i].p);
            if (p < 0) { g[i] = {local[i].q, moved}; continue; }
            g[i].q = quat_norm(quat_mul(g[p].q, local[i].q));
            g[i].p = quat_rot(g[p].q, moved);
            if (!shared[p]) g[i].p = v3_add(g[i].p, g[p].p);
        }
        for (int i : bone) out.x.push_back(g[i]);
    }
};

// A clip on a player's skeleton.
struct PosePlayer {
    std::vector<int> from;     // player bone -> clip bone, -1: left as the game has it
    std::vector<bool> moves;   // the hips, the spine's root and what's above them
    float scale = 1;
    int matched = 0;
    void begin(const Skel& player, const PoseClip& c) {
        from.assign(player.n(), -1);
        moves.assign(player.n(), true);
        matched = 0;
        for (int i = 0; i < player.n(); i++) {
            int p = player.parent[i];
            if (p >= 0) moves[i] = moves[p] && player.names[p] != "Pelvis" && player.names[p].compare(0, 5, "Spine") != 0;
            for (int j = 0; j < c.nb() && from[i] < 0; j++)
                if (c.bones[j] == player.names[i]) from[i] = j;
            if (from[i] >= 0) matched++;
        }
        float mine = player.hips();
        scale = mine > 0.1f && c.hips > 0.1f ? mine / c.hips : 1;
        if (scale < 0.25f) scale = 0.25f;
        if (scale > 4) scale = 4;
    }
    // `local`: the pose as the game has it, changed into the clip's.
    void apply(const Skel& player, const PoseClip& c, float t, std::vector<BoneX>& local) const {
        std::vector<Quat> g(player.n());
        for (int i = 0; i < player.n(); i++) {
            int p = player.parent[i];
            Quat up = p < 0 ? Quat{0, 0, 0, 1} : g[p];
            if (from[i] < 0) { g[i] = quat_norm(quat_mul(up, local[i].q)); continue; }
            BoneX b = c.at(t, from[i]);
            g[i] = b.q;
            local[i].q = quat_norm(quat_mul(quat_conj(up), b.q));
            local[i].p = player.rest[i].p;
            if (moves[i]) local[i].p = v3_add(local[i].p, quat_rot(quat_conj(up), v3_mul(b.p, scale)));
        }
    }
};

// How different two frames are: the bones' mean angle (radians), and the hips' and spine's moves.
inline float frame_diff(const PoseClip& a, int fa, const PoseClip& b, int fb) {
    float s = 0;
    int nb = a.nb();
    for (int i = 0; i < nb; i++) {
        const BoneX &p = a.x[(size_t)fa * nb + i], &q = b.x[(size_t)fb * nb + i];
        s += quat_angle(p.q, q.q);
    }
    return nb ? s / nb : 0;
}

// Cuts a recording into a loop without a jump: it ends where the NPC is most like they were near
// the start, and the last moments blend into what came just before that start.
inline void make_loop(PoseClip& c) {
    int n = c.frames(), nb = c.nb();
    int lead = (int)(PoseClip::FPS * 0.6f);
    if (lead > n / 4) lead = n / 4;
    if (lead < 1) return;
    int least = lead + (int)(PoseClip::FPS * 2);  // (a still second or two would do: but then it all does)
    if (least > n) least = n;
    int end = n;
    float best = 1e9f;
    for (int e = n; e >= least; e--) {  // the longest of equals
        float d = frame_diff(c, e - 1, c, lead - 1) + (e - lead >= 1 ? frame_diff(c, e - lead, c, 0) : 0);
        if (d < best - 1e-4f) { best = d; end = e; }
    }
    std::vector<BoneX> out(c.x.begin() + (size_t)lead * nb, c.x.begin() + (size_t)end * nb);
    int m = end - lead;
    for (int i = 0; i < lead && i < m; i++)  // the last frame is the one before the start
        for (int b = 0; b < nb; b++) {
            BoneX& o = out[(size_t)(m - 1 - i) * nb + b];
            o = bone_lerp(o, c.x[(size_t)(lead - 1 - i) * nb + b], (float)(lead - i) / lead);
        }
    c.x.swap(out);
}

// The same NPC in the same pose (their breathing apart): recording it again replaces the old one.
inline bool same_pose(const PoseClip& a, const PoseClip& b) {
    if (a.id != b.id || a.bones != b.bones || !a.frames() || !b.frames()) return false;
    float best = 1e9f;
    for (int f = 0; f < b.frames(); f += 5) best = fminf(best, frame_diff(a, 0, b, f));
    return best < 0.12f;  // about 7 degrees a bone
}

// ---- the file: a header, the bones' names, then per frame and bone 4 + 3 int16 (the position
// in quarter millimetres).
static const char POSE_FILE_MAGIC[8] = {'D', 'S', '2', 'P', 'O', 'S', 'E', '1'};
inline std::vector<uint8_t> pose_write(const PoseClip& c) {
    std::vector<uint8_t> o;
    auto put = [&](const void* p, size_t n) { o.insert(o.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
    auto str = [&](const std::string& s) {
        uint8_t n = (uint8_t)(s.size() > 255 ? 255 : s.size());
        put(&n, 1);
        put(s.data(), n);
    };
    int32_t id = c.id, nb = c.nb(), nf = c.frames();
    put(POSE_FILE_MAGIC, 8);
    put(&id, 4);
    put(&nb, 4);
    put(&nf, 4);
    put(&c.hips, 4);
    str(c.name);
    for (const std::string& b : c.bones) str(b);
    auto q15 = [](float v, float k) {
        v = v * k;
        return (int16_t)lrintf(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
    };
    for (const BoneX& b : c.x) {
        int16_t v[7] = {q15(b.q.x, 32767), q15(b.q.y, 32767), q15(b.q.z, 32767), q15(b.q.w, 32767),
                        q15(b.p.x, 4000),  q15(b.p.y, 4000),  q15(b.p.z, 4000)};
        put(v, sizeof v);
    }
    return o;
}
inline bool pose_read(const std::vector<uint8_t>& d, PoseClip& c) {
    size_t at = 0;
    auto get = [&](void* p, size_t n) {
        if (n > d.size() - at) return false;
        memcpy(p, d.data() + at, n);
        at += n;
        return true;
    };
    auto str = [&](std::string& s) {
        uint8_t n;
        if (!get(&n, 1)) return false;
        s.resize(n);
        return n == 0 || get(&s[0], n);
    };
    char magic[8];
    int32_t id, nb, nf;
    if (!get(magic, 8) || memcmp(magic, POSE_FILE_MAGIC, 8) || !get(&id, 4) || !get(&nb, 4) || !get(&nf, 4) || !get(&c.hips, 4)) return false;
    if (nb < 1 || nb > 1024 || nf < 1 || nf > 3600 || !(c.hips >= 0 && c.hips < 1000) || !str(c.name)) return false;
    c.id = id;
    c.bones.resize(nb);
    for (std::string& b : c.bones)
        if (!str(b)) return false;
    if (d.size() - at != (size_t)nb * nf * 14) return false;
    c.x.resize((size_t)nb * nf);
    for (BoneX& b : c.x) {
        int16_t v[7];
        get(v, sizeof v);
        b.q = quat_norm({v[0] / 32767.0f, v[1] / 32767.0f, v[2] / 32767.0f, v[3] / 32767.0f});
        b.p = {v[4] / 4000.0f, v[5] / 4000.0f, v[6] / 4000.0f};
    }
    return true;
}

}  // namespace pm
