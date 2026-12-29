// Free camera.
//
// DS2's CameraManager (GameManagerImp+0x20) updates its active camera operator each
// frame, copies the operator's result into a camera slot (a 4x4 world matrix at +0x00,
// vertical field of view in radians at +0x50, near/far at +0x54/+0x58), and hands that
// slot to the renderer with one call (rva 0x39b070 in the Steam build, found by the
// pattern below: the call just before `cmp dword [rdi+0x48], 2` in CameraManager's
// update). That function is hooked: while photo mode is on, the slot gets our camera
// and a small near clip (see g_pm_near) before the game passes it on. The operator itself is left alone, so leaving photo
// mode puts the game's own camera straight back.
#include "camera.h"
#include "shots.h"
#include "MinHook.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace pm {

// Slot layout (rows: right, up, forward, position; each padded to 4 floats).
struct alignas(16) Mat4 { float m[4][4]; };
static const size_t SLOT_FOV = 0x50;
static const size_t SLOT_NEAR = 0x54;
static const size_t SLOT_FAR = 0x58;
// Near clip while photo mode is on (metres). The game's is 0.1 (far 5000), which cuts a
// character open when the camera is close. Tested in game: 0.003 draws the
// character, ground and distant houses cleanly; 0.001 already z-fights on a house 25 m away
// (the depth buffer runs out of precision at far/near = 5e6), and 0.0003 is worse. Dev builds
// can change it (`near F` in devchan, F10 steps it).
float g_pm_near = 0.003f;
float g_pm_far = 0;  // 0: leave the game's far alone

static SRWLOCK g_lock = SRWLOCK_INIT;
static CamState g_cam;          // ours, while photo mode is on
static bool g_cam_valid;        // g_cam was seeded from the game camera
static Mat4 g_game_mat;         // the game's camera, last frame
static float g_game_fov = 0.7679f;
static bool g_locked;           // the free camera stays where it was left while the game runs
static bool g_hooked;
static bool g_seen_game_cam;  // the hook has run once: g_game_mat is real

void camera_lock() { AcquireSRWLockExclusive(&g_lock); }
void camera_unlock() { ReleaseSRWLockExclusive(&g_lock); }
void camera_set_locked(bool on) { g_locked = on; }
CamState& camera_state() { return g_cam; }
bool camera_hooked() { return g_hooked; }

Vec3 cam_forward(const CamState& c) { return look_dir(c.yaw, c.pitch); }

static void set_look(CamState& c, Vec3 dir) {
    Vec3 f = norm(dir);
    c.pitch = asinf(f.y < -1 ? -1 : f.y > 1 ? 1 : f.y);
    c.yaw = atan2f(f.x, f.z);
}

typedef void(__fastcall* PublishFn)(void* self, uint8_t* slot);
static PublishFn o_publish;

static Basis basis(const CamState& c) { return make_basis(c.yaw, c.pitch, c.roll); }
static void set_basis(CamState& c, const Basis& b) { basis_angles(b, c.yaw, c.pitch, c.roll); }

static void build(const CamState& c, Mat4& out) {
    Basis b = basis(c);
    Vec3 r = b.r, u = b.u, f = b.f;
    float rows[4][4] = {{r.x, r.y, r.z, 0}, {u.x, u.y, u.z, 0}, {f.x, f.y, f.z, 0}, {c.pos.x, c.pos.y, c.pos.z, 1}};
    memcpy(out.m, rows, sizeof rows);
}

// Where the character is: GameManagerImp (a global pointer, rva 0x16148F0 in the Steam
// build, found through the pattern in camera_init) +0xD0 is the PlayerCtrl, whose +0x60
// is the character's world matrix and +0x90 its position (feet). Confirmed in game.
static uintptr_t* g_gmi;  // &GameManagerImp
uintptr_t* game_manager_ptr() { return g_gmi; }

static bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(p, &mi, sizeof mi)) return false;
    if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return (uintptr_t)p + n <= (uintptr_t)mi.BaseAddress + mi.RegionSize;
}

static bool player_position(Vec3* out) {
    if (!g_gmi || !readable(g_gmi, 8)) return false;
    uint8_t* gmi = (uint8_t*)*g_gmi;
    if (!gmi || !readable(gmi + 0xD0, 8)) return false;
    uint8_t* pc = *(uint8_t**)(gmi + 0xD0);
    if (!pc || !readable(pc + 0x90, 12)) return false;
    memcpy(out, pc + 0x90, 12);
    return isfinite(out->x) && isfinite(out->y) && isfinite(out->z);
}

bool camera_player_pos(Vec3* out) { return player_position(out); }
// The way the character faces, as a yaw (PlayerCtrl+0x60 is its world matrix; +0x80 its forward row).
bool camera_player_yaw(float* yaw) {
    if (!g_gmi || !readable(g_gmi, 8)) return false;
    uint8_t* gmi = (uint8_t*)*g_gmi;
    if (!gmi || !readable(gmi + 0xD0, 8)) return false;
    uint8_t* pc = *(uint8_t**)(gmi + 0xD0);
    if (!pc || !readable(pc + 0x80, 12)) return false;
    float f[3];
    memcpy(f, pc + 0x80, 12);
    if (!isfinite(f[0]) || !isfinite(f[2]) || f[0] * f[0] + f[2] * f[2] < 1e-6f) return false;
    *yaw = atan2f(f[0], f[2]);
    return true;
}

CamState camera_default() {
    CamState c;
    const float(*m)[4] = g_game_mat.m;
    c.pos = {m[3][0], m[3][1], m[3][2]};
    set_look(c, Vec3{m[2][0], m[2][1], m[2][2]});
    c.fov = g_game_fov;
    return c;
}

void camera_reset() {
    const float(*m)[4] = g_game_mat.m;
    float speed = g_cam.speed, turn_speed = g_cam.turn;  // the last ones set, or loaded by prefs_load()
    bool orbit = g_cam.orbit;
    int flight = g_cam.flight;
    g_cam = CamState{};  // velocity and look rates back to zero too
    g_cam.speed = speed;
    g_cam.turn = turn_speed;
    g_cam.flight = flight;
    g_cam.pos = {m[3][0], m[3][1], m[3][2]};
    set_look(g_cam, Vec3{m[2][0], m[2][1], m[2][2]});
    g_cam.fov = g_game_fov;
    g_cam_valid = true;
    if (orbit) camera_set_orbit(true);
    logf("camera: reset to %.2f %.2f %.2f yaw %.1f pitch %.1f fov %.1f", g_cam.pos.x, g_cam.pos.y, g_cam.pos.z,
         g_cam.yaw * 57.2958f, g_cam.pitch * 57.2958f, g_cam.fov * 57.2958f);
}

void camera_set_orbit(bool on) {
    CamState& c = g_cam;
    c.orbit = on;
    if (!on) return;
    c.flight = FLIGHT_DEFAULT;
    Vec3 p;
    if (player_position(&p)) {
        c.pivot = p + Vec3{0, 1.2f, 0};  // about chest height
        c.orbit_dist = len(c.pos - c.pivot);
        if (c.orbit_dist < 0.5f) c.orbit_dist = 0.5f;
        set_look(c, c.pivot - c.pos);
    } else {
        c.orbit_dist = 3.5f;
        c.pivot = c.pos + cam_forward(c) * c.orbit_dist;
    }
}

void camera_set_flight(int f) {
    CamState& c = g_cam;
    c.flight = f;
    c.vel = {0, 0, 0};
    c.yaw_rate = c.pitch_rate = 0;
    if (f == FLIGHT_DEFAULT) return;
    c.orbit = false;
    if (f != FLIGHT_SEAMOTH) return;
    c.roll = 0;  // the Seamoth keeps the horizon level
    if (c.pitch > 1.55f) c.pitch = 1.55f;
    if (c.pitch < -1.55f) c.pitch = -1.55f;
}

// While a shot has the picture, the game turns the left stick into a walking direction from the
// camera we hand it (the shot's), so an orbit made the character walk in circles. This is the
// stick turn that puts walking back on the game's own camera: stick (x right, y forward) relative
// to the game's view, re-expressed relative to the shot's view. Horizontal only.
static SRWLOCK g_stick_lock = SRWLOCK_INIT;
static float g_stick_map[4];  // [0] [1] / [2] [3]: x' = m0 x + m1 y, y' = m2 x + m3 y
static bool g_stick_valid;
static float g_walk_basis[8];  // level right and forward: the start's game camera, then the shot's (x, z each)
static void set_stick_map(const Mat4& game, const Mat4& shot) {
    auto flat = [](const float* r, float& x, float& z) {
        x = r[0];
        z = r[2];
        float l = sqrtf(x * x + z * z);
        if (l < 1e-4f) return false;
        x /= l;
        z /= l;
        return true;
    };
    float grx, grz, gfx, gfz, srx, srz, sfx, sfz;
    bool ok = flat(game.m[0], grx, grz) && flat(game.m[2], gfx, gfz) && flat(shot.m[0], srx, srz) && flat(shot.m[2], sfx, sfz);
    AcquireSRWLockExclusive(&g_stick_lock);
    g_stick_valid = ok;
    if (ok) {
        g_walk_basis[0] = grx; g_walk_basis[1] = grz; g_walk_basis[2] = gfx; g_walk_basis[3] = gfz;
        g_walk_basis[4] = srx; g_walk_basis[5] = srz; g_walk_basis[6] = sfx; g_walk_basis[7] = sfz;
        // World direction W = x * game_right + y * game_forward; x' = W . shot_right, y' = W . shot_forward.
        g_stick_map[0] = grx * srx + grz * srz;
        g_stick_map[1] = gfx * srx + gfz * srz;
        g_stick_map[2] = grx * sfx + grz * sfz;
        g_stick_map[3] = gfx * sfx + gfz * sfz;
    }
    ReleaseSRWLockExclusive(&g_stick_lock);
}
static void clear_stick_map() {
    AcquireSRWLockExclusive(&g_stick_lock);
    g_stick_valid = false;
    ReleaseSRWLockExclusive(&g_stick_lock);
}
// Where the game's pad reader can be hooked (spot.cpp), the walking direction is turned there, in
// the world, for the stick and the keys alike; the stick and keys are then left as they are.
bool camera_walk_turn(float* x, float* z) {
    AcquireSRWLockShared(&g_stick_lock);
    bool ok = g_stick_valid;
    if (ok) {
        const float* b = g_walk_basis;
        // The game turned the input by the shot's view: back into the input, then out by the start's view.
        float sx = *x * b[4] + *z * b[5], sy = *x * b[6] + *z * b[7];
        *x = sx * b[0] + sy * b[2];
        *z = sx * b[1] + sy * b[3];
    }
    ReleaseSRWLockShared(&g_stick_lock);
    return ok;
}
bool camera_stick_map(float out[4]) {
    if (spot_available()) return false;  // turned in the game's pad reader instead
    AcquireSRWLockShared(&g_stick_lock);
    bool ok = g_stick_valid;
    if (ok) memcpy(out, g_stick_map, sizeof g_stick_map);
    ReleaseSRWLockShared(&g_stick_lock);
    return ok;
}

// The game's camera when the shot started: walking goes by it for the whole shot. (The game's own
// camera swings round behind a walking character, so going by it each frame bent the path.)
static Mat4 g_walk_ref;
static bool g_have_ref;

static void __fastcall hk_publish(void* self, uint8_t* slot) {
    camera_lock();
    memcpy(&g_game_mat, slot, sizeof g_game_mat);
    g_seen_game_cam = true;
    g_game_fov = *(float*)(slot + SLOT_FOV);
    static int n_log;
    if (n_log < 6 && (g_photo_mode || n_log == 0) && n_log++ >= 0)
        logf("camera: game near %.5f far %.2f (photo mode %d)", *(float*)(slot + SLOT_NEAR), *(float*)(slot + SLOT_FAR),
             (int)g_photo_mode);
#ifdef PM_DEV
    {  // F10 steps the near value (0 = the game's own), for testing in game
        static const float steps[] = {0, 0.01f, 0.005f, 0.003f, 0.002f, 0.001f, 0.1f};
        static int idx = 3;
        static bool was;
        bool down = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
        if (down && !was) {
            idx = (idx + 1) % 7;
            g_pm_near = steps[idx];
            logf("camera: near now %g", g_pm_near);
        }
        was = down;
    }
#endif
    Key shot;
    const bool shot_on = shots_override(shot);
    if (shot_on) {  // a travelling shot is playing: it has the camera
        CamState c;
        c.pos = shot.pos;
        c.yaw = shot.yaw;
        c.pitch = shot.pitch;
        c.roll = shot.roll;
        Mat4 m;
        build(c, m);
        if (!g_have_ref) {
            g_walk_ref = g_game_mat;
            g_have_ref = true;
        }
        if (shots_steady_walk()) set_stick_map(g_walk_ref, m);
        else clear_stick_map();
        memcpy(slot, &m, sizeof m);
        *(float*)(slot + SLOT_FOV) = shot.fov;
    } else if ((g_photo_mode || g_locked) && g_cam_valid) {
        if (g_pm_near > 0) *(float*)(slot + SLOT_NEAR) = g_pm_near;
        if (g_pm_far > 0) *(float*)(slot + SLOT_FAR) = g_pm_far;
        Mat4 m;
        build(g_cam, m);
        memcpy(slot, &m, sizeof m);
        *(float*)(slot + SLOT_FOV) = g_cam.fov;
    }
    if (!shot_on) {
        clear_stick_map();
        g_have_ref = false;
    }
    camera_unlock();
    o_publish(self, slot);
}

bool camera_game_key(Key& out) {
    camera_lock();
    bool ok = g_seen_game_cam;
    if (ok && (g_photo_mode || g_locked) && g_cam_valid) {  // our camera is what's on screen
        out.pos = g_cam.pos;
        out.yaw = g_cam.yaw;
        out.pitch = g_cam.pitch;
        out.roll = g_cam.roll;
        out.fov = g_cam.fov;
    } else if (ok) {
        const float(*m)[4] = g_game_mat.m;
        out.pos = {m[3][0], m[3][1], m[3][2]};
        Basis b{{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[2][0], m[2][1], m[2][2]}};
        basis_angles(b, out.yaw, out.pitch, out.roll);
        out.fov = g_game_fov;
    }
    camera_unlock();
    return ok;
}

// ---- pattern scan over the game's code
uint8_t* find_pattern(const char* pat) {
    uint8_t bytes[128];
    bool wild[128];
    int n = 0;
    for (const char* p = pat; *p && n < 128;) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (p[0] == '?') { wild[n] = true; bytes[n++] = 0; p += (p[1] == '?') ? 2 : 1; continue; }
        char h[3] = {p[0], p[1], 0};
        wild[n] = false;
        bytes[n++] = (uint8_t)strtoul(h, nullptr, 16);
        p += 2;
    }
    uint8_t* base = (uint8_t*)game_base();
    auto* dos = (IMAGE_DOS_HEADER*)base;
    auto* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    // The first .text only: the second one is the protection's.
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (memcmp(sec->Name, ".text", 5) != 0) continue;
        uint8_t* s = base + sec->VirtualAddress;
        size_t n_sec = sec->Misc.VirtualSize;
        for (size_t k = 0; k + n <= n_sec; k++) {
            int j = 0;
            while (j < n && (wild[j] || s[k + j] == bytes[j])) j++;
            if (j == n) return s + k;
        }
        break;
    }
    return nullptr;
}

// Like find_pattern, but over every executable section (some of the current Steam build's code
// sits in the second one), stepping over memory that isn't readable.
uint8_t* find_pattern_any(const char* pat) {
    uint8_t bytes[128];
    bool wild[128];
    int n = 0;
    for (const char* p = pat; *p && n < 128;) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (p[0] == '?') { wild[n] = true; bytes[n++] = 0; p += (p[1] == '?') ? 2 : 1; continue; }
        char h[3] = {p[0], p[1], 0};
        wild[n] = false;
        bytes[n++] = (uint8_t)strtoul(h, nullptr, 16);
        p += 2;
    }
    uint8_t* base = (uint8_t*)game_base();
    auto* dos = (IMAGE_DOS_HEADER*)base;
    auto* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* s = base + sec->VirtualAddress;
        uint8_t* end = s + sec->Misc.VirtualSize;
        while (s < end) {
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery(s, &mi, sizeof mi)) break;
            uint8_t* rend = (uint8_t*)mi.BaseAddress + mi.RegionSize;
            if (rend > end) rend = end;
            bool ok = mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
            if (ok)
                for (uint8_t* k = s; k + n <= rend; k++) {
                    int j = 0;
                    while (j < n && (wild[j] || k[j] == bytes[j])) j++;
                    if (j == n) return k;
                }
            s = rend;
        }
    }
    return nullptr;
}

// ---- the move and turn speeds and the blur setting, kept between sessions in %LOCALAPPDATA%\ds2-freecam\camera.txt
static float g_speed_saved = CamState{}.speed, g_turn_saved = CamState{}.turn;  // what the file holds
static bool g_blur_saved = true;

static bool prefs_path(wchar_t* out, const wchar_t* ext) {
    if (!data_dir()[0]) return false;
    int n = _snwprintf(out, MAX_PATH, L"%lscamera%ls", data_dir(), ext);
    return n > 0 && n < MAX_PATH;
}

static void prefs_load() {
    wchar_t path[MAX_PATH];
    if (!prefs_path(path, L".txt")) return;
    FILE* f = _wfopen(path, L"r");
    if (!f) return;
    float speed = 0, turn = 0;
    int blur = 1;
    int n = fscanf(f, "speed %f turn %f blur %d", &speed, &turn, &blur);  // older files have fewer lines
    fclose(f);
    camera_lock();
    if (n >= 1 && speed >= SPEED_MIN && speed <= SPEED_MAX) g_cam.speed = g_speed_saved = speed;
    if (n >= 2 && turn >= TURN_MIN && turn <= TURN_MAX) g_cam.turn = g_turn_saved = turn;
    speed = g_cam.speed;
    turn = g_cam.turn;
    if (n >= 3) blur_set(g_blur_saved = blur != 0);
    camera_unlock();
    logf("camera: from last time (%d read): move %.2f m/s, turn %.0f%%, blur %d", n, speed, turn * 100, (int)blur_on());
}

static void prefs_save(float speed, float turn, bool blur) {
    g_speed_saved = speed;  // also when it fails: tried once per change, not every frame
    g_turn_saved = turn;
    g_blur_saved = blur;
    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    if (!prefs_path(path, L".txt") || !prefs_path(tmp, L".txt.tmp")) return;
    FILE* f = _wfopen(tmp, L"w");
    bool ok = f && fprintf(f, "speed %.3f\nturn %.3f\nblur %d\n", speed, turn, (int)blur) > 0;
    if (f) ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) logf("camera: could not write camera.txt");
}

// Saves changed settings once the speeds have stayed put for half a second, or when the free camera closes.
static void prefs_frame(float speed, float turn, bool changed, bool on, float dt) {
    static float last_speed, last_turn, still;
    if (speed != last_speed || turn != last_turn) {
        last_speed = speed;
        last_turn = turn;
        still = 0;
    } else {
        still += dt;
    }
    if (changed && (!on || still >= 0.5f)) prefs_save(speed, turn, blur_on());
}

void game_manager_find() {
    if (g_gmi) return;
    // mov rax,[rip+GameManagerImp]; mov rax,[rax+0xD0] (the PlayerCtrl)
    if (uint8_t* g = find_pattern("48 8B 05 ?? ?? ?? ?? 48 8B 80 D0 00 00 00")) {
        g_gmi = (uintptr_t*)(g + 7 + *(int32_t*)(g + 3));
        logf("camera: GameManagerImp at rva %llx", (unsigned long long)((uint8_t*)g_gmi - (uint8_t*)game_base()));
    } else {
        logf("camera: GameManagerImp not found: orbit circles the point ahead instead");
    }
}

void camera_init() {
    prefs_load();
    game_manager_find();
    // mov rcx,[rip+x]; call publish; cmp dword [rdi+0x48], 2
    uint8_t* site = find_pattern("48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 7F 48 02");
    if (!site) {
        logf("camera: CameraManager update not found (unknown game version?)");
        return;
    }
    uint8_t* call = site + 7;
    void* target = call + 5 + *(int32_t*)(call + 1);
    logf("camera: publish call at rva %llx -> rva %llx", (unsigned long long)(call - (uint8_t*)game_base()),
         (unsigned long long)((uint8_t*)target - (uint8_t*)game_base()));
    if (MH_CreateHook(target, (void*)hk_publish, (void**)&o_publish) != MH_OK || MH_EnableHook(target) != MH_OK) {
        logf("camera: hook failed");
        return;
    }
    g_hooked = true;
}

// The sticks, once per frame on the render thread.
void camera_frame(const Pad& real_pad, float dt) {
    static bool was_on;
    // While a shot plays, the sticks are the shot's (free pan): ours waits where it was.
    const Pad pad = shots_playing() ? Pad{} : real_pad;
    camera_lock();
    if (g_photo_mode && !was_on) camera_reset();
    was_on = g_photo_mode;
    if (g_photo_mode && g_cam_valid) {
        CamState& c = g_cam;
        const float look = 1.8f * c.turn;  // rad/s at full stick; the mouse goes through it too
        float zoom = c.fov / 0.7679f;      // aim slower when zoomed in
        float mult = 1.0f + 3.0f * (shots_menu_open() ? 0 : pad.fast) - 0.75f * pad.slow;  // (B closes the shot menu)
        float s = c.speed * mult * dt;
        float rise = pad.rise;
        if (c.orbit) {
            // Right stick and left stick X circle the pivot; left stick Y moves in and
            // out; RT/LT move the pivot up and down in the view (the camera with it).
            c.yaw += (pad.rx + pad.lx) * look * dt;
            c.pitch += pad.ry * look * dt;
            if (c.pitch > 1.5f) c.pitch = 1.5f;
            if (c.pitch < -1.5f) c.pitch = -1.5f;
            c.orbit_dist *= expf(-pad.ly * 0.9f * mult * dt);  // in and out by proportion: fine up close
            if (c.orbit_dist < 0.3f) c.orbit_dist = 0.3f;
            if (c.orbit_dist > 200.0f) c.orbit_dist = 200.0f;
            c.pivot = c.pivot + view_up(c.yaw, c.pitch) * (rise * s);
            c.pos = c.pivot - cam_forward(c) * c.orbit_dist;
        } else if (c.flight == FLIGHT_6DOF) {
            // Descent-style: everything relative to the view, no fixed horizon. Right stick
            // turns about the camera's own up and right axes, LT/RT roll about the view,
            // left stick flies along the view and strafes along the camera's right.
            Basis b = basis(c);
            float bank = -rise;  // RT: right side down
            turn(b.f, b.r, pad.rx * look * zoom * dt);
            turn(b.f, b.u, pad.ry * look * zoom * dt);
            turn(b.r, b.u, bank * 1.2f * dt);
            set_basis(c, b);
            b = basis(c);  // re-squared from the angles, so rounding never builds up
            c.pos = c.pos + b.f * (pad.ly * s) + b.r * (pad.lx * s);
        } else if (c.flight == FLIGHT_SEAMOTH) {
            // Subnautica's Seamoth: flies where it looks (pitch included) and strafes,
            // RT/LT move up and down in the view, the horizon stays level. It speeds up smoothly, glides
            // on after you let go and the water's drag slows it; the look lags slightly.
            c.yaw_rate = ease_to(c.yaw_rate, pad.rx * look * zoom, SEAMOTH_LOOK_TAU, dt);
            c.pitch_rate = ease_to(c.pitch_rate, pad.ry * look * zoom, SEAMOTH_LOOK_TAU, dt);
            c.yaw += c.yaw_rate * dt;
            c.pitch += c.pitch_rate * dt;
            if (c.pitch > 1.55f) { c.pitch = 1.55f; c.pitch_rate = 0; }
            if (c.pitch < -1.55f) { c.pitch = -1.55f; c.pitch_rate = 0; }
            float top = c.speed * mult;
            Vec3 want = (cam_forward(c) * pad.ly + yaw_right(c.yaw) * pad.lx + view_up(c.yaw, c.pitch) * rise) * top;
            float wl = len(want);
            if (wl > top) want = want * (top / wl);  // diagonals aren't faster
            seamoth_step(c.pos, c.vel, want, top, dt);
        } else {
            c.yaw += pad.rx * look * zoom * dt;
            c.pitch += pad.ry * look * zoom * dt;
            if (c.pitch > 1.55f) c.pitch = 1.55f;
            if (c.pitch < -1.55f) c.pitch = -1.55f;
            // Up and down follow the view, not the world, so a top-down picture slides up and down.
            c.pos = c.pos + cam_forward(c) * (pad.ly * s) + yaw_right(c.yaw) * (pad.lx * s) +
                    view_up(c.yaw, c.pitch) * (rise * s);
        }
        if (c.yaw > 3.14159265f) c.yaw -= 6.2831853f;
        if (c.yaw < -3.14159265f) c.yaw += 6.2831853f;
    }
    float speed = g_cam.speed, turn_speed = g_cam.turn;
    bool changed = speed != g_speed_saved || turn_speed != g_turn_saved || blur_on() != g_blur_saved;  // under the lock: camera_init may be loading it
    camera_unlock();
    prefs_frame(speed, turn_speed, changed, g_photo_mode || ui_panel_open(), dt);
}

}  // namespace pm
