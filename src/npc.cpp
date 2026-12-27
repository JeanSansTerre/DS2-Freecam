// Play as the nearest NPC: the game's own NPC walks as the left stick says, while the player's
// character is hidden and brought along, so that the camera and the map's loading follow.
//
// Read in the Scholar 1.03 exe:
// - GameManagerImp+0x50 -> +0x10 is the character in control, normally the player. Any other gets
//   no pad when it isn't that one: with an NPC there, the player's character stands still, and the
//   NPC's operator (EnemyOperator, character+0xE8) turns that NPC's thinking off. The game would
//   then pass the pad to the NPC, but that function is empty in the released game: we do that part.
// - The NPC's AI object (operator+0xC0 -> +0x20) holds a virtual controller (+0x40): a word of
//   buttons, and the walking and facing directions. Its update runs each frame, and what it leaves
//   there is then done. Ours goes in just after. Directions also go to the operator's input (+0x30).
// - The buttons include the end of a non-combat action: what makes an NPC leave their idle pose.
// - GameManagerImp+0x28 -> +0x18 counts the reasons for no AI to think (the game's cutscenes use it).
// - A character's requests (+0xC8) are done and cleared each frame: +0xFC bit 0 "go to the position
//   at +0", bit 1 "face the direction at +0x10", bit 17 run.
// - Character+0xB8 -> +0x628 counts reasons to walk through other characters (still on the ground).
// - Character+0xD0 -> +0: bit 1 can't be killed, bit 2 takes no damage.
//
// Only NPCs with a body of their own can be played. Those dressed like a player (Carhillion, the
// Forlorn...) have a player's operator, which never asks who is in control.
//
// They never attack here, take no damage, and nobody else thinks meanwhile, so nothing can turn
// anyone hostile. Letting go puts them, and the player, back where they were.
//
// The render thread says what's wanted; everything is done on the game thread, in the player's own
// physics update, so nothing changes under the game's feet.
#include "npcmath.h"
#include "camera.h"
#include "shots.h"
#include "imgui.h"
#include "MinHook.h"
#include <stdio.h>
#include <string.h>

namespace pm {

static const float REACH = 15;       // metres: how near an NPC must be to be played
static const float RANGE = 80;       // metres from their place: the same map stays loaded
static const float SETTLE_TIME = 1.5f;  // seconds everyone is still protected after letting go
static const float HOLD_TIME = 0.5f;    // of which held in place

static const int BTN_CANCEL_STARTUP = 1, BTN_END_NON_COMBAT = 8;
static const uint32_t REQ_POS = 1, REQ_DIR = 2, REQ_RUN = 0x20000;
static const uint32_t PROTECT = 2 | 4;
static const int KIND_NPC = 10, KIND_NPC2 = 11;  // character+0x54, set where "NPC_c..." is named

// The game's functions.
typedef void(__fastcall* AiUpdateFn)(uint8_t* ai, float* dt);
typedef void(__fastcall* ProxyFn)(uint8_t* proxy, float* dt);
typedef void(__fastcall* AiStopFn)(uint8_t* mgr, uint8_t stop);
static AiUpdateFn o_ai;
static ProxyFn o_proxy;
static AiStopFn g_ai_stop;
static uint8_t *g_ai_update, *g_op_update;  // where they are, to recognise objects by
static bool g_found;

// Wanted: the render thread sets it, the game thread clears it when it can't be (or can't go on).
static volatile LONG g_want;
enum State { OFF, PLAYING, SETTLING };
static volatile LONG g_state;  // game thread writes

// What the stick asks for, from the render thread.
static volatile float g_walk_x, g_walk_z;
static volatile bool g_run;

enum Note { NOTE_NONE, NOTE_PLAYING, NOTE_BACK, NOTE_NOBODY, NOTE_DRESSED, NOTE_LOST, NOTE_FAR, NOTE_FELL, NOTE_WAIT };
static volatile LONG g_note;  // game thread sets, render thread shows and clears
static volatile LONG g_note_id;

// The game thread's own.
struct Session {
    uint8_t *player, *npc, *slot, *ai_mgr;
    int id;
    Vec3 npc_pos, npc_dir, player_pos, player_dir;
    uint32_t npc_protect, player_protect;  // the bits we set
    uint8_t npc_mode;
    Vec3 facing;
    FallWatch fall;
    float t, settle, pushed, stuck_x, stuck_z, far_note;
    bool lost;
};
static Session S;
static uint8_t* volatile g_npc;  // the one the hooks act for

static bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!p || !VirtualQuery(p, &mi, sizeof mi)) return false;
    if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return (uintptr_t)p + n <= (uintptr_t)mi.BaseAddress + mi.RegionSize;
}
static uint8_t* deref(uint8_t* p, size_t off) {
    if (!p || !readable(p + off, 8)) return nullptr;
    return *(uint8_t**)(p + off);
}
static uint8_t* gmi() {
    uintptr_t* g = game_manager_ptr();
    return g ? *(uint8_t**)g : nullptr;
}

static Vec3 get3(const uint8_t* p) { return {((float*)p)[0], ((float*)p)[1], ((float*)p)[2]}; }
static void put3(uint8_t* p, Vec3 v, float w) {
    float f[4] = {v.x, v.y, v.z, w};
    memcpy(p, f, sizeof f);
}
static Vec3 position(uint8_t* chr) { return get3(chr + 0x90); }
static Vec3 facing(uint8_t* chr) { return get3(chr + 0x80); }

// By the first digits: the rest is where they are met (the names are Paramdex's EnemyParam list's).
const char* npc_short_name(int id) {
    static const struct { int id; const char* name; } NAMES[] = {
        {694, "Forlorn"}, {695, "Forlorn"}, {700, "Emerald Herald"}, {701, "Emerald Herald"}, {703, "Nashandra"},
        {704, "Gilligan"}, {721, "Wellager"}, {723, "Milibeth"}, {724, "Drummond"}, {725, "Grandahl"}, {726, "Gavlan"},
        {741, "Saulden"}, {742, "Creighton"}, {743, "Benhart"}, {744, "Pate"}, {751, "Cale"}, {752, "Lucatiel"},
        {753, "Bell Keeper"}, {754, "Melentia"}, {760, "Milfanito"}, {761, "Maughlin"}, {762, "Chloanne"},
        {763, "Rosabeth"}, {766, "Carhillion"}, {768, "Straid"}, {769, "Licia"}, {770, "Felkin"}, {771, "Navlaan"},
        {772, "Magerold"}, {776, "Ornifex"}, {777, "Shalquoir"}, {783, "Titchy Gren"}, {784, "Cromwell"},
        {785, "Targray"}, {786, "Dyna & Tillo"},
    };
    if (id / 100 == 7640) return "Lenigrast";
    if (id / 100 == 7643) return "McDuff";
    if (id / 1000 == 705) return id / 100 == 7050 || id / 100 == 7055 ? "Strowen" : id / 100 == 7053 || id / 100 == 7058 ? "Griant" : "Morrel";
    for (const auto& n : NAMES)
        if (id / 1000 == n.id) return n.name;
    return nullptr;
}
static const char* npc_name(int id) {
    const char* n = npc_short_name(id);
    if (n && !strcmp(n, "Emerald Herald")) return "the Emerald Herald";
    if (n && !strcmp(n, "Forlorn")) return "the Forlorn";
    return n;
}

static void note(Note n, int id = 0) {
    g_note_id = id;
    InterlockedExchange(&g_note, n);
}

// ---- who can be played

// The parts of a character we write to are all there.
static bool whole(uint8_t* chr) {
    return readable(chr, 0x150) && readable(deref(chr, 0xB8), 0x630) && readable(deref(chr, 0xC8), 0x100) &&
           readable(deref(chr, 0xD0), 0x14);
}
// The AI object of an NPC with a body of their own (null: another kind of character).
static uint8_t* ai_of(uint8_t* chr) {
    uint8_t* op = deref(chr, 0xE8);
    if (deref(deref(op, 0), 0x10) != g_op_update) return nullptr;
    uint8_t* ai = deref(deref(op, 0xC0), 0x20);
    if (deref(deref(ai, 0), 0x20) != g_ai_update || deref(ai, 0x38) != chr) return nullptr;
    return readable(deref(ai, 0x40), 0x68) && readable(op + 0x30, 0x90) ? ai : nullptr;
}

template <class F> static void each_character(F f) {
    uint8_t* m = deref(gmi(), 0x18);
    if (!m || !readable(m + 0x50, 0x2B0)) return;
    for (int i = 0; i < 0x50 + 6; i++)  // two arrays, one after the other
        if (uint8_t* c = *(uint8_t**)(m + 0x50 + 8 * i))
            if (f(c)) return;
}
static bool present(uint8_t* chr) {
    bool found = false;
    each_character([&](uint8_t* c) { return found = c == chr; });
    return found;
}

static uint8_t* nearest(uint8_t* player, bool* dressed) {
    Vec3 me = position(player);
    uint8_t* best = nullptr;
    float best_d = REACH;
    *dressed = false;
    each_character([&](uint8_t* c) {
        if (c == player || !readable(c, 0x150)) return false;
        int kind = (int8_t)c[0x54], id = *(int*)(c + 0x28);
        if (kind != KIND_NPC && kind != KIND_NPC2) return false;
        float d = len(position(c) - me);
        if (!(d < REACH)) return false;
        uint8_t* ai = whole(c) ? ai_of(c) : nullptr;
        logf("npc: near: kind %d id %d at %.1f m%s", kind, id, d, ai ? "" : ", not one that can be played");
        if (!ai) *dressed = true;
        else if (d < best_d) { best = c; best_d = d; }
        return false;
    });
    return best;
}

// For npcpose.cpp: anyone near with a body, NPCs before others (enemies, phantoms).
bool npc_present(uint8_t* chr) { return chr && present(chr); }
uint8_t* npc_near(uint8_t* player, float reach, int* id) {
    Vec3 me = position(player);
    uint8_t* best = nullptr;
    float best_d = 1e9f;
    each_character([&](uint8_t* c) {
        if (c == player || !readable(c, 0x150)) return false;
        float d = len(position(c) - me);
        if (!(d < reach)) return false;
        int kind = (int8_t)c[0x54], cid = *(int*)(c + 0x28);
        logf("npc: near: kind %d id %d at %.1f m", kind, cid, d);
        bool npc = kind == KIND_NPC || kind == KIND_NPC2 || npc_short_name(cid);
        if (!npc) d += 1000;
        if (d < best_d) { best = c; best_d = d; }
        return false;
    });
    if (best) *id = *(int*)(best + 0x28);
    return best;
}

// ---- starting and stopping (game thread)

static uint32_t protect(uint8_t* chr) {
    uint32_t* f = (uint32_t*)deref(chr, 0xD0);
    uint32_t added = PROTECT & ~*f;
    *f |= PROTECT;
    return added;
}
static void unprotect(uint8_t* chr, uint32_t added) { *(uint32_t*)deref(chr, 0xD0) &= ~added; }
static int32_t* ghost(uint8_t* chr) { return (int32_t*)(deref(chr, 0xB8) + 0x628); }

// Before the character's physics update: be there by the end of it.
static void send_to(uint8_t* chr, Vec3 pos, const Vec3* dir) {
    uint8_t* r = deref(chr, 0xC8);
    put3(r, pos, 1);
    *(uint32_t*)(r + 0xFC) |= REQ_POS;
    if (!dir) return;
    put3(r + 0x10, *dir, 0);
    *(uint32_t*)(r + 0xFC) |= REQ_DIR;
}

static void start(uint8_t* player) {
    uint8_t *slot = deref(gmi(), 0x50), *mgr = deref(gmi(), 0x28);
    bool dressed = false;
    uint8_t* npc = whole(player) && readable(slot, 0x18) && readable(mgr, 0x20) ? nearest(player, &dressed) : nullptr;
    if (!npc || *(uint8_t**)(slot + 0x10) != player) {  // somebody else in control: a cutscene, or DebugManager's Switch
        logf("npc: %s", npc ? "the player isn't in control right now" : dressed ? "only NPCs dressed like a player here" : "nobody near");
        note(npc ? NOTE_WAIT : dressed ? NOTE_DRESSED : NOTE_NOBODY);
        g_want = 0;
        return;
    }
    S = Session{};
    S.player = player;
    S.npc = npc;
    S.slot = slot;
    S.ai_mgr = mgr;
    S.id = *(int*)(npc + 0x28);
    S.npc_pos = position(npc);
    S.npc_dir = S.facing = facing(npc);
    S.player_pos = position(player);
    S.player_dir = facing(player);
    S.fall.reset(S.npc_pos);
    S.stuck_x = S.npc_pos.x;
    S.stuck_z = S.npc_pos.z;
    S.npc_protect = protect(npc);
    S.player_protect = protect(player);
    uint8_t* mode = deref(npc, 0xD0) + 0x12;
    S.npc_mode = *mode;
    *mode = 0;  // turns where they walk, instead of side-stepping
    ++*ghost(player);
    g_ai_stop(mgr, 1);
    *(uint8_t**)(slot + 0x10) = npc;
    g_npc = npc;
    g_state = PLAYING;
    logf("npc: playing as id %d, kind %d, at %.2f %.2f %.2f, mode %d, protection added %x/%x", S.id, (int8_t)npc[0x54],
         S.npc_pos.x, S.npc_pos.y, S.npc_pos.z, S.npc_mode, S.npc_protect, S.player_protect);
    note(NOTE_PLAYING, S.id);
}

// The player has control again. The NPC and the player go back to their places, and stay
// protected a little longer.
static void let_go(uint8_t* player) {
    bool same_player = player == S.player;
    S.lost = !present(S.npc) || *(int*)(S.npc + 0x28) != S.id || !whole(S.npc);
    if (readable(S.slot, 0x18) && deref(gmi(), 0x50) == S.slot && *(uint8_t**)(S.slot + 0x10) == S.npc)
        *(uint8_t**)(S.slot + 0x10) = player;
    if (!same_player) S.player = nullptr;
    if (S.lost) g_npc = nullptr;
    S.settle = 0;
    g_want = 0;
    g_state = SETTLING;
    logf("npc: letting go%s%s after %.1f s", S.lost ? ", the NPC is gone" : "", same_player ? "" : ", another player character", S.t);
    note(S.lost ? NOTE_LOST : NOTE_BACK);
}

static void finish() {
    if (S.player) {
        unprotect(S.player, S.player_protect);
        if (*ghost(S.player) > 0) --*ghost(S.player);
    }
    if (!S.lost && present(S.npc) && whole(S.npc)) {
        unprotect(S.npc, S.npc_protect);
        deref(S.npc, 0xD0)[0x12] = S.npc_mode;
        Vec3 p = position(S.npc);
        logf("npc: back at %.2f %.2f %.2f, %.2f m from their place", p.x, p.y, p.z, len(p - S.npc_pos));
    }
    if (deref(gmi(), 0x28) == S.ai_mgr && *(int32_t*)(S.ai_mgr + 0x18) > 0) g_ai_stop(S.ai_mgr, 0);
    g_npc = nullptr;
    g_state = OFF;
}

// The player's physics update, each frame the world runs.
static void player_tick(uint8_t* player, float dt) {
    if (g_state == OFF) {
        if (g_want) start(player);
    } else if (g_state == PLAYING) {
        S.t += dt;
        // (The game empties the slot when the character in it goes.)
        if (!g_want || player != S.player || *(uint8_t**)(S.slot + 0x10) != S.npc || !present(S.npc)) let_go(player);
        else send_to(player, position(S.npc), nullptr);
    }
    if (g_state == SETTLING) {
        S.settle += dt;
        if (S.player && player != S.player) S.player = nullptr;
        if (S.player && !S.lost && S.settle < HOLD_TIME) send_to(player, S.player_pos, &S.player_dir);
        if (S.settle >= SETTLE_TIME) finish();
    }
}

static void npc_tick(uint8_t* npc, float dt) {
    if (g_state == SETTLING) {
        if (S.settle < HOLD_TIME) send_to(npc, S.npc_pos, &S.npc_dir);
    } else if (S.fall.frame(position(npc), dt)) {
        logf("npc: falling, back to %.2f %.2f %.2f", S.fall.safe.x, S.fall.safe.y, S.fall.safe.z);
        send_to(npc, S.fall.safe, nullptr);
        S.fall.reset(S.fall.safe);
        note(NOTE_FELL);
    }
}

static void __fastcall hk_proxy(uint8_t* proxy, float* dt) {
    uint8_t* chr = proxy ? *(uint8_t**)(proxy + 8) : nullptr;
    if (chr && (g_want || g_state != OFF)) {
        uint8_t* g = gmi();
        float t = dt && *dt > 0 && *dt < 0.25f ? *dt : 1 / 60.0f;
        if (g && chr == *(uint8_t**)(g + 0xD0)) player_tick(chr, t);
        else if (chr == g_npc) npc_tick(chr, t);
    }
    o_proxy(proxy, dt);
}

// ---- the stick, as the NPC's own controller

static void drive(uint8_t* ai, float dt) {
    uint8_t *npc = S.npc, *pad = *(uint8_t**)(ai + 0x40), *input = *(uint8_t**)(npc + 0xE8) + 0x30;
    Vec3 pos = position(npc);
    bool held;
    Vec3 walk = npc_leash({g_walk_x, 0, g_walk_z}, pos, S.npc_pos, RANGE, &held);
    S.far_note -= dt;
    if (held && S.far_note <= 0) {
        note(NOTE_FAR);
        S.far_note = 5;
    }
    float push = len(walk);
    if (push > 0.05f) S.facing = walk * (1 / push);

    // Out of the idle pose: at the start, and whenever they're asked to walk and don't. Pressed
    // for a moment at a time, as the game's scripts do.
    uint32_t buttons = 0;
    bool pulse = fmodf(S.t, 0.5f) < 0.25f;
    if (push > 0.3f && len(Vec3{pos.x - S.stuck_x, 0, pos.z - S.stuck_z}) < 0.3f) {
        S.pushed += dt;
    } else {
        S.pushed = 0;
        S.stuck_x = pos.x;
        S.stuck_z = pos.z;
    }
    if (pulse && (S.t < 1 || (S.pushed > 0.5f && S.pushed < 4))) buttons |= 1u << BTN_END_NON_COMBAT;
    if (pulse && S.pushed > 1.5f && S.pushed < 4) buttons |= 1u << BTN_CANCEL_STARTUP;
    static float logged;
    if (S.pushed > 4 && S.t > logged + 10) logf("npc: id %d doesn't walk (a wall, or no walk of their own)", S.id);
    if (S.pushed > 4 || S.t < logged) logged = S.t;

    *(uint32_t*)pad = buttons;
    put3(pad + 0x10, walk, 0);
    put3(pad + 0x20, S.facing, 0);
    put3(input + 0x20, walk, 0);
    put3(input + 0x40, S.facing, 0);
    put3(input + 0x50, walk, 0);
    if (g_run && push > 0.3f) *(uint32_t*)(*(uint8_t**)(npc + 0xC8) + 0xFC) |= REQ_RUN;
}

static void __fastcall hk_ai(uint8_t* ai, float* dt) {
    o_ai(ai, dt);
    uint8_t* npc = g_npc;
    if (npc && g_state == PLAYING && ai && *(uint8_t**)(ai + 0x38) == npc)
        drive(ai, dt && *dt > 0 && *dt < 0.25f ? *dt : 1 / 60.0f);
}

void npc_init() {
    uint8_t* ai = find_pattern("48 89 5C 24 08 57 48 83 EC 20 F6 41 5E 01 48 8B FA 48 8B D9 74 ?? 80 B9 C0 02 00 00 00 77");
    uint8_t* proxy = find_pattern("4C 8B DC 55 56 49 8D 6B E8 48 81 EC 08 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 D0 "
                                  "49 89 7B 18 4D 89 73 20 4D 89 7B E8 41 0F 29 73 D8 41 0F 29 7B C8 48 8B F1 48 8B 49 08");
    uint8_t* stop = find_pattern("48 83 EC 28 84 D2 75 3B FF 49 18 8B 41 18 48 89 5C 24 20 48 8B 59 10");
    uint8_t* op = find_pattern("48 89 6C 24 18 48 89 74 24 20 41 56 48 83 EC 60 48 8B 41 08 48 8B F1 48 8B EA 48 8B 88 90 03 00 00 "
                               "32 D2 48 85 C9 74 07 83 79 60 00 0F 95 C2");
    uint8_t* layer = find_pattern("48 8B 82 C0 00 00 00 41 83 B8 2C 06 00 00 00");  // (checks the layout of character+0xB8)
    if (!ai || !proxy || !stop || !op || !layer || !game_manager_ptr()) {
        logf("npc: not found (%d %d %d %d %d): unknown game version?", !!ai, !!proxy, !!stop, !!op, !!layer);
        return;
    }
    g_ai_stop = (AiStopFn)stop;
    g_ai_update = ai;
    g_op_update = op;
    if (MH_CreateHook(ai, (void*)hk_ai, (void**)&o_ai) != MH_OK || MH_CreateHook(proxy, (void*)hk_proxy, (void**)&o_proxy) != MH_OK ||
        MH_EnableHook(ai) != MH_OK || MH_EnableHook(proxy) != MH_OK) {
        logf("npc: hook FAILED");
        return;
    }
    g_found = true;
    logf("npc: ready (AI update at rva %llx, physics update at rva %llx)", (unsigned long long)(ai - (uint8_t*)game_base()),
         (unsigned long long)(proxy - (uint8_t*)game_base()));
}

// ---- render thread

bool npc_available() { return g_found; }
bool npc_on() { return g_want || g_state == PLAYING; }

void npc_set(bool on) {
    if (!g_found || (on && !freecam_in_world())) return;
    if (on && g_state != OFF) return;  // still putting the last one back
    g_want = on;
}

// The game's action (talk, open...) and item buttons: they'd be the hidden player's.
void npc_hide_from_game(WORD* buttons) {
    if (g_state == PLAYING) *buttons &= ~(XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X);
}

static bool g_hid;       // the player was hidden for this
static char g_text[160];
static float g_text_t;

static void show_player_again() {
    if (g_hid) hide_set(false);
    g_hid = false;
}

void npc_frame(const Pad& pad, float dt) {
    if (g_text_t > 0) g_text_t -= dt;
    if (!g_found) return;
    if (g_want && g_state == PLAYING && !freecam_in_world()) g_want = 0;  // a loading screen

    static bool was_playing;
    bool playing = g_state == PLAYING;
    if (playing && !was_playing && !hide_on()) {
        hide_set(true);
        g_hid = true;
    }
    if (!playing && was_playing) show_player_again();
    was_playing = playing;

    float lx = pad.lx, ly = pad.ly;
    bool run = (pad.buttons & XINPUT_GAMEPAD_B) != 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (playing && pid == GetCurrentProcessId()) {
        auto down = [](UINT vk) { return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; };
        lx += (float)down(key_at(SC_D)) - (float)down(key_at(SC_A));
        ly += (float)down(key_at(SC_W)) - (float)down(key_at(SC_S));
        run |= down(VK_SPACE);
    }
    // The stick is somebody else's: the free camera's, the settings' or the shot menu's.
    if (!playing || g_photo_mode || ui_panel_open() || shots_menu_open()) lx = ly = 0;
    Key cam;
    Vec3 walk{0, 0, 0};
    if ((lx || ly) && camera_game_key(cam)) walk = npc_walk(cam.yaw, lx, ly);
    g_walk_x = walk.x;
    g_walk_z = walk.z;
    g_run = run;

    Note n = (Note)InterlockedExchange(&g_note, NOTE_NONE);
    if (n == NOTE_NONE) return;
    const char* who = npc_name(g_note_id);
    const char* s = "";
    switch (n) {
    case NOTE_PLAYING:
        snprintf(g_text, sizeof g_text, "Playing as %s   (left stick: walk, B: run)", who ? who : "this NPC");
        break;
    case NOTE_BACK: s = "You are yourself again"; break;
    case NOTE_NOBODY: s = "No NPC near enough: stand next to them"; break;
    case NOTE_DRESSED: s = "This NPC is made like a player character: they can't be played"; break;
    case NOTE_LOST: s = "The NPC is gone: you are yourself again"; break;
    case NOTE_FAR: s = "That's as far as they can go"; break;
    case NOTE_FELL: s = "They were falling: back on the ground"; break;
    case NOTE_WAIT: s = "Not right now: you aren't in control of your character"; break;
    default: break;
    }
    if (*s) snprintf(g_text, sizeof g_text, "%s", s);
    g_text_t = 4;
}

// The app is closed: the game thread puts everything back at its next frame.
void npc_off() {
    g_want = 0;
    g_walk_x = g_walk_z = 0;
    g_hid = false;  // (hide_off shows the player)
    g_text_t = 0;
}

void npc_draw(float px, float py, float pw) {
    if (g_text_t <= 0) return;
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 110), ImGuiCond_Always, ImVec2(0.5f, 0));  // under hide.cpp's
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Playing as", nullptr, fl)) ImGui::TextUnformatted(g_text);
    ImGui::End();
}

}  // namespace pm
