// Saves the look made on the character creation screen and puts it back there on another character:
// L3+X or F1 saves, L3+Y or F2 loads, L3+RB or F4 loads all but the gender. One look, in look.txt with the mod's
// other files; the one before it stays in look-previous.txt. F1 held for a second while playing saves the look of
// the character being played, so one from an older save can be used again.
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
// None of this needs the app open; without it there's no text on screen, so a sound says what happened.
#include "common.h"
#include "imgui.h"
#include "look.h"
#include "MinHook.h"

namespace pm {

static const size_t TOP_DATA = 0xC0, TOP_CLOSING = 0x19C, DATA_STATE = 0x3B28, DATA_DOUBLE = 0x3E20, STATE_CHOICES = 0x108;

typedef void(__fastcall* UpdateFn)(uint8_t* top, float dt, bool active, void* input);
typedef uint8_t*(__fastcall* ResolveFn)(uint32_t* handle);
typedef uint8_t*(__fastcall* FaceFn)(uint8_t* model);
typedef bool(__fastcall* RecordFn)(uint8_t* face, uint8_t* rec);
typedef bool(__fastcall* ApplyFn)(uint8_t* models, int which, const uint8_t* rec);
typedef void(__fastcall* ChooseFn)(uint8_t* state, int which, int value);
typedef uint8_t*(__fastcall* GetFn)(uint8_t* self);

static UpdateFn o_update;
static ResolveFn g_resolve;
static FaceFn g_face_of;
static ApplyFn g_apply;
static ChooseFn g_choose;

typedef void(__fastcall* CameraFn)(uint8_t* self, float* dt);
static CameraFn o_camera;
static uint8_t* g_stored;  // the character model's own function that gives the record a save holds

static volatile ULONGLONG g_seen;  // when the screen last updated
static const char* volatile g_note;
static volatile ULONGLONG g_note_at;
static volatile LONG g_have;       // a look is saved
static Look g_wait;                // just loaded, looked at again once the model has been rebuilt
static int g_wait_tries;
static ULONGLONG g_wait_at;

static void note(const char* text, bool ok = false) {
    g_note = text;
    g_note_at = GetTickCount64();
    if (!mod_on()) MessageBeep(ok ? MB_OK : MB_ICONHAND);
    logf("look: %s", text);
}

static uint8_t* call_target(uint8_t* call) { return call + 5 + *(int32_t*)(call + 1); }
static uint8_t* virt(uint8_t* o, size_t slot) { return (*(GetFn**)o)[slot / 8](o); }

// The double's face, or null while its model is being loaded.
static uint8_t* face_of_double(uint8_t* data) {
    uint32_t* h = (uint32_t*)(data + DATA_DOUBLE);
    if (!(*h & 0xFFFFF80)) return nullptr;
    uint8_t* c = g_resolve(h);
    if (!c) return nullptr;
    uint8_t* ctrl = virt(c, 0x120);
    uint8_t* model = ctrl ? virt(ctrl, 0x80) : nullptr;
    uint8_t* face = model ? g_face_of(model) : nullptr;
    // The game's functions go through these two themselves, and not every one checks them.
    uint8_t* gen = face ? *(uint8_t**)(face + 0x18) : nullptr;
    return gen && *(uint8_t**)(gen + 0x20) ? face : nullptr;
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

static bool apply_record(uint8_t* data, const uint8_t* rec) {
    if (!face_of_double(data)) return false;
    alignas(16) uint8_t buf[LOOK_RECORD + 14] = {};
    memcpy(buf, rec, LOOK_RECORD);
    return g_apply(data + DATA_DOUBLE, 0, buf);
}

static bool read_look(Look* l) {
    char text[LOOK_TEXT];
    return read_data_file(L"look.txt", text, sizeof text) && look_parse(text, l);
}

static bool file_paths(wchar_t* path, wchar_t* tmp, wchar_t* before) {
    const wchar_t* dir = data_dir();
    if (!dir[0] || lstrlenW(dir) > MAX_PATH - 24) return false;
    lstrcpyW(before, dir);
    lstrcatW(before, L"look-previous.txt");
    lstrcpyW(path, dir);
    lstrcatW(path, L"look.txt");
    lstrcpyW(tmp, path);
    lstrcatW(tmp, L".tmp");
    return true;
}

static bool write_look(const Look& l) {
    wchar_t path[MAX_PATH], tmp[MAX_PATH], before[MAX_PATH];
    char text[LOOK_TEXT];
    if (!file_paths(path, tmp, before)) return false;
    const DWORD n = (DWORD)look_format(l, text, sizeof text);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(h, text, n, &put, nullptr) && put == n;
    CloseHandle(h);
    Look old;
    if (ok && read_look(&old) && look_sum(old) != look_sum(l)) CopyFileW(path, before, FALSE);
    if (ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp);
    return false;
}

static void save(uint8_t* data) {
    Look l = {};
    if (!read_record(data, l.rec)) return note("Not ready yet, try again in a moment");
    memcpy(l.choice, data + DATA_STATE + STATE_CHOICES, sizeof l.choice);
    if (!write_look(l)) return note("The look couldn't be saved");
    g_have = 1;
    logf("look: choices %d %d %d %d %d %d %d %d", l.choice[2], l.choice[3], l.choice[4], l.choice[5], l.choice[6], l.choice[7],
         l.choice[8], l.choice[9]);
    note("Look saved", true);
}

static void load(uint8_t* data, bool with_gender) {
    Look l;
    uint8_t now[LOOK_RECORD];
    if (!read_look(&l)) return note("No saved look yet");
    if (!read_record(data, now)) return note("Not ready yet, try again in a moment");
    uint8_t* state = data + DATA_STATE;
    if (!with_gender) look_keep_gender(&l, now[LOOK_GENDER] != 0, ((int32_t*)(state + STATE_CHOICES))[2]);
    const bool other = !l.rec[LOOK_GENDER] != !now[LOOK_GENDER];
    // The menu's own way to change gender, then the look, which goes on top of the new body.
    if (other) g_choose(state, 2, l.rec[LOOK_GENDER] ? 1 : 0);
    if (!apply_record(data, l.rec)) return note("Not ready yet, try again in a moment");
    memcpy(state + STATE_CHOICES + 8, l.choice + 2, sizeof l.choice - 8);  // what the menu shows as chosen
    g_wait = l;
    g_wait_tries = other ? 6 : 1;
    g_wait_at = GetTickCount64() + 400;
    note(with_gender ? "Look loaded" : "Look loaded, gender kept", true);
}

// A little later: is it still that look? Another gender's head is loaded from the disk and may come in as
// the game makes it, so then the look goes on again.
static void look_again(uint8_t* data) {
    if (!g_wait_tries || GetTickCount64() < g_wait_at) return;
    g_wait_at = GetTickCount64() + 400;
    g_wait_tries--;
    uint8_t now[LOOK_RECORD];
    const bool there = read_record(data, now);
    const bool same = there && look_same(now, g_wait.rec);
    int first = -1, n = 0;
    if (there && !same)
        for (int i = 0; i < LOOK_RECORD; i++)
            if (now[i] != g_wait.rec[i]) n++, first = first < 0 ? i : first;
    logf("look: %s (%d bytes off, the first at %x)", same ? "it's there" : there ? "not quite there" : "the model isn't ready", n, first);
    if (there && !same && g_wait_tries) apply_record(data, g_wait.rec);
}

static void buttons(uint8_t* data) {
    static bool was_save, was_load, was_body;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool front = pid == GetCurrentProcessId();
    XINPUT_STATE st = {};
    WORD b = 0;
    for (DWORD u = 0; u < XUSER_MAX_COUNT; u++)
        if (real_get_state(u, &st) == ERROR_SUCCESS) {
            b = st.Gamepad.wButtons;
            break;
        }
    const bool l3 = (b & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
    const bool s = (l3 && (b & XINPUT_GAMEPAD_X)) || (front && (GetAsyncKeyState(VK_F1) & 0x8000));
    const bool l = (l3 && (b & XINPUT_GAMEPAD_Y)) || (front && (GetAsyncKeyState(VK_F2) & 0x8000));
    const bool f4 = front && (GetAsyncKeyState(VK_F4) & 0x8000) && !(GetAsyncKeyState(VK_MENU) & 0x8000);  // not Alt+F4
    const bool n = (l3 && (b & XINPUT_GAMEPAD_RIGHT_SHOULDER)) || f4;
    const bool do_save = s && !was_save, do_load = l && !was_load, do_body = n && !was_body;
    was_save = s;
    was_load = l;
    was_body = n;
    if (g_photo_mode || ui_panel_open()) return;  // the pad is the camera's or the settings' then
    if (do_save) save(data);
    else if (do_load) load(data, true);
    else if (do_body) load(data, false);
}

static void __fastcall hk_update(uint8_t* top, float dt, bool active, void* input) {
    uint8_t* data = *(uint8_t**)(top + TOP_DATA);
    if (data && !top[TOP_CLOSING]) {
        const ULONGLONG now = GetTickCount64();
        if (now - g_seen > 1000) {  // just opened
            Look l;
            g_have = read_look(&l);
            g_wait_tries = 0;
            logf("look: the creation screen is open");
        }
        g_seen = now;
        buttons(data);
        look_again(data);
    }
    o_update(top, dt, active, input);
}

static bool screen_open() { return GetTickCount64() - g_seen < 300; }

static void save_playing() {
    uint8_t* gm = (uint8_t*)*game_manager_ptr();
    uint8_t* chr = *(uint8_t**)(gm + 0xD0);
    uint8_t* ctrl = chr ? virt(chr, 0x120) : nullptr;
    uint8_t* model = ctrl ? virt(ctrl, 0x80) : nullptr;
    // Only a model that keeps its record the way a player's does.
    Look l;
    if (!model || (*(uint8_t***)model)[0x68 / 8] != g_stored || !look_from_record(virt(model, 0x68), &l))
        return note("This character's look couldn't be read");
    if (!write_look(l)) return note("The look couldn't be saved");
    note("This character's look is saved", true);
}

static void __fastcall hk_camera(uint8_t* self, float* dt) {
    o_camera(self, dt);
    static bool was;
    static ULONGLONG since;  // 0: this press is done with, or isn't for us
    DWORD pid = 0;
    const bool down = (GetAsyncKeyState(VK_F1) & 0x8000) && (GetWindowThreadProcessId(GetForegroundWindow(), &pid), pid == GetCurrentProcessId());
    const ULONGLONG now = GetTickCount64();
    const bool fresh = down && !was;
    if (fresh) since = now;
    was = down;
    const bool world = freecam_in_world();
    if (!down || screen_open() || g_photo_mode || ui_panel_open() || !world) since = 0;
    if (fresh) {
        logf("look: F1 while playing%s (screen %d, free camera %d, settings %d, in the world %d)", since ? "" : ", not taken", screen_open(),
             (int)g_photo_mode, ui_panel_open(), world);
        if (since) {  // no sound: nothing is saved yet
            g_note = "Keep holding F1 to save this character's look";
            g_note_at = now;
        }
    }
    if (!since || now - since < 1000) return;
    since = 0;
    save_playing();
}

static void playing_init() {
    game_manager_find();
    uint8_t* camera = find_pattern("40 55 56 57 48 8D 6C 24 B9 48 81 EC D0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 27 80 79 10 00 48 8B F2 48 8B F9 0F 84");
    g_stored = find_pattern("40 53 48 83 EC 20 48 8B D9 48 8B 49 28 48 8B 01 FF 50 50 48 8B 4B 28 0F B6 50 08 88 93 89 0F 00 00");
    if (!camera || !g_stored || !game_manager_ptr() ||
        MH_CreateHook(camera, (void*)hk_camera, (void**)&o_camera) != MH_OK || MH_EnableHook(camera) != MH_OK)
        return logf("look: no saving while playing (%d %d %d)", !!camera, !!g_stored, !!game_manager_ptr());
    logf("look: F1 held saves the playing character's");
}

void look_init() {
    static bool done;
    if (done) return;
    done = true;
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
    if (MH_CreateHook(update, (void*)hk_update, (void**)&o_update) != MH_OK || MH_EnableHook(update) != MH_OK) {
        logf("look: hook FAILED");
        return;
    }
    playing_init();
    logf("look: ready, creation screen at rva %llx", (unsigned long long)(update - (uint8_t*)game_base()));
}

// On the creation screen, X, Y and RB with L3 held are ours, until they're let go.
void look_hide_from_game(DWORD user, WORD* b) {
    static volatile WORD hidden_by[XUSER_MAX_COUNT];  // per pad: an idle second pad mustn't clear it
    volatile WORD& hidden = hidden_by[user % XUSER_MAX_COUNT];
    WORD h = hidden & *b;
    if (screen_open() && (*b & XINPUT_GAMEPAD_LEFT_THUMB)) 
        h |= *b & (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_RIGHT_SHOULDER);
    hidden = h;
    *b &= ~h;
}

void look_draw(float px, float py, float pw) {
    const bool fresh = g_note && GetTickCount64() - g_note_at < 3000;
    if (!screen_open() && !fresh) return;
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 20), ImGuiCond_Always, ImVec2(0.5f, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Look", nullptr, fl))
        ImGui::TextUnformatted(fresh    ? g_note
                               : g_have ? "Save look: L3+X or F1     Load look: L3+Y or F2     Load without gender: L3+RB or F4"
                                        : "Save look: L3+X or F1");
    ImGui::End();
}

}  // namespace pm
