// Native checks for src/posecopy.h (an NPC's pose on the player). Run with tests/run.sh.
#include "posecopy.h"
#include <stdio.h>
#include <stdlib.h>

using namespace pm;

static int fails;
static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
static Quat about(float x, float y, float z, float a) {
    float s = sinf(a / 2);
    return {x * s, y * s, z * s, cosf(a / 2)};
}
static void bone(Skel& s, const char* name, int parent, Quat q, V3 p) {
    s.names.push_back(name);
    s.parent.push_back(parent);
    s.rest.push_back({q, p});
}
static const Quat I = {0, 0, 0, 1};

// A body `h` times as tall; `extra` puts a bone the player hasn't got between the root and the hips.
static Skel body(float h, bool extra) {
    Skel s;
    bone(s, "Master", -1, about(0, 1, 0, 3.14159f), {0, 0, 0});
    int up = 0;
    if (extra) { bone(s, "Lift", 0, about(1, 0, 0, 0.5f), {0, 0, 0}); up = 1; }
    bone(s, "Pelvis", up, extra ? about(1, 0, 0, -0.5f) : I, {0, 1.0f * h, 0});
    if (extra) s.rest.back().p = quat_rot(about(1, 0, 0, -0.5f), {0, h, 0});
    int hips = s.n() - 1;
    bone(s, "L_Thigh", hips, about(0, 0, 1, 1), {0.1f * h, 0, 0});
    bone(s, "L_Calf", hips + 1, about(0, 0, 1, 0.2f), {0.5f * h, 0, 0});
    bone(s, "Spine", hips, about(0, 0, 1, -1), {0, 0.2f * h, 0});
    bone(s, "Head", hips + 3, I, {0.5f * h, 0, 0});
    bone(s, extra ? "Hood" : "Cape", hips + 3, I, {0, 0, 0.1f});
    return s;
}
static float rnd() { return rand() / (float)RAND_MAX * 2 - 1; }
static std::vector<BoneX> posed(const Skel& s, float t) {
    std::vector<BoneX> l = s.rest;
    for (int i = 1; i < s.n(); i++)
        l[i].q = quat_norm(quat_mul(l[i].q, about(0.6f, 0.8f, 0, 0.3f * i + 0.1f * sinf(t))));
    int h = s.find("Pelvis");
    l[h].p = v3_add(l[h].p, {0, -0.5f, 0.1f});
    return l;
}

int main() {
    // Itself on itself: the very same pose.
    {
        Skel s = body(1, false);
        PoseRecorder r;
        PoseClip c;
        r.begin(s, s, c);
        std::vector<BoneX> want = posed(s, 0), got = s.rest;
        r.frame(want, c);
        PosePlayer p;
        p.begin(s, c);
        check(p.matched == s.n(), "all bones match");
        p.apply(s, c, 0, got);
        for (int i = 0; i < s.n(); i++)
            check(quat_angle(want[i].q, got[i].q) < 1e-2f && v3_len(v3_sub(want[i].p, got[i].p)) < 1e-4f, "same body, same pose");
    }
    // A taller NPC with a bone the player lacks: the same directions, the hips sunk in proportion.
    {
        Skel npc = body(1.5f, true), me = body(1, false);
        check(npc.ok() && me.ok(), "skeletons");
        PoseRecorder r;
        PoseClip c;
        r.begin(npc, me, c);
        std::vector<BoneX> pose = npc.rest, mine = me.rest;
        int h = npc.find("Pelvis");
        pose[1].p = {0, -0.3f, 0};  // moved by the bone the player lacks
        pose[h].q = quat_mul(pose[h].q, about(1, 0, 0, 0.7f));
        pose[h + 1].q = quat_mul(pose[h + 1].q, about(0, 1, 0, 1.2f));
        r.frame(pose, c);
        PosePlayer p;
        p.begin(me, c);
        check(p.matched == 6 && p.from[me.find("Cape")] < 0, "the cape is left alone");
        p.apply(me, c, 0, mine);
        std::vector<BoneX> gn = npc.place(pose), gm = me.place(mine);
        for (int i = 0; i < me.n(); i++) {
            int j = npc.find(me.names[i]);
            if (j >= 0) check(quat_angle(gn[j].q, gm[i].q) < 1e-2f, "same directions");
        }
        float y = gm[me.find("Pelvis")].p.y;
        check(fabsf(y - (1 - 0.3f / 1.5f)) < 1e-3f, "hips height");
        check(fabsf(v3_len(v3_sub(gm[me.find("L_Calf")].p, gm[me.find("L_Thigh")].p)) - 0.5f) < 1e-4f, "own leg length");
    }
    // A 4 s idle recorded for 12 s loops without a jump, and survives the file.
    {
        Skel s = body(1, false);
        PoseRecorder r;
        PoseClip c;
        r.begin(s, s, c);
        for (int i = 0; i < 360; i++) r.frame(posed(s, i / 30.0f * 6.2831853f / 4 + 0.02f * rnd()), c);
        c.id = 762002;
        c.name = "Chloanne";
        float step = 0;
        for (int i = 1; i < 360; i++) step = fmaxf(step, frame_diff(c, i, c, i - 1));
        make_loop(c);
        float cyc = c.length() / 4;
        check(fabsf(cyc - roundf(cyc)) < 0.05f, "loop is whole cycles");
        check(frame_diff(c, 0, c, c.frames() - 1) <= step * 1.5f, "no jump");
        PoseClip d;
        std::vector<uint8_t> f = pose_write(c);
        check(pose_read(f, d) && d.name == c.name && d.id == c.id && d.bones == c.bones && d.frames() == c.frames(), "file");
        check(frame_diff(c, 17, d, 17) < 2e-3f, "file values");
        check(same_pose(c, d), "same pose again");
        for (BoneX& b : d.x) b.q = quat_norm(quat_mul(about(0, 0, 1, 0.5f), b.q));
        check(!same_pose(c, d), "another pose");
        for (size_t n = 0; n < f.size(); n += n < 200 ? 1 : 997) {
            std::vector<uint8_t> cut(f.begin(), f.begin() + n);
            check(!pose_read(cut, d), "a cut file is refused");
        }
        f[12] = f[13] = 0xFF;
        check(!pose_read(f, d), "a bad count is refused");
    }
    // One frame, or a few, are poses too.
    for (int n = 1; n < 8; n++) {
        Skel s = body(1, false);
        PoseRecorder r;
        PoseClip c;
        r.begin(s, s, c);
        for (int i = 0; i < n; i++) r.frame(posed(s, 0), c);
        make_loop(c);
        check(c.frames() >= 1, "short recording");
        std::vector<BoneX> l = s.rest;
        PosePlayer p;
        p.begin(s, c);
        p.apply(s, c, 3.7f, l);
        check(l[2].q.w == l[2].q.w, "short recording plays");
    }
    if (!fails) printf("posecopy ok\n");
    return fails ? 1 : 0;
}
