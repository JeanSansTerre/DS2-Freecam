// Saves the look made on the character creation screen and puts it back there on another character:
// L3+X or F1 saves, L3+Y or F2 loads, gender included. Each save is a preset of its own (looks.h); the app names
// them and chooses the one that's loaded. F1 held for a second while playing saves the look of the character being
// played, so one from an older save can be used again.
//
// The creation screen shows a double of the player, not the player (read in the Scholar 1.03 exe). Its
// FeGroupCharaMakingTop (update at rva 0xec0c0) points at +0xC0 to the screen's data, where +0x3E20 is the
// double (a handle) and +0x3B28 the menu's state, with the ten choices at +0x108: class, gift, gender, face,
// hair and so on. On leaving the screen the game (0x4cc90) reads the double's whole look, face and body, as a
// record of 0xA2 bytes and gives that to the player. We read it the same way. To put a look back we use what
// the game itself copies a look onto its preview models with (0x4d880), then set the menu's choices to match.
// Class and gift are left as they are.
//
// Loading runs inside the screen's own update, on the game's thread, so only while that screen is open. The
// playing character is only ever read, in the camera's update (0x492880), which the game also does each frame.
// None of this needs the app open; without it there's no text on screen.
//
// A record has the shape a face's sliders make, not the sliders. For the app's import and export (ds2cp.h) the game's
// own functions turn one into the other, on a copy of a face's settings that nothing else sees.
#include "common.h"
#include "imgui.h"
#include "looks.h"
#include "MinHook.h"

namespace pm {

static const size_t TOP_DATA = 0xC0, TOP_CLOSING = 0x19C, DATA_STATE = 0x3B28, DATA_DOUBLE = 0x3E20, STATE_CHOICES = 0x108;

// A face's settings: its shape, the sliders, and the game's functions for them (0x4f6be0, 0x4f4a70 and 0x4f5680).
static const size_t FACE_GEN = 0x18, GEN_PARAM = 0x20, PAR_SHAPE = 0x18, PAR_READY = 0x2B, PAR_SLIDERS = 0xC4, SHAPE_GRIDS = 0x18;
static const char* const SHAPE_MAKE = "40 53 48 83 EC 20 48 8B D9 84 D2 74 0A 80 79 29 00 0F 85 ?? ?? ?? ?? 80 79 24 00 0F B6 41 2A";
static const char* const SHAPE_READ = "40 55 53 48 8B EC 4C 8B 41 18 F3 0F 10 05 ?? ?? ?? ?? F3 0F 10 15";
static const char* const SHAPE_SET =
    "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 81 EC E0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 D0 00 "
    "00 00 BE 03 00 00 00 4C 8B FA 4C 8B F1";

typedef void(__fastcall* UpdateFn)(uint8_t* top, float dt, bool active, void* input);
typedef uint8_t*(__fastcall* ResolveFn)(uint32_t* handle);
typedef uint8_t*(__fastcall* FaceFn)(uint8_t* model);
typedef bool(__fastcall* RecordFn)(uint8_t* face, uint8_t* rec);
typedef bool(__fastcall* ApplyFn)(uint8_t* models, int which, const uint8_t* rec);
typedef void(__fastcall* ChooseFn)(uint8_t* state, int which, int value);
typedef uint8_t*(__fastcall* GetFn)(uint8_t* self);

typedef void(__fastcall* MakeFn)(uint8_t* par, int unless_held);
typedef bool(__fastcall* ShapeFn)(uint8_t* par, uint8_t* shape);

static MakeFn g_shape_make;   // the sliders into the shape
static ShapeFn g_shape_read;  // the shape into a record's bytes
static ShapeFn g_shape_set;   // a record's bytes into the shape, and its sliders

static UpdateFn o_update;
static ResolveFn g_resolve;
static FaceFn g_face_of;
static ApplyFn g_apply;
static ChooseFn g_choose;

typedef void(__fastcall* CameraFn)(uint8_t* self, float* dt);
static CameraFn o_camera;
static uint8_t* g_stored;  // the character model's own function that gives the record a save holds

static volatile LONG g_on;         // switched on in the app
static uint8_t *g_update_at, *g_camera_at;  // hooked while that's so; null: not found
static volatile ULONGLONG g_seen;  // when the screen last updated
static const char* volatile g_note;
static volatile ULONGLONG g_note_at;
static char g_hint[LOOK_NAME + 80];  // the shortcuts, while the screen is open
static Look g_wait;                // just loaded, looked at again once the model has been rebuilt
static int g_wait_id;              // its preset
static int g_wait_tries;
static ULONGLONG g_wait_at;

static void note(const char* text) {
    g_note = text;
    g_note_at = GetTickCount64();
    logf("look: %s", text);
}

// The same with a preset's name in it. The renderer may still be reading the last one, so each has its own room.
static void note_name(const char* fmt, const char* name) {
    static char text[4][LOOK_NAME + 64];
    static int at;
    at = (at + 1) % 4;
    snprintf(text[at], sizeof text[at], fmt, name);
    note(text[at]);
}

// The game rounds a look down a little each time it's put on and read back. So what came back after loading is kept:
// saving that is no new look, but the preset it came from.
static uint8_t g_back[LOOK_RECORD];
static int g_back_id;  // 0: none
static void came_back(const uint8_t* now) {
    if (!g_wait_id || !look_same(now, g_wait.rec)) return;
    memcpy(g_back, now, LOOK_RECORD);
    g_back_id = g_wait_id;
}

// Saves it and has it be the one that's loaded next.
static void store(const Look& l) {
    Preset p;
    const Added a = looks_add(data_dir(), l, &p);
    if (a == ADD_FAILED || !looks_choose(data_dir(), p.id)) return note("The look couldn't be saved");
    note_name(a == ADD_NEW ? "Look saved: %s" : "This look is saved already: %s", p.name);
}

static bool is_class(HWND w, const wchar_t* name) {
    wchar_t c[64];
    return w && GetClassNameW(w, c, 64) && !lstrcmpiW(c, name);
}
// The app's window counts as the game's, so a preset can be chosen there and loaded at once.
static bool app_in_front() { return is_class(GetForegroundWindow(), APP_CLASS); }
static bool typing_in_app() {
    GUITHREADINFO g = {};
    g.cbSize = sizeof g;
    return GetGUIThreadInfo(GetWindowThreadProcessId(GetForegroundWindow(), nullptr), &g) && is_class(g.hwndFocus, L"Edit");
}
static bool key(int k) {
    if (!(GetAsyncKeyState(k) & 0x8000)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId() || (app_in_front() && !typing_in_app());
}

static bool asked() {  // by the app, for the look there is now
    static ULONGLONG at;
    if (GetTickCount64() - at < 100) return false;
    at = GetTickCount64();
    return looks_asked(data_dir());
}
static void answer(const Look& l) { logf("look: %s", looks_answer(data_dir(), l) ? "given to the app, to overwrite one" : "it couldn't be given to the app"); }

static uint8_t* call_target(uint8_t* call) { return call + 5 + *(int32_t*)(call + 1); }
static uint8_t* virt(uint8_t* o, size_t slot) { return (*(GetFn**)o)[slot / 8](o); }

static uint8_t* whole_face(uint8_t* model) {
    uint8_t* face = model ? g_face_of(model) : nullptr;
    // The game's functions go through these two themselves, and not every one checks them.
    uint8_t* gen = face ? *(uint8_t**)(face + FACE_GEN) : nullptr;
    return gen && *(uint8_t**)(gen + GEN_PARAM) ? face : nullptr;
}
// The double's face, or null while its model is being loaded.
static uint8_t* face_of_double(uint8_t* data) {
    uint32_t* h = (uint32_t*)(data + DATA_DOUBLE);
    if (!(*h & 0xFFFFF80)) return nullptr;
    uint8_t* c = g_resolve(h);
    if (!c) return nullptr;
    uint8_t* ctrl = virt(c, 0x120);
    return ctrl ? whole_face(virt(ctrl, 0x80)) : nullptr;
}

static bool read_record(uint8_t* data, uint8_t* rec) {
    uint8_t* face = face_of_double(data);
    if (!face) return false;
    alignas(16) uint8_t buf[LOOK_RECORD + 14] = {};
    if (!(*(RecordFn**)face)[0x180 / 8](face, buf)) return false;
    buf[LOOK_FLAGS] &= 0x7F;
    memcpy(rec, buf, LOOK_RECORD);
    return true;
}

// A face's settings of our own, for the game's functions to work in. Made from a real one: that has the game's tables
// and memory functions in it. The numbers are in our memory, in grids as large as the game's, so it never gives any back.
struct Grid {
    uint32_t rows, columns;
    float *begin, *end, *room;
    void* memory;
};
struct Shaper {
    alignas(16) uint8_t par[0x210] = {};
    alignas(16) uint8_t shape[SHAPE_GRIDS + 4 * sizeof(Grid)] = {};
    float numbers[4][64] = {};

    bool copy(uint8_t* face) {
        uint8_t* real = *(uint8_t**)(*(uint8_t**)(face + FACE_GEN) + GEN_PARAM);
        uint8_t* from = *(uint8_t**)(real + PAR_SHAPE);
        if (!g_shape_make || !from) return false;
        memcpy(shape, from, sizeof shape);
        const uint32_t size[4] = {50, 30, 50, 0};  // a record has these three, 0: any
        for (int i = 0; i < 4; i++) {
            Grid& g = ((Grid*)(shape + SHAPE_GRIDS))[i];
            const uint32_t n = g.rows * g.columns;
            if (n > 64 || g.rows > 64 || (size[i] && n != size[i]) || g.end - g.begin != (ptrdiff_t)n) return false;
            g.begin = numbers[i];
            g.end = g.room = numbers[i] + n;
        }
        *(uint8_t**)(par + PAR_SHAPE) = shape;
        par[PAR_READY] = 1;
        return true;
    }
    // Each slider in turn moves the shape until it's at its value, which moves the ones before it a little. So it's
    // done again until nothing changes.
    bool make(const Sliders& s, uint8_t* bytes) {
        uint8_t last[LOOK_SHAPE_N] = {};
        bool any = false, zero = true;
        memcpy(par + PAR_SLIDERS, s.v, sizeof s.v);
        for (int i = 0; i < 40; i++) {
            g_shape_make(par, 0);
            if (!g_shape_read(par, bytes)) return false;
            if (!memcmp(last, bytes, sizeof last)) break;
            memcpy(last, bytes, sizeof last);
        }
        for (uint8_t b : last) any = any || b;
        for (float f : s.v) zero = zero && f == 0;
        return any || zero;  // (all zero: the game's tables aren't there yet)
    }
    bool sliders(const uint8_t* bytes, Sliders* out) {
        uint8_t in[LOOK_SHAPE_N];
        bool any = false, zero = true;
        memcpy(in, bytes, sizeof in);
        if (!g_shape_set(par, in)) return false;
        memcpy(out->v, par + PAR_SLIDERS, sizeof out->v);
        for (uint8_t b : in) any = any || b;
        for (float f : out->v) zero = zero && f == 0;
        return sliders_ok(*out) && (!zero || !any);
    }
};
// Gives a preset what it still lacks: the shape if it was imported, else the sliders. False: not now.
static bool complete(uint8_t* face, Preset* p) {
    if (!p->waiting && p->has_sliders) return true;
    Shaper s;
    Preset q = *p;
    if (!s.copy(face) || !(q.waiting ? s.make(q.sliders, q.look.rec + LOOK_SHAPE) : s.sliders(q.look.rec + LOOK_SHAPE, &q.sliders))) return false;
    q.waiting = false;
    q.has_sliders = true;
    *p = q;
    return true;
}
// Does that for all of them, one at a time, when something changed in their folder.
static void complete_all(uint8_t* face) {
    static ULONGLONG at, wait;
    static FILETIME done;
    static int failed;  // only said once
    wchar_t path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!face || !g_shape_make || GetTickCount64() - at < wait) return;
    at = GetTickCount64();
    wait = 250;
    if (!looks_path(data_dir(), L"looks", path) || !GetFileAttributesExW(path, GetFileExInfoStandard, &a) || !CompareFileTime(&a.ftLastWriteTime, &done)) return;
    for (const Preset& was : looks_all(data_dir())) {
        if (!was.waiting && was.has_sliders) continue;
        Preset p = was;
        if (complete(face, &p) && looks_write(data_dir(), p))
            return logf("look: number %d %s", p.id, was.waiting ? "was imported, its shape is made" : "has its sliders now, for the export");
        if (failed != p.id) logf("look: number %d can't be completed yet", p.id);
        failed = p.id;
        wait = 3000;  // the face may not be whole yet
    }
    if (wait == 250) done = a.ftLastWriteTime;
}

static bool apply_record(uint8_t* data, const uint8_t* rec) {
    if (!face_of_double(data)) return false;
    alignas(16) uint8_t buf[LOOK_RECORD + 14] = {};
    memcpy(buf, rec, LOOK_RECORD);
    return g_apply(data + DATA_DOUBLE, 0, buf);
}

static bool look_now(uint8_t* data, Look* out) {
    Look& l = *out;
    if (!read_record(data, l.rec)) return false;
    Preset p;
    if (g_back_id && !memcmp(l.rec, g_back, LOOK_RECORD) && looks_read(data_dir(), g_back_id, &p) && look_same(p.look.rec, g_back)) l = p.look;
    else memcpy(l.choice, data + DATA_STATE + STATE_CHOICES, sizeof l.choice);
    logf("look: choices %d %d %d %d %d %d %d %d", l.choice[2], l.choice[3], l.choice[4], l.choice[5], l.choice[6], l.choice[7],
         l.choice[8], l.choice[9]);
    return true;
}
static void save(uint8_t* data) {
    Look l = {};
    if (look_now(data, &l)) store(l);
    else note("Not ready yet, try again in a moment");
}

static void load(uint8_t* data) {
    Preset p;
    const Look& l = p.look;
    uint8_t now[LOOK_RECORD];
    if (!looks_chosen(data_dir(), &p)) return note("No saved look yet");
    if (!read_record(data, now)) return note("Not ready yet, try again in a moment");
    if (p.waiting) {  // imported, and not made ready yet
        if (!complete(face_of_double(data), &p)) return note("Not ready yet, try again in a moment");
        looks_write(data_dir(), p);
    }
    uint8_t* state = data + DATA_STATE;
    const bool other = !l.rec[LOOK_GENDER] != !now[LOOK_GENDER];
    // The menu's own way to change gender, then the look, which goes on top of the new body.
    if (other) g_choose(state, 2, l.rec[LOOK_GENDER] ? 1 : 0);
    if (!apply_record(data, l.rec)) return note("Not ready yet, try again in a moment");
    memcpy(state + STATE_CHOICES + 8, l.choice + 2, sizeof l.choice - 8);  // what the menu shows as chosen
    g_wait = l;
    g_wait_id = p.id;
    g_wait_tries = other ? 6 : 1;
    g_wait_at = GetTickCount64() + 400;
    if (read_record(data, now)) came_back(now);
    note_name("Look loaded: %s", p.name);
}

// A little later: is it still that look? Another gender's head is loaded from the disk and may come in as
// the game makes it, so then the look goes on again.
static void look_again(uint8_t* data) {
    if (!g_wait_tries || GetTickCount64() < g_wait_at) return;
    g_wait_at = GetTickCount64() + 400;
    g_wait_tries--;
    uint8_t now[LOOK_RECORD];
    const bool there = read_record(data, now);
    if (there) came_back(now);
    const bool same = there && look_same(now, g_wait.rec);
    int first = -1, n = 0;
    if (there && !same)
        for (int i = 0; i < LOOK_RECORD; i++)
            if (now[i] != g_wait.rec[i]) n++, first = first < 0 ? i : first;
    logf("look: %s (%d bytes off, the first at %x)", same ? "it's there" : there ? "not quite there" : "the model isn't ready", n, first);
    if (there && !same && g_wait_tries) apply_record(data, g_wait.rec);
}

static void buttons(uint8_t* data) {
    static bool was_save, was_load;
    XINPUT_STATE st = {};
    WORD b = 0;
    for (DWORD u = 0; u < XUSER_MAX_COUNT; u++)
        if (real_get_state(u, &st) == ERROR_SUCCESS) {
            b = st.Gamepad.wButtons;
            break;
        }
    const bool l3 = (b & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
    const bool s = (l3 && (b & XINPUT_GAMEPAD_X)) || key(VK_F1);
    const bool l = (l3 && (b & XINPUT_GAMEPAD_Y)) || key(VK_F2);
    const bool do_save = s && !was_save, do_load = l && !was_load;
    was_save = s;
    was_load = l;
    if (g_photo_mode || ui_panel_open()) return;  // the pad is the camera's or the settings' then
    if (do_save) save(data);
    else if (do_load) load(data);
}

static void __fastcall hk_update(uint8_t* top, float dt, bool active, void* input) {
    uint8_t* data = *(uint8_t**)(top + TOP_DATA);
    if (data && !top[TOP_CLOSING]) {
        const ULONGLONG now = GetTickCount64();
        if (now - g_seen > 1000) {  // just opened
            g_wait_tries = 0;
            logf("look: the creation screen is open");
        }
        g_seen = now;
        static ULONGLONG looked;
        if (mod_on() && now - looked > 1000) {  // the app may have chosen or named one since
            looked = now;
            Preset p;
            char s[sizeof g_hint];
            if (looks_chosen(data_dir(), &p)) snprintf(s, sizeof s, "Save look: L3+X or F1     Load %s: L3+Y or F2", p.name);
            else snprintf(s, sizeof s, "Save look: L3+X or F1");
            if (strcmp(s, g_hint)) memcpy(g_hint, s, sizeof s);
        }
        buttons(data);
        look_again(data);
        Look l = {};
        if (asked() && look_now(data, &l)) answer(l);
        complete_all(face_of_double(data));
    }
    o_update(top, dt, active, input);
}

static bool screen_open() { return g_on && GetTickCount64() - g_seen < 300; }

static uint8_t* model_playing() {
    uint8_t* gm = (uint8_t*)*game_manager_ptr();
    uint8_t* chr = *(uint8_t**)(gm + 0xD0);
    uint8_t* ctrl = chr ? virt(chr, 0x120) : nullptr;
    uint8_t* model = ctrl ? virt(ctrl, 0x80) : nullptr;
    // Only a model that keeps its record the way a player's does.
    return model && (*(uint8_t***)model)[0x68 / 8] == g_stored ? model : nullptr;
}
static bool look_playing(Look* out) {
    uint8_t* model = model_playing();
    return model && look_from_record(virt(model, 0x68), out);
}

static void __fastcall hk_camera(uint8_t* self, float* dt) {
    o_camera(self, dt);
    static bool was;
    static ULONGLONG since;  // 0: this press is done with, or isn't for us
    const bool down = key(VK_F1);
    const ULONGLONG now = GetTickCount64();
    const bool fresh = down && !was;
    if (fresh) since = now;
    was = down;
    const bool world = freecam_in_world();
    Look l = {};
    if (world && !screen_open() && asked() && look_playing(&l)) answer(l);
    if (world && !screen_open()) complete_all(whole_face(model_playing()));
    if (!down || screen_open() || g_photo_mode || ui_panel_open() || !world) since = 0;
    if (fresh) {
        logf("look: F1 while playing%s (screen %d, free camera %d, settings %d, in the world %d)", since ? "" : ", not taken", screen_open(),
             (int)g_photo_mode, ui_panel_open(), world);
        if (since) {
            g_note = "Keep holding F1 to save this character's look";
            g_note_at = now;
        }
    }
    if (!since || now - since < 1000) return;
    since = 0;
    if (look_playing(&l)) store(l);
    else note("This character's look couldn't be read");
}

static void playing_init() {
    game_manager_find();
    uint8_t* camera = find_pattern("40 55 56 57 48 8D 6C 24 B9 48 81 EC D0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 27 80 79 10 00 48 8B F2 48 8B F9 0F 84");
    g_stored = find_pattern("40 53 48 83 EC 20 48 8B D9 48 8B 49 28 48 8B 01 FF 50 50 48 8B 4B 28 0F B6 50 08 88 93 89 0F 00 00");
    if (!camera || !g_stored || !game_manager_ptr() ||
        MH_CreateHook(camera, (void*)hk_camera, (void**)&o_camera) != MH_OK)
        return logf("look: no saving while playing (%d %d %d)", !!camera, !!g_stored, !!game_manager_ptr());
    g_camera_at = camera;
    logf("look: F1 held saves the playing character's");
}

void look_init() {
    static bool done;
    if (done) return;
    done = true;
    looks_import(data_dir());
    xinput_init();       // the pad, for our shortcuts,
    xinput_game_hook();  // and to keep them from the game
    uint8_t* update = find_pattern(
        "40 53 56 57 48 83 EC 60 0F 29 74 24 50 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 40 49 8B F9 4C 8B 89 C0 00 00 00 "
        "41 0F B6 F0 41 80 B9 D6 12 00 00 00");
    // Where the game itself does each of these, so a version that keeps things elsewhere isn't touched.
    uint8_t* open = find_pattern("48 8B E9 48 8B 89 C0 00 00 00 48 81 C1 28 3B 00 00 E8");
    uint8_t* leave = find_pattern(
        "48 8B CB E8 ?? ?? ?? ?? 48 8B C8 48 8B 10 FF 92 20 01 00 00 48 85 C0 74 2B 48 8B 10 48 8B C8 FF 92 80 00 00 00 "
        "48 8B C8 E8 ?? ?? ?? ?? 48 85 C0 74 12 4C 8B 00 48 8D 54 24 30 48 8B C8 41 FF 90 80 01 00 00");
    uint8_t* copy = find_pattern("48 8B 8F F8 00 00 00 4C 8D 44 24 70 8D 56 02 48 81 C1 20 3E 00 00 E8");
    uint8_t* choose = find_pattern("48 63 C2 44 89 84 81 08 01 00 00 83 FA 09 0F 87");
    if (!update || !open || !leave || !copy || !choose) {
        logf("look: creation screen not found (%d %d %d %d %d): unknown game version?", !!update, !!open, !!leave, !!copy, !!choose);
        return;
    }
    g_resolve = (ResolveFn)call_target(leave + 3);
    g_face_of = (FaceFn)call_target(leave + 40);
    g_apply = (ApplyFn)call_target(copy + 22);
    g_choose = (ChooseFn)choose;
    uint8_t *make = find_pattern(SHAPE_MAKE), *read = find_pattern(SHAPE_READ), *set = find_pattern(SHAPE_SET);
    if (make && read && set) {
        g_shape_make = (MakeFn)make;
        g_shape_read = (ShapeFn)read;
        g_shape_set = (ShapeFn)set;
    } else {
        logf("look: no import or export (%d %d %d)", !!make, !!read, !!set);
    }
    if (MH_CreateHook(update, (void*)hk_update, (void**)&o_update) != MH_OK) {
        logf("look: hook FAILED");
        return;
    }
    playing_init();
    g_update_at = update;
    logf("look: ready, creation screen at rva %llx", (unsigned long long)(update - (uint8_t*)game_base()));
}

// Off: both places are the game's own code again, and no shortcut does anything.
void look_switch(bool on) {
    if (!g_update_at || on == !!g_on) return;
    if (!on) InterlockedExchange(&g_on, 0);
    bool ok = true;
    for (uint8_t* p : {g_update_at, g_camera_at})
        if (p) ok = (on ? MH_EnableHook(p) : MH_DisableHook(p)) == MH_OK && ok;
    if (on) InterlockedExchange(&g_on, 1);
    logf("look: presets %s%s", on ? "on" : "off", ok ? "" : ", but not all of it could be set");
}

// On the creation screen, X and Y with L3 held are ours, until they're let go.
void look_hide_from_game(DWORD user, WORD* b) {
    static volatile WORD hidden_by[XUSER_MAX_COUNT];  // per pad: an idle second pad mustn't clear it
    volatile WORD& hidden = hidden_by[user % XUSER_MAX_COUNT];
    WORD h = hidden & *b;
    if (screen_open() && (*b & XINPUT_GAMEPAD_LEFT_THUMB)) h |= *b & (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y);
    hidden = h;
    *b &= ~h;
}

void look_draw(float px, float py, float pw) {
    const bool fresh = g_on && g_note && GetTickCount64() - g_note_at < 3000;
    if (!screen_open() && !fresh) return;
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 20), ImGuiCond_Always, ImVec2(0.5f, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Look", nullptr, fl))
        ImGui::TextUnformatted(fresh ? g_note : g_hint);
    ImGui::End();
}

}  // namespace pm
