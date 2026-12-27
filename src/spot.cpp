// Walking or running on the spot while a travelling shot plays (the shot menu's Walking row): the
// character sets off by itself, facing the way it did when the shot started, and stays where it is.
//
// Read in the Scholar 1.03 exe:
// - ChrPadManipulator's update turns the pad or the keyboard into what the character is asked to
//   do. The walking direction goes to +0x40: a level vector in the world, 1 long for a full run
//   (+0x10 is the character). Ours goes in just after, so it doesn't matter which device is in use
//   or where the camera looks, and there are no stick or key directions to round.
// - On the ground a character moves by its animation's root motion. pose.cpp's hooks return none
//   for the player while spot_on(), as they do during a pose.
// - Each frame the game then works out the character's next world matrix, which the physics move it
//   to (0x320bc0: +0x10 is the character; the matrix it fills has the position in its last row).
//   Whatever is left to move it, a slide or a push, is taken out there, except up and down.
#include "common.h"
#include "shots.h"
#include "spotmath.h"
#include "MinHook.h"
#include <string.h>

namespace pm {

typedef uintptr_t(__fastcall* PadFn)(uint8_t* self, float* dt);
typedef float*(__fastcall* NextFn)(uint8_t* self, float* out, float dt);
static PadFn o_pad;
static NextFn o_next;
static bool g_found;

// Game thread only, but for g_on.
static volatile bool g_on;
static Vec3 g_facing;
static SpotAnchor g_anchor;
static int g_pad_frames, g_next_frames;
static float g_seconds, g_speed;  // the fastest the game walked, by its own reckoning

static uint8_t* player() {
    uintptr_t* g = game_manager_ptr();
    uint8_t* gm = g ? *(uint8_t**)g : nullptr;
    return gm ? *(uint8_t**)(gm + 0xD0) : nullptr;
}
static Vec3 get3(const uint8_t* p) {
    Vec3 v;
    memcpy(&v, p, 12);
    return v;
}

static void stop() {
    if (!g_on) return;
    g_on = false;
    logf("spot: %.1f s, %d pad and %d movement updates, speed up to %.2f, widest step undone %.3f m, moved elsewhere %d times",
         g_seconds, g_pad_frames, g_next_frames, g_speed, g_anchor.widest, g_anchor.moved);
}

static uintptr_t __fastcall hk_pad(uint8_t* self, float* dt) {
    uintptr_t r = o_pad(self, dt);
    uint8_t* chr = self ? *(uint8_t**)(self + 0x10) : nullptr;
    if (!chr || chr != player()) return r;
    float pace;
    // (A pose, or playing as an NPC, has the character already.)
    if (!mod_on() || !shots_on_spot(&pace) || !freecam_in_world() || npc_on() || pose_selected() || npcpose_selected()) {
        stop();
        // Steady walking during a shot: the game turned the stick or keys by the shot's moving view;
        // turn the result to the view the shot started from (camera.cpp), so the path stays straight.
        if (mod_on() && shots_steady_walk() && !npc_on()) {
            float* w = (float*)(self + 0x40);
            float x = w[0], z = w[2];
            if ((x != 0 || z != 0) && camera_walk_turn(&x, &z)) {
                w[0] = x;
                w[2] = z;
            }
        }
        return r;
    }
    if (!g_on) {
        Vec3 f = get3(chr + 0x80);
        if (!spot_direction(f, 1, &g_facing)) return r;
        g_anchor = SpotAnchor{};
        g_pad_frames = g_next_frames = 0;
        g_seconds = g_speed = 0;
        g_on = true;
        Vec3 p = get3(chr + 0x90);
        logf("spot: on at %.2f %.2f %.2f, facing %.2f %.2f, pace %.0f%%", p.x, p.y, p.z, g_facing.x, g_facing.z, pace * 100);
    }
    g_pad_frames++;
    if (dt && *dt > 0 && *dt < 1) g_seconds += *dt;
    float d[4] = {g_facing.x * pace, 0, g_facing.z * pace, 0};
    memcpy(self + 0x40, d, sizeof d);
    return r;
}

static float* __fastcall hk_next(uint8_t* self, float* out, float dt) {
    float* m = o_next(self, out, dt);
    if (!g_on) return m;
    uint8_t* chr = *(uint8_t**)(self + 0x10);
    float pace;
    if (!chr || chr != player() || !shots_on_spot(&pace)) return m;
    Vec3 next{m[12], m[13], m[14]};
    g_anchor.hold(get3(chr + 0x90), next);
    m[12] = next.x;
    m[14] = next.z;
    g_next_frames++;
    // The walking velocity: the character's action (+0xE0), its movement (+0x148), +0x30.
    uint8_t* act = *(uint8_t**)(chr + 0xE0);
    uint8_t* mov = act ? *(uint8_t**)(act + 0x148) : nullptr;
    if (mov) {
        float v = len(get3(mov + 0x30));
        if (v > g_speed) g_speed = v;
    }
    return m;
}

bool spot_available() { return g_found; }
bool spot_on() {
    float pace;
    return g_on && shots_on_spot(&pace);
}

void spot_init() {
    if (!pose_hooked()) {
        logf("spot: off (it needs the root motion hooks)");
        return;
    }
    uint8_t* pad = find_pattern("48 89 5C 24 10 57 48 83 EC 40 48 8B 05 ?? ?? ?? ?? 0F 29 7C 24 20 F3 0F 10 3A 48 8B FA 48 8B D9 "
                                "4C 8B 40 50 49 8B 40 10 48 39 41 10");
    uint8_t* next = find_pattern("48 89 5C 24 18 55 56 57 48 81 EC D0 00 00 00 44 0F 29 8C 24 90 00 00 00 48 8B 05 ?? ?? ?? ?? "
                                 "48 33 C4 48 89 84 24 80 00 00 00");
    if (!pad || !next || !game_manager_ptr()) {
        logf("spot: not found (%d %d): unknown game version?", !!pad, !!next);
        return;
    }
    if (MH_CreateHook(pad, (void*)hk_pad, (void**)&o_pad) != MH_OK || MH_CreateHook(next, (void*)hk_next, (void**)&o_next) != MH_OK ||
        MH_EnableHook(pad) != MH_OK || MH_EnableHook(next) != MH_OK) {
        logf("spot: hook FAILED");
        return;
    }
    g_found = true;
    logf("spot: ready (pad at rva %llx, movement at rva %llx)", (unsigned long long)(pad - (uint8_t*)game_base()),
         (unsigned long long)(next - (uint8_t*)game_base()));
}

}  // namespace pm
