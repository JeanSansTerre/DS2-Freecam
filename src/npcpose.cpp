// The Pose tab's "NPC pose": an NPC's own pose and idle movement on the player. Recorded once from
// the NPC standing nearest, kept in a file, and played on the player from then on, in any map.
//
// Read in the Scholar 1.03 exe:
// - Each character's animation network is turned into their body's pose by one function (rva
//   0x4e3fa0: MorphemeSkeletonMapper, pose, network), every frame. The pose: +0x08 its skeleton,
//   +0x10 the number of bones, +0x20 for each bone 0x30 bytes, relative to its parent: position,
//   rotation (quaternion x y z w), scale (4 floats each).
// - The skeleton: u16 +0x18 the number of bones, +0x20 for each 0x10 bytes (i16 parent, UTF-16 name
//   at +8), +0x28 the bones at rest, laid out as in the pose. The function turns root bones half
//   round about Y once they're set, so the same is done here to the roots at rest.
// - Character+0xF8 -> +0x28 is their MorphemeMotionCtrl, +0x20 their network.
//
// The hook lets the game work out the pose first. The NPC's is then read, or the player's changed:
// what follows in the game (armour, weapons, cloth) goes by it. Nothing is kept in the game, so
// letting go is only a matter of not changing it any more.
#include "posecopy.h"
#include "camera.h"
#include "imgui.h"
#include "MinHook.h"
#include <algorithm>
#include <memory>
#include <stdio.h>

namespace pm {

static const float RECORD_TIME = 12;   // seconds: most idles come round in half that
static const float REACH = 8;          // metres
static const float BLEND_TIME = 0.35f; // seconds from one pose to another
static const int LEAST_BONES = 12;     // shared with the player: fewer isn't a body like theirs
static const int MAX_BONES = 1024;

typedef void(__fastcall* MapFn)(void* mapper, uint8_t* pose, uint8_t* net);
static MapFn o_map;
static bool g_found;

static CRITICAL_SECTION g_lock;  // everything below, unless said otherwise
struct Lock {
    Lock() { EnterCriticalSection(&g_lock); }
    ~Lock() { LeaveCriticalSection(&g_lock); }
};

struct Saved {
    std::shared_ptr<PoseClip> clip;
    std::wstring file;
};
static std::vector<Saved> g_saved;     // by name
static std::shared_ptr<PoseClip> g_want;  // picked (null: none)
static float g_time;                   // seconds into it
static bool g_frozen;

// Read by the hook without the lock, so that a frame with nothing to do costs nothing.
static volatile bool g_busy;           // something is picked, recorded or blending
static uint8_t* volatile g_player_net;
static uint8_t* volatile g_npc_net;

enum Rec { REC_OFF, REC_ASKED, REC_ON, REC_DONE };
static Rec g_rec;
static uint8_t* g_rec_npc;
static std::shared_ptr<PoseClip> g_rec_clip;   // so far
static std::shared_ptr<PoseClip> g_rec_live;   // its last frame, shown on the player meanwhile
static PoseRecorder g_recorder;
static float g_rec_time, g_rec_next, g_rec_silent;
static bool g_rec_ready;   // the NPC's skeleton has been read

// The player.
static Skel g_skel;
static uint8_t* g_skel_of;
static std::shared_ptr<PoseClip> g_shown;     // what the player is in, or blending to (null: the game's)
static PosePlayer g_play;
static std::vector<BoneX> g_last, g_from, g_now;
static float g_blend = 1;
static LONGLONG g_tick;

static char g_text[160];
static float g_text_t;
static void say(float t, const char* fmt, const char* a = "") {
    snprintf(g_text, sizeof g_text, fmt, a);
    g_text_t = t;
}

static bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if ((uintptr_t)p < 0x10000 || !VirtualQuery(p, &mi, sizeof mi)) return false;
    if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return (uintptr_t)p + n <= (uintptr_t)mi.BaseAddress + mi.RegionSize;
}
static uint8_t* deref(uint8_t* p, size_t off) {
    if (!p || !readable(p + off, 8)) return nullptr;
    return *(uint8_t**)(p + off);
}
static uint8_t* player() {
    uintptr_t* g = game_manager_ptr();
    return g ? deref(*(uint8_t**)g, 0xD0) : nullptr;
}
static uint8_t* network(uint8_t* chr) { return deref(deref(deref(chr, 0xF8), 0x28), 0x20); }

// ---- the game's poses

static BoneX bone_in(const uint8_t* b) {
    const float* f = (const float*)b;
    return {{f[4], f[5], f[6], f[7]}, {f[0], f[1], f[2]}};
}
static void bone_out(uint8_t* b, const BoneX& x) {
    float* f = (float*)b;
    f[0] = x.p.x; f[1] = x.p.y; f[2] = x.p.z;
    f[4] = x.q.x; f[5] = x.q.y; f[6] = x.q.z; f[7] = x.q.w;
}
static bool sane(const BoneX& b) {
    float l = quat_dot(b.q, b.q), p = v3_len(b.p);
    return l > 0.9f && l < 1.1f && p < 1000;  // (false for NaN)
}

static bool read_skeleton(uint8_t* pose, Skel& s) {
    s = Skel{};
    uint8_t* sk = deref(pose, 8);
    if (!sk || !readable(sk, 0x30)) return false;
    int n = *(uint16_t*)(sk + 0x18);
    uint8_t *bones = *(uint8_t**)(sk + 0x20), *rest = *(uint8_t**)(sk + 0x28);
    if (n < 1 || n > MAX_BONES || n != *(int*)(pose + 0x10) || !readable(bones, n * 0x10) || !readable(rest, n * 0x30)) return false;
    for (int i = 0; i < n; i++) {
        const wchar_t* w = *(const wchar_t**)(bones + i * 0x10 + 8);
        std::string name;
        for (int k = 0; k < 64 && readable(w + k, 2) && w[k]; k++) name += w[k] < 128 ? (char)w[k] : '?';
        int p = *(int16_t*)(bones + i * 0x10);
        BoneX r = bone_in(rest + i * 0x30);
        if (p < 0) r = bone_mul({{0, 1, 0, 0}, {0, 0, 0}}, r);
        s.names.push_back(name);
        s.parent.push_back(p < 0 ? -1 : p);
        s.rest.push_back(r);
    }
    return s.ok();
}
static bool read_pose(uint8_t* pose, int n, std::vector<BoneX>& out) {
    uint8_t* b = *(uint8_t**)(pose + 0x20);
    if (*(int*)(pose + 0x10) != n) return false;
    out.resize(n);
    for (int i = 0; i < n; i++)
        if (!sane(out[i] = bone_in(b + i * 0x30))) return false;
    return true;
}

// For the log, so that a pose that comes out wrong can be understood from here.
static void log_match(const Skel& npc) {
    std::string only_npc, only_me;
    std::vector<BoneX> a = npc.place(npc.rest), b = g_skel.place(g_skel.rest);
    int shared = 0, turned_n = 0;
    std::string turned_s;
    for (int i = 0; i < npc.n(); i++) {
        int j = g_skel.find(npc.names[i]);
        if (j < 0) { only_npc += " " + npc.names[i]; continue; }
        shared++;
        float d = quat_angle(a[i].q, b[j].q) * 57.2957795f;
        if (d > 15) {
            char t[96];
            snprintf(t, sizeof t, " %s %.0f", npc.names[i].c_str(), d);
            turned_n++;
            turned_s += t;
        }
    }
    for (const std::string& s : g_skel.names)
        if (npc.find(s) < 0) only_me += " " + s;
    logf("npcpose: %d bones, the player %d, %d shared; hips at %.3f and %.3f m", npc.n(), g_skel.n(), shared, npc.hips(), g_skel.hips());
    logf("npcpose: only theirs:%.900s", only_npc.c_str());
    logf("npcpose: only the player's:%.900s", only_me.c_str());
    logf("npcpose: %d at rest turned over 15 degrees from the player's:%.900s", turned_n, turned_s.c_str());
}

// ---- recording

static void rec_stop() {
    g_rec = REC_OFF;
    g_rec_npc = nullptr;
    g_npc_net = nullptr;
    g_rec_clip.reset();
    g_rec_live.reset();
}

// The player's turn, each frame: find the NPC, or see that they're still there.
static void rec_tick(uint8_t* me, float dt) {
    if (g_rec == REC_ASKED) {
        int id = 0;
        uint8_t* npc = me ? npc_near(me, REACH, &id) : nullptr;
        uint8_t* net = network(npc);
        if (!net) {
            say(4, "Nobody near enough: stand next to them");
            rec_stop();
            return;
        }
        g_rec_npc = npc;
        g_rec_clip = std::make_shared<PoseClip>();
        g_rec_clip->id = id;
        const char* known = npc_short_name(id);
        char b[32];
        snprintf(b, sizeof b, "NPC %d", id);
        g_rec_clip->name = known ? known : b;
        g_rec_time = g_rec_next = g_rec_silent = 0;
        g_rec_ready = false;
        g_npc_net = net;
        g_rec = REC_ON;
        logf("npcpose: recording id %d (%s)", id, g_rec_clip->name.c_str());
    } else if (g_rec == REC_ON) {
        if (!npc_present(g_rec_npc) || *(int*)(g_rec_npc + 0x28) != g_rec_clip->id) {
            logf("npcpose: the NPC is gone");
            g_rec = REC_DONE;
            return;
        }
        g_npc_net = network(g_rec_npc);
        g_rec_time += dt;
        g_rec_silent += dt;
        if (g_rec_silent > 2) logf("npcpose: no pose from them for 2 s");
        if (g_rec_silent > 2 || g_rec_time >= RECORD_TIME) g_rec = REC_DONE;
    }
}

static void rec_npc(uint8_t* pose) {
    if (g_rec != REC_ON || !g_skel_of) return;
    if (!g_rec_ready) {
        Skel s;
        if (!read_skeleton(pose, s)) {
            logf("npcpose: their skeleton can't be read");
            g_rec = REC_DONE;
            return;
        }
        log_match(s);
        g_recorder.begin(s, g_skel, *g_rec_clip);
        if (g_rec_clip->nb() < LEAST_BONES) {
            say(5, "%s has a body too different from yours", g_rec_clip->name.c_str());
            rec_stop();
            return;
        }
        g_rec_ready = true;
    }
    g_rec_silent = 0;
    static std::vector<BoneX> local;
    if (!read_pose(pose, g_recorder.npc.n(), local)) return;
    auto live = std::make_shared<PoseClip>();
    live->id = g_rec_clip->id;
    live->hips = g_rec_clip->hips;
    live->bones = g_rec_clip->bones;
    g_recorder.frame(local, *live);
    // As many frames as time has passed: the clip runs at its own rate, the game at its own.
    for (; g_rec_next <= g_rec_time; g_rec_next += 1 / PoseClip::FPS)
        g_rec_clip->x.insert(g_rec_clip->x.end(), live->x.begin(), live->x.end());
    g_rec_live = live;
}

// ---- the player's pose

static void show_on_player(uint8_t* pose, float real_dt, float dt) {
    uint8_t* sk = *(uint8_t**)(pose + 8);
    if (sk != g_skel_of || *(int*)(pose + 0x10) != g_skel.n()) {
        g_skel_of = nullptr;
        g_shown.reset();
        g_blend = 1;
        if (!read_skeleton(pose, g_skel)) return;
        g_skel_of = sk;
    }
    if (!read_pose(pose, g_skel.n(), g_now)) return;

    std::shared_ptr<PoseClip> want = g_rec != REC_OFF && g_rec_live ? g_rec_live : g_want;
    if (want != g_shown) {
        bool same = want && g_shown && want->bones == g_shown->bones && want->hips == g_shown->hips && want->frames() == 1;  // the next live frame
        if (!same) {
            g_from = g_shown || g_blend < 1 ? g_last : g_now;
            g_blend = 0;
            if (want) {
                g_play.begin(g_skel, *want);
                logf("npcpose: %s on the player: %d bones, scale %.3f, %.1f s", want->name.empty() ? "live" : want->name.c_str(), g_play.matched,
                     g_play.scale, want->length());
            }
        }
        g_shown = want;
    }
    if (!g_shown && g_blend >= 1) return;
    if (g_shown) {
        if (g_shown == g_want && !g_frozen) g_time = fmodf(g_time + dt, g_shown->length());
        g_play.apply(g_skel, *g_shown, g_shown == g_want ? g_time : 0, g_now);
    }
    if (g_blend < 1) {
        g_blend += real_dt / BLEND_TIME;
        float k = g_blend >= 1 ? 1 : g_blend * g_blend * (3 - 2 * g_blend);
        if (g_from.size() == g_now.size())
            for (size_t i = 0; i < g_now.size(); i++) g_now[i] = bone_lerp(g_from[i], g_now[i], k);
    }
    g_last = g_now;
    uint8_t* b = *(uint8_t**)(pose + 0x20);
    for (int i = 0; i < g_skel.n(); i++) bone_out(b + i * 0x30, g_now[i]);
}

static void __fastcall hk_map(void* mapper, uint8_t* pose, uint8_t* net) {
    o_map(mapper, pose, net);
    if (!g_busy || !net || !pose) return;
    if (net == g_npc_net && net != g_player_net) {
        Lock l;
        rec_npc(pose);
    } else if (net == g_player_net) {
        Lock l;
        LARGE_INTEGER t, f;
        QueryPerformanceCounter(&t);
        QueryPerformanceFrequency(&f);
        float real = (float)(t.QuadPart - g_tick) / f.QuadPart;
        g_tick = t.QuadPart;
        if (!(real > 0)) real = 0;
        if (real > 0.1f) real = 0.1f;
        float dt = freecam_holding() ? 0 : real;  // the world is frozen: so is the pose
        rec_tick(player(), dt);
        show_on_player(pose, real, dt);
        g_busy = g_want || g_shown || g_rec != REC_OFF || g_blend < 1;
    }
}

// ---- the files

static std::wstring dir() { return std::wstring(data_dir()) + L"npc-poses\\"; }

static void sort_saved() {
    std::sort(g_saved.begin(), g_saved.end(), [](const Saved& a, const Saved& b) {
        const std::string &x = a.clip->name, &y = b.clip->name;
        return x.size() != y.size() && (x.find(y) == 0 || y.find(x) == 0) ? x.size() < y.size() : x < y;
    });
}

static void load_all() {
    if (!data_dir()[0]) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir() + L"*.pose").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::vector<uint8_t> d;
        if (fd.nFileSizeHigh || fd.nFileSizeLow > (32u << 20)) continue;
        if (FILE* f = _wfopen((dir() + fd.cFileName).c_str(), L"rb")) {
            d.resize(fd.nFileSizeLow);
            d.resize(fread(d.data(), 1, d.size(), f));
            fclose(f);
        }
        auto c = std::make_shared<PoseClip>();
        if (pose_read(d, *c)) g_saved.push_back({c, fd.cFileName});
        else logf("npcpose: %ls can't be read", fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    sort_saved();
    logf("npcpose: %d saved pose(s)", (int)g_saved.size());
}

static bool save(const PoseClip& c, const std::wstring& file) {
    if (!data_dir()[0]) return false;
    CreateDirectoryW(dir().c_str(), nullptr);
    std::wstring path = dir() + file, tmp = path + L".tmp";
    std::vector<uint8_t> d = pose_write(c);
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(d.data(), 1, d.size(), f) == d.size();
    ok = fclose(f) == 0 && ok;
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// The recording is over (render thread, under the lock): keep it, and wear it.
static void rec_finish() {
    std::shared_ptr<PoseClip> c = g_rec_clip;
    if (!c || !c->frames()) {
        say(5, "Their pose couldn't be read");
        rec_stop();
        return;
    }
    float took = c->length();
    make_loop(*c);
    std::string base = c->name;
    int n = 1, at = -1;
    for (size_t i = 0; i < g_saved.size(); i++) {
        const PoseClip& o = *g_saved[i].clip;
        if (same_pose(o, *c)) at = (int)i;
    }
    auto taken = [&](const std::string& s) {
        for (const Saved& v : g_saved)
            if (v.clip->name == s) return true;
        return false;
    };
    if (at >= 0) c->name = g_saved[at].clip->name;
    else
        while (taken(c->name)) c->name = base + " " + std::to_string(++n);
    wchar_t file[64];
    if (at < 0) {
        int k = 1;
        do _snwprintf(file, 64, L"%d-%d.pose", c->id, k++);
        while (GetFileAttributesW((dir() + file).c_str()) != INVALID_FILE_ATTRIBUTES && k < 1000);
        g_saved.push_back({c, file});
    } else {
        g_saved[at].clip = c;
    }
    bool ok = save(*c, at < 0 ? std::wstring(file) : g_saved[at].file);
    sort_saved();
    logf("npcpose: %s: %.1f s recorded, a loop of %.1f s, %d bones, %s%s", c->name.c_str(), took, c->length(), c->nb(), ok ? "saved" : "NOT saved",
         at >= 0 ? " over the one before" : "");
    say(5, ok ? "%s is in the Pose tab now, in any map" : "%s: couldn't be saved, only until the game closes", c->name.c_str());
    rec_stop();
    pose_select(0);
    g_want = c;
    g_time = 0;
    g_frozen = false;
    g_busy = true;
}

void npcpose_init() {
    InitializeCriticalSection(&g_lock);
    uint8_t* f = find_pattern("40 53 56 57 41 57 48 81 EC B8 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 70 48 8B F1 49 8B C8 "
                              "49 8B D8 4C 8B FA E8");
    if (!f || !game_manager_ptr()) {
        logf("npcpose: not found: unknown game version?");
        return;
    }
    if (MH_CreateHook(f, (void*)hk_map, (void**)&o_map) != MH_OK || MH_EnableHook(f) != MH_OK) {
        logf("npcpose: hook FAILED");
        return;
    }
    load_all();
    g_found = true;
    logf("npcpose: ready (body pose at rva %llx)", (unsigned long long)(f - (uint8_t*)game_base()));
}

// ---- the panel (render thread)

int npcpose_count() {
    if (!g_found) return 1;
    Lock l;
    return 1 + (int)g_saved.size();
}
const char* npcpose_name(int i) {
    if (!g_found) return "not found here";
    static char b[64];  // (only the render thread asks)
    Lock l;
    if (g_saved.empty()) return "none recorded yet";
    snprintf(b, sizeof b, "%.40s", i > 0 && i <= (int)g_saved.size() ? g_saved[i - 1].clip->name.c_str() : "None");
    return b;
}
int npcpose_selected() {
    if (!g_found) return 0;
    Lock l;
    for (size_t i = 0; i < g_saved.size(); i++)
        if (g_saved[i].clip == g_want) return (int)i + 1;
    return 0;
}
void npcpose_select(int i) {
    if (!g_found) return;
    Lock l;
    g_want = i > 0 && i <= (int)g_saved.size() ? g_saved[i - 1].clip : nullptr;
    g_time = 0;
    g_frozen = false;
    g_busy = true;
}
float npcpose_frame_fraction() {
    if (!g_found) return 0;
    Lock l;
    return g_want ? g_time / g_want->length() : 0;
}
void npcpose_set_frame_fraction(float f) {
    if (!g_found) return;
    Lock l;
    if (!g_want) return;
    g_time = pose_clampf(f, 0, 0.9999f) * g_want->length();
    g_frozen = true;
}
bool npcpose_frozen() { return g_frozen; }
void npcpose_set_freeze(bool on) { g_frozen = on; }

bool npcpose_recording() {
    if (!g_found) return false;
    Lock l;
    return g_rec != REC_OFF;
}
void npcpose_record(bool on) {
    if (!g_found) return;
    if (on && !freecam_in_world()) return;
    if (on && freecam_holding()) {
        say(5, "The world is frozen: let the game run to record them");
        return;
    }
    Lock l;
    if (on && g_rec == REC_OFF) {
        g_rec = REC_ASKED;
        g_text_t = 0;
        g_busy = true;
    } else if (!on && g_rec != REC_OFF) {
        if (g_rec == REC_ASKED) rec_stop();
        else g_rec = REC_DONE;  // enough
    }
}

static void release() {
    Lock l;
    rec_stop();
    g_want.reset();
    g_frozen = false;
}

void npcpose_frame(float dt) {
    if (!g_found) return;
    if (g_text_t > 0) g_text_t -= dt;
    static bool was_on;
    bool on = mod_on() && ui_scene_on();
    if (was_on && !on) release();
    was_on = on;
    g_player_net = network(player());
    Lock l;
    if (g_rec == REC_DONE) rec_finish();
    else if (g_rec == REC_ON && g_rec_clip) {
        char b[160];
        snprintf(b, sizeof b, "Recording %.40s: %.0f s left (don't talk to them)", g_rec_clip->name.c_str(), ceilf(RECORD_TIME - g_rec_time));
        say(0.5f, "%s", b);
    }
}

void npcpose_draw(float px, float py, float pw) {
    if (g_text_t <= 0) return;
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 150), ImGuiCond_Always, ImVec2(0.5f, 0));  // under npc.cpp's
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("NPC pose", nullptr, fl)) ImGui::TextUnformatted(g_text);
    ImGui::End();
}

}  // namespace pm
