// Hides the player's character: body, armour, weapons and shadow aren't drawn, while the character
// itself stays where it is, so the map around it stays loaded. L3+LB, F3 or the Misc panel's row,
// in every camera mode, also while the world is frozen.
//
// This is the game's own switch (read in the Scholar 1.03 exe). CharacterCtrl +0x471 is a byte of
// reasons not to draw a character: 1 is its setVisible (vtable +0x1D8), 2, 4 and 8 are others. When
// it changes, the game copies "any reason" to the body model (+0xF0 -> +0x490, 1: hidden) and the
// opposite to the equipment model (+0x378 -> its model -> +0xE89, 0: hidden), and both models' draw
// functions test their byte each time. We use a reason bit the game doesn't, so its own hiding goes
// on working and never undoes ours. Status effects drawn on the body also stop with that byte.
//
// The game's update drops the equipment model's render item while it's hidden, and makes it again
// once it's shown. In a frozen world that update doesn't run: showing her there lets one frame by.
#include "common.h"
#include "imgui.h"
#include <stdio.h>

namespace pm {

static const uint8_t OUR_REASON = 0x10;
static const size_t ASM_RENDER_ITEM = 0xE60;  // the equipment model's render item (null: none)

// Offsets, read out of the game's setVisible.
static uint32_t g_reasons, g_body, g_body_hidden, g_equip, g_equip_model_slot, g_equip_shown;
static bool g_found;
static bool g_hidden;   // wanted (render thread)
static float g_note_t;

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

void hide_init() {
    uint8_t* f = find_pattern(
        "48 83 EC 28 0F B6 81 ?? ?? 00 00 84 D2 75 04 0C 01 EB 02 24 FE 3A 81 ?? ?? 00 00 74 4F "
        "48 8B 91 ?? ?? 00 00 88 81 ?? ?? 00 00 48 85 D2 74 0B 84 C0 0F 95 C0 88 82 ?? ?? 00 00 "
        "48 8B 91 ?? ?? 00 00 48 85 D2 74 26 80 B9 ?? ?? 00 00 00 48 8B 02 48 8B CA 48 89 5C 24 20 0F 94 C3 "
        "FF 90 ?? ?? 00 00 88 98 ?? ?? 00 00");
    if (!f) {
        logf("hide: the character's visibility switch not found (unknown game version?)");
        return;
    }
    g_reasons = *(uint32_t*)(f + 7);
    g_body = *(uint32_t*)(f + 32);
    g_body_hidden = *(uint32_t*)(f + 54);
    g_equip = *(uint32_t*)(f + 61);
    g_equip_model_slot = *(uint32_t*)(f + 93);
    g_equip_shown = *(uint32_t*)(f + 99);
    g_found = true;
    logf("hide: visibility switch at rva %llx, byte +%x", (unsigned long long)(f - (uint8_t*)game_base()), g_reasons);
}

bool hide_available() { return g_found; }
bool hide_on() { return g_hidden; }

void hide_set(bool on) {
    if (!g_found || on == g_hidden) return;
    g_hidden = on;
    g_note_t = 3.0f;
    logf("hide: character %s", on ? "hidden" : "shown");
}

static uint8_t* equip_model(uint8_t* pc) {
    typedef uint8_t*(__fastcall * GetFn)(void*);
    uint8_t* e = deref(pc, g_equip);
    GetFn get = (GetFn)deref(deref(e, 0), g_equip_model_slot);
    uint8_t* m = get ? get(e) : nullptr;
    return m && readable(m + ASM_RENDER_ITEM, g_equip_shown + 1 - ASM_RENDER_ITEM) ? m : nullptr;
}

// Each frame: a new character (after a loading screen) is hidden too, and anything in the game
// that writes the models' bytes directly doesn't bring her back.
static void apply() {
    uintptr_t* g = game_manager_ptr();
    uint8_t* pc = g && readable(g, 8) ? deref((uint8_t*)*g, 0xD0) : nullptr;
    if (!pc || !readable(pc + g_reasons, 1)) return;
    uint8_t old = pc[g_reasons];
    uint8_t now = g_hidden ? old | OUR_REASON : old & ~OUR_REASON;
    if (now == old && !g_hidden) return;  // shown, and nothing of ours to undo
    pc[g_reasons] = now;
    uint8_t* body = deref(pc, g_body);
    if (body && readable(body + g_body_hidden, 1)) body[g_body_hidden] = now != 0;
    if (uint8_t* m = equip_model(pc)) {
        m[g_equip_shown] = now == 0;
        if (now == 0 && !*(void**)(m + ASM_RENDER_ITEM)) freecam_step_once();
    }
}

void hide_frame(const Pad& pad, float dt) {
    static bool prev;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    bool down = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_F3) & 0x8000);
    bool press = pad.hide || (down && !prev);
    prev = down;
    if (press && freecam_in_world()) hide_set(!g_hidden);
    if (g_note_t > 0) g_note_t -= dt;
    if (g_found) apply();
}

void hide_off() {
    g_hidden = false;
    g_note_t = 0;
    if (g_found) apply();
}

void hide_draw(float px, float py, float pw) {
    if (g_note_t <= 0) return;
    ImGui::SetNextWindowPos(ImVec2(px + pw / 2, py + 70), ImGuiCond_Always, ImVec2(0.5f, 0));  // under the camera mode's
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Character hidden", nullptr, fl))
        ImGui::TextUnformatted(g_hidden ? "Character hidden   (L3+LB or F3: show)" : "Character shown");
    ImGui::End();
}

}  // namespace pm
