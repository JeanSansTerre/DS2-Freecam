// Travelling shots: mark two camera positions, A and B, from wherever the game's camera is
// (DebugManager's free camera, its fixed camera, or the normal one), and fly from A to B
// in a straight line at a set speed. The view turns from A's to B's, or the right stick
// turns it, or it keeps A's.
//
// Keyboard: F5 sets A, F6 sets B, F7 plays the shot once and goes straight back to the normal
// view, F8 plays it over and over until pressed again (either key stops a shot that's playing),
// F9 opens the shot menu (arrow keys or D-pad pick and change a row, F9 or Backspace closes it).
// Pad: hold R3, then D-pad left sets A, right sets B, up plays once (or stops), down opens
// the menu, whose "Play looping" row starts a loop from the pad. The right
// stick turns the view in the "Right stick" pan mode.
//
// While a shot plays, its camera replaces the game's in the camera hook (camera.cpp). At the
// end it holds on B until you stop it, so a recording can end cleanly.
#include "shots.h"
#include "camera.h"
#include "imgui.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace pm {

static SRWLOCK g_lock = SRWLOCK_INIT;
struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
};

static Key g_a, g_b;
static bool g_has_a, g_has_b;
static float g_speed = 1.5f;  // m/s
static int g_pan = PAN_AUTO;
static bool g_ease = true;
static volatile bool g_playing;
static Path g_path;           // straight, curve or orbit, and their settings
static Vec3 g_a_rel;          // Orbit me: A relative to the character's chest when A was set
static bool g_has_rel;
static bool g_loop;           // F8: start again from A at the end, until stopped
static float g_t;             // seconds into the shot
static float g_pan_yaw, g_pan_pitch;
static bool g_menu;
static int g_row;
static volatile bool g_chord;    // R3 is held with the D-pad: keep the D-pad from the game
static volatile bool g_r3_used;  // this R3 hold did a shot action: don't lock on when it's let go
static char g_toast[96];
static float g_toast_t;

static void toast(const char* s) {
    snprintf(g_toast, sizeof g_toast, "%s", s);
    g_toast_t = 2.0f;
    logf("shots: %s", s);
}

static bool chest(Vec3* out) {
    Vec3 f;
    if (!camera_player_pos(&f)) return false;
    *out = f + Vec3{0, 1.2f, 0};
    return true;
}
// The orbit's centre and start now (for Orbit me they follow the character).
static void orbit_now(Vec3* start, Vec3* centre) {
    *start = g_a.pos;
    *centre = g_b.pos;
    if (g_path.kind == KIND_ORBIT_ME) {
        Vec3 c;
        if (chest(&c) && g_has_rel) {
            *centre = c;
            *start = c + g_a_rel;
        } else {
            *centre = g_a.pos + Vec3{0, 0, 3};
        }
    }
}
static float duration_now() {
    Vec3 st, ce;
    orbit_now(&st, &ce);
    Key a = g_a;
    a.pos = st;
    return path_duration(g_path, a, g_b, ce, g_speed);
}
static bool needs_b() { return g_path.kind != KIND_ORBIT_ME; }

// Walking row: Steady (the stick turned back, the keys rounded to 8 directions), Follows the shot, or On the spot
// (spot.cpp: the character walks by itself without leaving its place, as fast as the Pace row says).
// (A Steady, smooth keys test, the keys through the pad's stick, jittered in game and was taken out.)
enum Walk { WALK_STEADY, WALK_FOLLOW, WALK_SPOT, WALK_COUNT };
static const char* const WALK_NAMES[WALK_COUNT] = {"Steady", "Follows the shot", "On the spot"};
static volatile int g_walk = WALK_STEADY;
static volatile int g_pace = 10;  // tenths of a full run
bool shots_steady_walk() { return g_walk != WALK_FOLLOW; }
bool shots_on_spot(float* pace) {
    *pace = g_pace / 10.0f;
    return g_walk == WALK_SPOT && g_playing;
}
bool shots_menu_open() { return g_menu; }
bool shots_playing() {
    Lock l;
    return g_playing;
}
void shots_menu_close() { g_menu = false; }
void shots_r3_used() { g_r3_used = true; }

// R3 + D-pad is the shots' pad chord. R3 is also the game's lock-on, so the game doesn't see
// R3 while it's held; let go without a D-pad press and the game gets a short R3 tap then
// (lock-on comes on release instead of on press). Game thread, from the xinput filter.
bool shots_hide_from_game(DWORD user, WORD* buttons) {
    // Per pad: an idle second pad would look like R3 being let go.
    static bool prev_of[XUSER_MAX_COUNT];
    static ULONGLONG pulse_of[XUSER_MAX_COUNT];
    bool& down_prev = prev_of[user % XUSER_MAX_COUNT];
    ULONGLONG& pulse_until = pulse_of[user % XUSER_MAX_COUNT];
    const WORD dpad = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT;
    bool down = (*buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
    ULONGLONG now = GetTickCount64();
    if (down && !down_prev) g_r3_used = false;
    if (!down && down_prev && !g_r3_used) pulse_until = now + 120;
    down_prev = down;
    if (down) {
        *buttons &= ~(XINPUT_GAMEPAD_RIGHT_THUMB | dpad);
        return true;
    }
    if (now < pulse_until) *buttons |= XINPUT_GAMEPAD_RIGHT_THUMB;
    if (g_chord) *buttons &= ~dpad;
    return g_chord;
}

static void set_key(bool b) {
    Key k;
    if (!camera_game_key(k)) {
        toast("No camera yet: load into the game first");
        return;
    }
    Lock l;
    (b ? g_b : g_a) = k;
    (b ? g_has_b : g_has_a) = true;
    if (!b) {
        Vec3 c;
        g_has_rel = chest(&c);
        if (g_has_rel) g_a_rel = k.pos - c;
    }
    g_playing = false;
    char s[96];
    snprintf(s, sizeof s, "%s set at %.1f, %.1f, %.1f", b ? "B" : "A", k.pos.x, k.pos.y, k.pos.z);
    toast(s);
}

static void play_toggle(bool loop) {
    Lock l;
    if (g_playing) {
        g_playing = false;
        toast("Shot stopped");
        return;
    }
    if (!g_has_a || (needs_b() && !g_has_b)) {
        toast(!g_has_a ? "Set A first (F5 or R3+Left)"
                       : g_path.kind == KIND_ORBIT_B ? "Set B on the point to circle (F6 or R3+Right)" : "Set B first (F6 or R3+Right)");
        return;
    }
    g_playing = true;
    g_menu = false;  // out of the picture (it can be opened again during the shot)
    g_loop = loop;
    g_t = 0;
    g_pan_yaw = g_pan_pitch = 0;
    char s[96];
    snprintf(s, sizeof s, "%s %s, %.1f s", loop ? "Looping" : "Playing", kind_name(g_path.kind), duration_now());
    toast(s);
}

bool shots_override(Key& out) {
    Lock l;
    if (!g_playing) return false;
    Vec3 st, ce;
    orbit_now(&st, &ce);
    Key a = g_a;
    a.pos = st;
    float dur = path_duration(g_path, a, g_b, ce, g_speed);
    out = path_eval(g_path, g_a, g_b, st, ce, g_t / dur, g_ease, g_pan, g_pan_yaw, g_pan_pitch);
    return true;
}

// ---- saved shots: %LOCALAPPDATA%\ds2-freecam\shots.txt, one per line, grouped by map
struct Saved {
    std::string map, name;
    Key a, b;
    float speed;
    int pan;
    bool ease;
    Path path;
    Vec3 a_rel;  // Orbit me
    // Where the character's chest was, and the way it faced, when the shot was saved: replaying it
    // "around me" puts the same moves around where the character is now. Lines from before that
    // have the chest as A less a_rel, and no facing (moved, but not turned).
    Vec3 anchor;
    float anchor_yaw = 0;
    bool has_yaw = false;
};
static std::vector<Saved> g_saved;  // every map's
static int g_pick = -1;             // index into g_saved of the one shown in the menu (this map's)
static int g_delete_armed = -1;     // Enter once arms delete, again deletes
static int32_t* g_map_id;           // the game's current map id (SilkySouls2's MapId pattern)

static std::string map_code() {
    if (!g_map_id) return "unknown";
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(g_map_id, &mi, sizeof mi) || mi.State != MEM_COMMIT) return "unknown";
    uint32_t id = (uint32_t)*g_map_id;
    char b[32];
    snprintf(b, sizeof b, "m%02u_%02u_%02u_%02u", (id >> 24) & 0xFF, (id >> 16) & 0xFF, (id >> 8) & 0xFF, id & 0xFF);
    return b;
}

static std::wstring store_path() { return std::wstring(data_dir()) + L"shots.txt"; }

static void key_out(FILE* f, const Key& k) {
    fprintf(f, "%.4f %.4f %.4f %.5f %.5f %.5f %.5f", k.pos.x, k.pos.y, k.pos.z, k.yaw, k.pitch, k.roll, k.fov);
}
static bool key_in(const char* s, Key& k) {
    return sscanf(s, "%f %f %f %f %f %f %f", &k.pos.x, &k.pos.y, &k.pos.z, &k.yaw, &k.pitch, &k.roll, &k.fov) == 7;
}

static void store_save() {
    if (!data_dir()[0]) return;
    std::wstring tmp = store_path() + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"w");
    if (!f) { logf("shots: could not write shots.txt"); return; }
    fprintf(f, "# DS2 Freecam saved shots, one per line. You can change the names (no | in them).\n");
    fprintf(f, "# map | name | speed | pan | ease | A: x y z yaw pitch roll fov | B: the same | kind bend turn dir rise | A from the character x y z | character x y z yaw has-yaw\n");
    for (const Saved& v : g_saved) {
        fprintf(f, "%s | %s | %.3f | %d | %d | ", v.map.c_str(), v.name.c_str(), v.speed, v.pan, v.ease ? 1 : 0);
        key_out(f, v.a);
        fprintf(f, " | ");
        key_out(f, v.b);
        fprintf(f, " | %d %.3f %.4f %d %.3f | %.4f %.4f %.4f | %.4f %.4f %.4f %.5f %d\n", v.path.kind, v.path.bend, v.path.turn, v.path.dir,
                v.path.rise, v.a_rel.x, v.a_rel.y, v.a_rel.z, v.anchor.x, v.anchor.y, v.anchor.z, v.anchor_yaw, v.has_yaw ? 1 : 0);
    }
    fclose(f);
    MoveFileExW(tmp.c_str(), store_path().c_str(), MOVEFILE_REPLACE_EXISTING);
}

static void store_load() {
    g_saved.clear();
    FILE* f = _wfopen(store_path().c_str(), L"r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        std::vector<std::string> parts;
        std::string cur;
        for (const char* c = line; *c && *c != '\n' && *c != '\r'; c++) {
            if (*c == '|') { parts.push_back(cur); cur.clear(); }
            else cur += *c;
        }
        parts.push_back(cur);
        if (parts.size() != 7 && parts.size() != 9 && parts.size() != 10) continue;  // 7: before shot kinds; 9: before "around me"
        auto trim = [](std::string t) {
            while (!t.empty() && t.front() == ' ') t.erase(0, 1);
            while (!t.empty() && t.back() == ' ') t.pop_back();
            return t;
        };
        Saved v;
        v.map = trim(parts[0]);
        v.name = trim(parts[1]);
        v.speed = (float)atof(parts[2].c_str());
        v.pan = atoi(parts[3].c_str());
        v.ease = atoi(parts[4].c_str()) != 0;
        if (v.speed < 0.1f) v.speed = 0.1f;
        if (v.pan < 0 || v.pan >= PAN_COUNT) v.pan = PAN_AUTO;
        if (!key_in(parts[5].c_str(), v.a) || !key_in(parts[6].c_str(), v.b)) continue;
        v.a_rel = {0, 0, 3};
        if (parts.size() == 9) {
            sscanf(parts[7].c_str(), "%d %f %f %d %f", &v.path.kind, &v.path.bend, &v.path.turn, &v.path.dir, &v.path.rise);  // (older lines: no rise, 0)
            sscanf(parts[8].c_str(), "%f %f %f", &v.a_rel.x, &v.a_rel.y, &v.a_rel.z);
            if (v.path.kind < 0 || v.path.kind >= KIND_COUNT) v.path.kind = KIND_LINE;
            if (v.path.dir != -1) v.path.dir = 1;
        }
        v.anchor = v.a.pos - v.a_rel;  // (older lines)
        if (parts.size() == 10) {
            int hy = 0;
            if (sscanf(parts[9].c_str(), "%f %f %f %f %d", &v.anchor.x, &v.anchor.y, &v.anchor.z, &v.anchor_yaw, &hy) == 5) v.has_yaw = hy != 0;
        }
        g_saved.push_back(v);
    }
    fclose(f);
    logf("shots: %d saved shot(s) loaded", (int)g_saved.size());
}

// This map's shots, as indexes into g_saved.
static std::vector<int> here() {
    std::vector<int> r;
    std::string m = map_code();
    for (int i = 0; i < (int)g_saved.size(); i++)
        if (g_saved[i].map == m) r.push_back(i);
    return r;
}

// Every shot, this map's first (as indexes into g_saved): any of them can be played around the
// character, a shot from another map always is.
static std::vector<int> listed() {
    std::vector<int> r = here();
    std::string m = map_code();
    for (int i = 0; i < (int)g_saved.size(); i++)
        if (g_saved[i].map != m) r.push_back(i);
    return r;
}
static int g_place = 0;  // Load at row: 0 its own place (this map's shots), 1 around me

void shots_init() {
    // mov edx,[rip+MapId] at +12 (SilkySouls2's MapId pattern, Patterns64.cs)
    uint8_t* p = find_pattern_any(
        "8B 8F D0 00 00 00 89 8B 94 00 00 00 8B 15 ?? ?? ?? ?? 8B C2 25 00 00 00 FF 3D 00 00 00 32 75 37 3B CA 75 12");
    if (p) {
        uint8_t* ins = p + 12;
        g_map_id = (int32_t*)(ins + 6 + *(int32_t*)(ins + 2));
        logf("shots: map id at rva %llx", (unsigned long long)((uint8_t*)g_map_id - (uint8_t*)game_base()));
    } else {
        logf("shots: map id not found: shots are saved under \"unknown\"");
    }
    Lock l;
    store_load();
}

static void save_new() {
    if (!g_has_a || (needs_b() && !g_has_b)) { toast(needs_b() ? "Set A and B before saving" : "Set A before saving"); return; }
    Saved v{map_code(), "", g_a, g_b, g_speed, g_pan, g_ease, g_path, g_has_rel ? g_a_rel : Vec3{0, 0, 3}};
    if (!chest(&v.anchor)) v.anchor = v.a.pos - v.a_rel;
    v.has_yaw = camera_player_yaw(&v.anchor_yaw);
    char n[32];
    snprintf(n, sizeof n, "Shot %d", (int)here().size() + 1);
    v.name = n;
    g_saved.push_back(v);
    g_pick = (int)g_saved.size() - 1;
    store_save();
    char t[96];
    snprintf(t, sizeof t, "Saved \"%s\" (%s)", v.name.c_str(), v.map.c_str());
    toast(t);
}

static void load_pick() {
    if (g_pick < 0 || g_pick >= (int)g_saved.size()) { toast("No saved shot here yet"); return; }
    const Saved& v = g_saved[g_pick];
    g_a = v.a; g_b = v.b; g_has_a = true; g_has_b = v.path.kind != KIND_ORBIT_ME || v.b.pos.x != 0 || v.b.pos.z != 0;
    g_a_rel = v.a_rel;
    const bool around = g_place == 1 || v.map != map_code();
    Vec3 now;
    if (around && chest(&now)) {
        float yaw_now = 0, d = 0;
        if (v.has_yaw && camera_player_yaw(&yaw_now)) d = wrap_pi(yaw_now - v.anchor_yaw);
        g_a = key_moved(v.a, v.anchor, now, d);
        g_b = key_moved(v.b, v.anchor, now, d);
        g_a_rel = turn_y(v.a_rel, d);
        logf("shots: \"%s\" (%s) around the character, turned %.0f deg%s", v.name.c_str(), v.map.c_str(), d * 57.29578f,
             v.has_yaw ? "" : " (saved before facing was kept: moved only)");
    }
    g_speed = v.speed; g_pan = v.pan; g_ease = v.ease;
    g_path = v.path;
    g_has_rel = true;
    g_playing = false;
    char t[96];
    snprintf(t, sizeof t, "Loaded \"%s\"%s: F7 to play", v.name.c_str(), around ? " around you" : "");
    toast(t);
}

static void delete_pick() {
    if (g_pick < 0 || g_pick >= (int)g_saved.size()) return;
    if (g_delete_armed != g_pick) {
        g_delete_armed = g_pick;
        toast("Press Enter again to delete it");
        return;
    }
    char t[96];
    snprintf(t, sizeof t, "Deleted \"%s\"", g_saved[g_pick].name.c_str());
    g_saved.erase(g_saved.begin() + g_pick);
    g_pick = -1;
    g_delete_armed = -1;
    store_save();
    toast(t);
}

// ---- the menu
enum { ROW_LOOP, ROW_KIND, ROW_SPEED, ROW_PAN, ROW_EASE, ROW_BEND, ROW_RISE, ROW_TURN, ROW_DIR, ROW_WALK, ROW_PACE, ROW_SAVED, ROW_PLACE, ROW_SAVE, ROW_DELETE, ROW_COUNT };

static void adjust(int row, int dir) {
    Lock l;
    if (row == ROW_SPEED) {
        g_speed *= dir > 0 ? 1.25f : 0.8f;
        if (g_speed < 0.1f) g_speed = 0.1f;
        if (g_speed > 30) g_speed = 30;
    } else if (row == ROW_PAN) {
        g_pan = ((g_pan + dir) % PAN_COUNT + PAN_COUNT) % PAN_COUNT;
    } else if (row == ROW_EASE) {
        g_ease = !g_ease;
    } else if (row == ROW_KIND) {
        g_path.kind = ((g_path.kind + dir) % KIND_COUNT + KIND_COUNT) % KIND_COUNT;
        g_playing = false;
    } else if (row == ROW_BEND) {
        g_path.bend += dir * 0.1f;
        if (g_path.bend > 1.0f) g_path.bend = 1.0f;
        if (g_path.bend < -1.0f) g_path.bend = -1.0f;
        if (fabsf(g_path.bend) < 0.01f) g_path.bend = 0;
    } else if (row == ROW_WALK) {
        int n = spot_available() ? WALK_COUNT : WALK_SPOT;
        g_walk = ((g_walk + dir) % n + n) % n;
    } else if (row == ROW_PACE) {
        int p = g_pace + dir;
        g_pace = p < 1 ? 1 : p > 10 ? 10 : p;
    } else if (row == ROW_RISE) {
        g_path.rise += dir * 0.1f;
        if (g_path.rise > 1.0f) g_path.rise = 1.0f;
        if (g_path.rise < -1.0f) g_path.rise = -1.0f;
        if (fabsf(g_path.rise) < 0.01f) g_path.rise = 0;
    } else if (row == ROW_TURN) {
        int q = (int)(g_path.turn / (PI_F / 4) + 0.5f) + dir;  // eighths of a circle, 45 to 720 degrees
        if (q < 1) q = 1;
        if (q > 16) q = 16;
        g_path.turn = q * (PI_F / 4);
    } else if (row == ROW_DIR) {
        g_path.dir = -g_path.dir;
    } else if (row == ROW_PLACE) {
        g_place = !g_place;
    } else if (row == ROW_SAVED) {
        std::vector<int> h = listed();
        if (h.empty()) { g_pick = -1; return; }
        int at = dir > 0 ? -1 : 0;
        for (int i = 0; i < (int)h.size(); i++) if (h[i] == g_pick) at = i;
        at = ((at + dir) % (int)h.size() + (int)h.size()) % (int)h.size();
        g_pick = h[at];
        g_delete_armed = -1;
    }
}

static void enter(int row) {
    if (row == ROW_LOOP) {  // starts (or stops) a loop and gets the menu out of the picture
        play_toggle(true);
        g_menu = false;
        return;
    }
    Lock l;
    if (row == ROW_SAVED) load_pick();
    else if (row == ROW_SAVE) save_new();
    else if (row == ROW_DELETE) delete_pick();
}

static void park_cursor(bool playing);
static bool game_in_front() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

// For the log: how straight the character walked during a shot (does a bend come from the thumb
// or from us?). Positions every ~0.25 m; at the end, the distance, the turn between the first and
// last metres, and the widest gap from the straight line between the ends.
static void walk_log(bool playing) {
    static std::vector<Vec3> pts;
    static bool was;
    Vec3 p;
    if (playing && camera_player_pos(&p)) {
        if (!was) pts.clear();
        if (pts.empty() || len(Vec3{p.x - pts.back().x, 0, p.z - pts.back().z}) > 0.25f) pts.push_back(p);
    }
    if (was && !playing && pts.size() >= 8) {
        Vec3 a = pts.front(), b = pts.back();
        Vec3 ab{b.x - a.x, 0, b.z - a.z};
        float L = len(ab);
        float widest = 0;
        for (const Vec3& q : pts) {
            Vec3 aq{q.x - a.x, 0, q.z - a.z};
            float cross = L > 0.01f ? fabsf(aq.x * ab.z - aq.z * ab.x) / L : 0;
            if (cross > widest) widest = cross;
        }
        Vec3 s0{pts[4].x - pts[0].x, 0, pts[4].z - pts[0].z};
        size_t n = pts.size();
        Vec3 s1{pts[n - 1].x - pts[n - 5].x, 0, pts[n - 1].z - pts[n - 5].z};
        float d = (atan2f(s1.x, s1.z) - atan2f(s0.x, s0.z)) * 57.29578f;
        while (d > 180) d -= 360;
        while (d < -180) d += 360;
        logf("walking: %.1f m end to end, heading turned %.0f deg, widest %.2f m off the straight line (%s)", L, d, widest,
             WALK_NAMES[g_walk]);
    }
    if (!playing) pts.clear();
    was = playing;
}

void shots_frame(const Pad& pad, float dt) {
    if (g_toast_t > 0) g_toast_t -= dt;
    walk_log(g_playing);
    park_cursor(g_playing && game_in_front());

    // Keys F5-F9 (when the game is in front), as edges.
    static bool kprev[5];
    bool kdown[5] = {};
    bool front = game_in_front();
    for (int i = 0; i < 5; i++) {
        bool d = front && (GetAsyncKeyState(VK_F5 + i) & 0x8000);
        kdown[i] = d && !kprev[i];
        kprev[i] = d;
    }
    static bool arrows_prev[6];
    const int ak[6] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_BACK, VK_RETURN};
    bool arrow[6] = {};
    for (int i = 0; i < 6; i++) {
        bool d = front && (GetAsyncKeyState(ak[i]) & 0x8000);
        arrow[i] = d && !arrows_prev[i];
        arrows_prev[i] = d;
    }

    // Pad chord: hold R3, then D-pad left sets A, right sets B, up plays once
    // (or stops), down opens / closes the menu; looping is the menu's "Play looping" row.
    const bool x_held = (pad.buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;  // "x_held": the chord's modifier
    WORD dp = pad.pressed;
    const WORD dpad = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT;
    g_chord = x_held && (pad.buttons & dpad);
    if (x_held && (dp & dpad)) g_r3_used = true;

    if ((x_held && (dp & XINPUT_GAMEPAD_DPAD_LEFT)) || kdown[0]) set_key(false);
    if ((x_held && (dp & XINPUT_GAMEPAD_DPAD_RIGHT)) || kdown[1]) set_key(true);
    if ((x_held && (dp & XINPUT_GAMEPAD_DPAD_UP)) || kdown[2]) play_toggle(false);
    if (kdown[3]) play_toggle(true);
    if ((x_held && (dp & XINPUT_GAMEPAD_DPAD_DOWN)) || kdown[4]) {
        g_menu = !g_menu;
        if (g_menu) {
            extern volatile LONG g_game_reads, g_proxy_calls, g_sys_calls;
            logf("shots: menu open; the game has read the pad %ld times (%ld through the proxy, %ld through the system hooks)",
                 g_game_reads, g_proxy_calls, g_sys_calls);
            Lock l;
            std::vector<int> h = here();
            bool ok = g_pick >= 0 && g_pick < (int)g_saved.size();
            if (!ok) g_pick = h.empty() ? -1 : h.back();
            g_delete_armed = -1;
        }
        logf("shots: menu %s", g_menu ? "open" : "closed");
    } else if (g_menu && !x_held) {
        // While the menu is open the game gets a neutral pad (xinput_proxy.cpp), so the pad
        // works the menu too: D-pad picks and changes, A does, B closes.
        if (dp & XINPUT_GAMEPAD_DPAD_UP) arrow[0] = true;
        if (dp & XINPUT_GAMEPAD_DPAD_DOWN) arrow[1] = true;
        if (dp & XINPUT_GAMEPAD_DPAD_LEFT) arrow[2] = true;
        if (dp & XINPUT_GAMEPAD_DPAD_RIGHT) arrow[3] = true;
        if (dp & XINPUT_GAMEPAD_B) arrow[4] = true;
        if (dp & XINPUT_GAMEPAD_A) arrow[5] = true;
        if (arrow[0]) g_row = (g_row + ROW_COUNT - 1) % ROW_COUNT;
        if (arrow[1]) g_row = (g_row + 1) % ROW_COUNT;
        if (arrow[2]) adjust(g_row, -1);
        if (arrow[3]) adjust(g_row, +1);
        if (arrow[4]) g_menu = false;
        if (arrow[5]) enter(g_row);
    }

    Lock l;
    if (g_playing) {
        float dur = duration_now();
        g_t += dt;
        if (g_t >= dur) {
            if (g_loop) {
                g_t = 0;  // back to A
                g_pan_yaw = g_pan_pitch = 0;
            } else {
                g_playing = false;  // once: straight back to the normal view
                logf("shots: played once, back to the game's camera");
            }
        }
        if (g_pan == PAN_FREE) {
            const float rate = 1.2f;  // rad/s at full stick
            g_pan_yaw += pad.rx * rate * dt;
            g_pan_pitch += pad.ry * rate * dt;
            if (g_pan_pitch > 1.5f) g_pan_pitch = 1.5f;
            if (g_pan_pitch < -1.5f) g_pan_pitch = -1.5f;
        }
    }
}

// While a shot plays, the mouse cursor is parked in the bottom-right corner of the screen,
// where only its tip pixel could show, so it doesn't end up in a recording; it goes back
// where it was when the shot ends.
static void park_cursor(bool playing) {
    static bool parked;
    static POINT saved;
    if (playing && !parked) {
        if (!GetCursorPos(&saved)) return;
        parked = true;
    }
    if (parked && playing) {
        HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof mi};
        if (GetMonitorInfoW(mon, &mi)) SetCursorPos(mi.rcMonitor.right - 1, mi.rcMonitor.bottom - 1);
    } else if (parked && !playing) {
        SetCursorPos(saved.x, saved.y);
        parked = false;
    }
}

void shots_off() {
    {
        Lock l;
        g_playing = false;
    }
    g_menu = g_chord = false;
    g_toast_t = 0;
    park_cursor(false);
}

// ---- drawing: a small panel, top left, when there's something to show
// Drawn like the settings panel (ui.cpp): same colours, label left and value right, the
// selected row highlighted with "< value >" in the accent colour, small dim help underneath.
static const ImU32 COL_TEXT = IM_COL32(236, 230, 214, 255);
static const ImU32 COL_DIM = IM_COL32(170, 162, 145, 255);
static const ImU32 COL_ACCENT = IM_COL32(222, 178, 92, 255);
static const ImU32 COL_SEL = IM_COL32(222, 178, 92, 60);
static const float ROW_GAP = 28.0f;

static void dim_line(const char* t) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(COL_DIM));
    ImGui::TextUnformatted(t);
    ImGui::PopStyleColor();
}

static void draw_row(const char* label, const char* value, bool selected, bool na, float width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight() + 4.0f;
    if (selected) dl->AddRectFilled(ImVec2(p0.x - 6, p0.y - 2), ImVec2(p0.x + width + 6, p0.y + h), COL_SEL, 4.0f);
    ImU32 tc = na ? COL_DIM : COL_TEXT;
    dl->AddText(p0, tc, label);
    char shown[128];
    snprintf(shown, sizeof shown, selected ? "< %s >" : "%s", value);
    ImVec2 ts = ImGui::CalcTextSize(shown);
    dl->AddText(ImVec2(p0.x + width - ts.x, p0.y), selected ? COL_ACCENT : tc, shown);
    ImGui::Dummy(ImVec2(width, h));
}

void shots_draw(float px, float py, float pw, float ph) {
    (void)pw;
    (void)ph;
    bool has_a, has_b, playing, ease;
    float speed, t;
    int pan;
    {
        Lock l;
        has_a = g_has_a; has_b = g_has_b; playing = g_playing;
        speed = g_speed; pan = g_pan; ease = g_ease; t = g_t;
    }
    if (!(g_menu || playing || g_toast_t > 0)) return;
    const float margin = 20.0f;
    ImGui::SetNextWindowPos(ImVec2(px + margin, py + margin), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.7f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("Travelling shot", nullptr, fl)) {
        Path path;
        float dur = 0;
        {
            Lock l;
            path = g_path;
            if (g_has_a) dur = duration_now();
        }
        const bool orbit = path.kind == KIND_ORBIT_ME || path.kind == KIND_ORBIT_B;
        char status[96], timing[96] = "";
        snprintf(status, sizeof status, "A %s    B %s", has_a ? "set" : "not set",
                 path.kind == KIND_ORBIT_ME ? "not needed" : has_b ? "set" : "not set");
        if (has_a && (has_b || path.kind == KIND_ORBIT_ME)) {
            if (playing) snprintf(timing, sizeof timing, "Playing  %.1f / %.1f s%s", t, dur, g_loop ? "  (looping)" : "");
            else snprintf(timing, sizeof timing, "%.1f s", dur);
        }

        // Rows (only while the menu is open).
        static const char* const names[ROW_COUNT] = {"Play looping", "Type", "Speed", "Pan", "Ease in/out", "Curve sideways", "Curve up/down", "Orbit turn",
                                                     "Orbit direction", "Walking", "On the spot: pace", "Saved shots", "Load at", "Save as new", "Delete selected"};
        char vals[ROW_COUNT][96];
        bool na[ROW_COUNT] = {};
        if (g_menu) {
            std::string pick_name;
            int n_here, pick_at = 0;
            bool pick_other = false;
            {
                Lock l;
                std::vector<int> h = listed();
                n_here = (int)h.size();
                for (int i = 0; i < n_here; i++)
                    if (h[i] == g_pick) {
                        pick_at = i + 1;
                        pick_name = g_saved[g_pick].name;
                        pick_other = g_saved[g_pick].map != map_code();
                    }
            }
            for (int r = 0; r < ROW_COUNT; r++) {
                char* v = vals[r];
                const size_t n = sizeof vals[r];
                if (r == ROW_LOOP) snprintf(v, n, "%s", playing && g_loop ? "Stop" : "Play");
                else if (r == ROW_KIND) snprintf(v, n, "%s", kind_name(path.kind));
                else if (r == ROW_WALK) snprintf(v, n, "%s", WALK_NAMES[g_walk]);
                else if (r == ROW_PACE) snprintf(v, n, "%d%%%s", g_pace * 10, g_pace == 10 ? " run" : "");
                else if (r == ROW_RISE) snprintf(v, n, "%+.0f%% %s", path.rise * 100, path.rise < 0 ? "down" : path.rise > 0 ? "up" : "");
                else if (r == ROW_BEND) snprintf(v, n, "%+.0f%% %s", path.bend * 100, path.bend < 0 ? "left" : path.bend > 0 ? "right" : "");
                else if (r == ROW_TURN) snprintf(v, n, "%.0f deg", path.turn * 57.2958f);
                else if (r == ROW_DIR) snprintf(v, n, "%s", path.dir > 0 ? "To the right" : "To the left");
                else if (r == ROW_SPEED) snprintf(v, n, "%.2f m/s", speed);
                else if (r == ROW_PAN) snprintf(v, n, "%s", pan_name(pan));
                else if (r == ROW_EASE) snprintf(v, n, "%s", ease ? "On" : "Off");
                else if (r == ROW_SAVED) {
                    if (!n_here) snprintf(v, n, "None saved yet");
                    else if (!pick_at) snprintf(v, n, "%d saved", n_here);
                    else snprintf(v, n, "%s%s  %d/%d", pick_name.c_str(), pick_other ? " (other map)" : "", pick_at, n_here);
                } else if (r == ROW_PLACE) {
                    snprintf(v, n, "%s", (g_place == 1 || pick_other) ? "Around me" : "Its own place");
                } else snprintf(v, n, "Press");
                na[r] = ((r == ROW_BEND || r == ROW_RISE) && path.kind != KIND_CURVE) || ((r == ROW_TURN || r == ROW_DIR) && !orbit) ||
                        (r == ROW_PAN && orbit && pan == PAN_HOLD) || (r == ROW_PACE && g_walk != WALK_SPOT) || (r == ROW_PLACE && pick_other);
            }
        }
        const char* about = path.kind == KIND_ORBIT_ME ? "Starts at A, circles your character and follows you"
                            : path.kind == KIND_ORBIT_B ? "Starts at A, circles B: set B on the thing to circle"
                            : path.kind == KIND_CURVE   ? "A to B, bowing sideways and up or down"
                                                        : "A to B in a straight line";
        const char* help[] = {"R3+Left set A   R3+Right set B", "R3+Up play once / stop   R3+Down menu",
                              "D-pad pick/adjust   A do   B close"};
        const char* helpk[] = {"F5 set A   F6 set B   F7 play once   F8 loop", "Arrows pick/adjust   Enter do   F9 close"};
        const bool k = kbm_last_used();

        // One width for everything, kept while the window stays up so its edge doesn't move.
        static float width;
        if (!g_menu && !playing) width = 0;
        {
            float w = 0;
            auto need = [&](float x) { if (x > w) w = x; };
            need(ImGui::CalcTextSize("Travelling shot").x + ROW_GAP + ImGui::CalcTextSize(kind_name(path.kind)).x);
            need(ImGui::CalcTextSize(status).x + ROW_GAP + ImGui::CalcTextSize(timing).x);
            if (g_menu) {
                char shown[128];
                for (int r = 0; r < ROW_COUNT; r++) {
                    snprintf(shown, sizeof shown, "< %s >", vals[r]);
                    need(ImGui::CalcTextSize(names[r]).x + ROW_GAP + ImGui::CalcTextSize(shown).x);
                }
                ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.8f);
                need(ImGui::CalcTextSize(about).x);
                for (const char* h : help) need(ImGui::CalcTextSize(h).x);
                for (const char* h : helpk) need(ImGui::CalcTextSize(h).x);
                ImGui::PopFont();
            }
            if (g_toast_t > 0) need(ImGui::CalcTextSize(g_toast).x);
            if (w > width) width = w;
        }

        // Title like the settings panel's active tab: accent, underlined; the shot type on the right.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 ts = ImGui::CalcTextSize("Travelling shot");
        dl->AddText(p, COL_ACCENT, "Travelling shot");
        dl->AddRectFilled(ImVec2(p.x, p.y + ts.y + 2), ImVec2(p.x + ts.x, p.y + ts.y + 4), COL_ACCENT);
        const char* kn = kind_name(path.kind);
        dl->AddText(ImVec2(p.x + width - ImGui::CalcTextSize(kn).x, p.y), COL_DIM, kn);
        ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight() + 10));
        {
            ImVec2 q = ImGui::GetCursorScreenPos();
            dl->AddText(q, COL_TEXT, status);
            if (timing[0]) dl->AddText(ImVec2(q.x + width - ImGui::CalcTextSize(timing).x, q.y), playing ? COL_ACCENT : COL_DIM, timing);
            ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight() + 4));
        }
        if (g_menu) {
            ImGui::Dummy(ImVec2(width, 4));
            for (int r = 0; r < ROW_COUNT; r++) draw_row(names[r], vals[r], r == g_row, na[r], width);
            ImGui::Dummy(ImVec2(width, 4));
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.8f);
            dim_line(about);
            char map[64];
            snprintf(map, sizeof map, "Map %s", map_code().c_str());
            dim_line(map);
            if (k) for (const char* h : helpk) dim_line(h);
            else for (const char* h : help) dim_line(h);
            ImGui::PopFont();
        }
        if (g_toast_t > 0) {
            ImGui::Dummy(ImVec2(width, 2));
            ImGui::TextUnformatted(g_toast);
        }
    }
    ImGui::End();
}

}  // namespace pm
