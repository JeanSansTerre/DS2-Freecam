// The one-button cycle: normal game -> world frozen, camera flying -> camera left where it is,
// game running -> normal. F11 on the keyboard, L3+R3 on the pad (not L3+Y, which is
// DebugManager's, so both can be installed).
//
// The freeze is the game's own. While you are in the world, GameManagerImp's update tests a
// byte on itself (+0x2461) each frame; when it's set, the game clears it and runs a short
// update instead of the full one: every time step is 0, characters, enemies, objects and
// effects stand still, and the camera and the picture go on. The game uses this to wait for a
// piece of map that hasn't loaded yet. We set the byte once per frame while frozen, so there is
// no code patch, and the world runs again on the first frame we don't set it.
//
// Because it's a wait for the map, the short update also runs the "now loading" icon
// (FeGroupNowLoadingIcon), which after 13 s brings up a full loading screen that never ends.
// Its update is hooked and skipped while we hold the world frozen; without that hook we don't
// freeze at all. The game also can't act on Alt+F4 while paused, so Alt+F4 ends the freeze.
#include "common.h"
#include "camera.h"
#include "shots.h"
#include "stepmath.h"
#include "imgui.h"
#include "MinHook.h"
#include <stdio.h>
#include <string.h>

namespace pm {

static const size_t GM_STATE = 0x24AC;         // int: 0x1E while in the world
static const size_t GM_TRANSITION = 0x24B1;    // byte: 1 state change, 2 warp, 4 quit to title
static const int STATE_IN_WORLD = 0x1E;

enum Mode { NORMAL, FROZEN, LOCKED };
static Mode g_mode = NORMAL;
static size_t g_pause_off;     // offset of the pause byte in GameManagerImp (0: not found)
static volatile LONG g_cycle;  // presses not yet handled
static volatile bool g_holding;  // we are freezing the world
static volatile bool g_stepping;  // it's moving on by one frame
static StepKey g_step;
static bool g_step_once;  // asked for by the mod itself
static float g_note_t;

typedef void(__fastcall* IconFn)(void* self, float dt);
static IconFn o_loading_icon;
static void __fastcall hk_loading_icon(void* self, float dt) {
    if (!g_holding) o_loading_icon(self, dt);
}

static bool hook_loading_icon() {
    // FeGroupNowLoadingIcon's per-frame update, from its first instruction.
    uint8_t* f = find_pattern("48 8B C4 53 48 81 EC 00 01 00 00 48 83 79 60 00 0F 29 70 E8 48 8B D9 0F 28 F1 0F 85");
    bool ok = f && MH_CreateHook(f, (void*)hk_loading_icon, (void**)&o_loading_icon) == MH_OK && MH_EnableHook(f) == MH_OK;
    logf("freecam: loading icon update %s", ok ? "hooked" : f ? "hook FAILED: no freeze" : "not found: no freeze");
    return ok;
}

void freecam_init() {
    // cmp [rsi+pause],bl; je +17h; mov rdx,rbp; mov rcx,rsi; mov byte [rsi+x],1; call paused_update
    if (uint8_t* p = find_pattern("38 9E ?? ?? 00 00 74 17 48 8B D5 48 8B CE C6 86 ?? ?? 00 00 01 E8")) {
        g_pause_off = *(uint32_t*)(p + 2);
        logf("freecam: the game's pause test at rva %llx, byte +%llx", (unsigned long long)(p - (uint8_t*)game_base()),
             (unsigned long long)g_pause_off);
    } else {
        logf("freecam: the game's pause test not found (unknown game version?): no freeze");
    }
    if (g_pause_off && !hook_loading_icon()) g_pause_off = 0;
}

void freecam_step_once() { g_step_once = true; }

void freecam_cycle() { InterlockedIncrement(&g_cycle); }

// GameManagerImp while the player is in the world and staying there, else null.
static uint8_t* world() {
    uintptr_t* p = game_manager_ptr();
    uint8_t* gm = p ? (uint8_t*)*p : nullptr;
    if (!gm || *(int*)(gm + GM_STATE) != STATE_IN_WORLD || (gm[GM_TRANSITION] & 7)) return nullptr;
    return gm;
}

bool freecam_in_world() { return world() != nullptr; }
bool freecam_locked() { return g_mode == LOCKED; }
bool freecam_holding() { return g_holding && !g_stepping; }

static void set_mode(Mode m) {
    g_mode = m;
    g_note_t = 3.0f;
    g_holding = m == FROZEN && g_pause_off;
    g_stepping = false;
    // One at a time under the camera's lock, so the hook never sees neither between the two.
    camera_lock();
    camera_set_locked(m == LOCKED);
    g_photo_mode = m == FROZEN;
    camera_unlock();
    logf("freecam: %s", m == FROZEN ? (g_pause_off ? "world frozen, camera flying" : "camera flying, no freeze")
                        : m == LOCKED ? "camera locked, game running" : "normal");
}

void freecam_frame(const Pad& pad, float dt) {
    static bool prev;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    bool down = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_F11) & 0x8000);
    if (down && !prev) freecam_cycle();
    prev = down;
    if (g_note_t > 0) g_note_t -= dt;
    if (g_mode == FROZEN && pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_MENU) & 0x8000) &&
        (GetAsyncKeyState(VK_F4) & 0x8000)) {
        logf("freecam: Alt+F4: unfreezing so the game can close");
        set_mode(NORMAL);
        return;
    }

    uint8_t* gm = world();
    LONG presses = InterlockedExchange(&g_cycle, 0);
    if (!gm) {  // a loading screen, a warp or the title: the game's own camera, running
        if (g_mode != NORMAL) set_mode(NORMAL);
        return;
    }
    if ((presses & 1) && camera_hooked()) set_mode(g_mode == NORMAL ? FROZEN : g_mode == FROZEN ? LOCKED : NORMAL);
    // A step: the byte is left clear once, so the game's next update is a whole one of a single
    // frame. The camera is ours all along, and the loading icon stays skipped.
    g_stepping = g_step.frame(pad.step, g_holding, dt) || (g_holding && g_step_once);
    g_step_once = false;
    if (g_holding && !g_stepping) *(volatile uint8_t*)(gm + g_pause_off) = 1;
}

void freecam_off() {
    InterlockedExchange(&g_cycle, 0);
    if (g_mode != NORMAL) set_mode(NORMAL);
    g_note_t = 0;
}

void freecam_draw(float px, float py, float pw) {
    if (g_note_t <= 0) return;
    char s[96];
    if (g_mode == FROZEN)
        snprintf(s, sizeof s, "%s   (L3+A or %c: settings, Y or %c: next frame)", g_pause_off ? "World frozen: free camera" : "Free camera (freeze not available)",
                 key_letter(SC_H), key_letter(SC_N));
    else
        snprintf(s, sizeof s, "%s   (L3+A or %c: settings)", g_mode == LOCKED ? "Camera locked: game running" : "Normal camera",
                 key_letter(SC_H));
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 20), ImGuiCond_Always, ImVec2(0.5f, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Freecam mode", nullptr, fl)) ImGui::TextUnformatted(s);
    ImGui::End();
}

}  // namespace pm
