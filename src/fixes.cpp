// Small fixes to the game itself. The first two are after the "SotFS BabyJump & No-logo" mod by pseudostripy, B3LYP
// and r3sus (MIT, https://github.com/pseudostripy/bbj_mod_sotfs), so that one isn't needed. As the
// stick deadzone they go by a settings file (fixes.h) and work with the app closed.
//
// The jump: the game sets how far a jump goes from the running speed at that moment, 5.9 (shortest)
// to 6.15 (longest). It takes that speed from the character's last movement, which is noisy, so now
// and then a sprinting jump comes out short. Its animation has the same speed without the noise
// (PlayerCtrl+0xF8 -> +0xF0 -> +0x3798). In PlayerGameParamCalculator's sum (rva 0x381db0 in Scholar
// 1.03), that one goes in just before the noisy one is stored. Unlike the original, it's the speed of
// the character that jumps, not always the player's.
//
// The logos: the game skips them itself when it comes back to the title screen, by a flag that says
// they've been shown. It's set before the game starts.
//
// Offline: the game signs in to its servers only once Steam says it's online (ISteamUser::BLoggedOn).
// Its network code asks in two places, at the start (rva 0xa54c50 in Scholar 1.03) and when Steam
// reports a connection (0xa549e0), and notes a yes at +0x199, which everything online goes by. Here
// both take the answer as no, as with Steam in offline mode. Steam itself isn't touched, and the
// game's third question, before it loads the achievements, still gets the true answer.
//
// The faster menu: after "Faster Menu" in SilkySouls2 by Shilkey (borgCode) (MIT, https://github.com/borgCode/SilkySouls2),
// but done another way. That one jumps from the title straight to the main menu, over everything between. At the
// first start that would leave out loading the saved settings, and always the title screen's own switch to offline.
// Here the title's steps (FeStateTitle's FeSubState... classes) all still run, and only the waiting goes:
//   - the title doesn't wait for a button (FeSubStateTitleMain, rva 0xfed90 in Scholar 1.03);
//   - it doesn't wait for the picture to fade in, two seconds (FeOperatorTitle, 0xef390);
//   - when the game finds it's offline (FeSubStateTitleSteamNetworkCheck, 0xf93e0), it goes on to the main menu
//     (step 0x47) and not to the messages about that (0x24 and 0x29, then 0x2a).
// Only the offline answers are led elsewhere. When the game is online, it signs in as always.
#include "common.h"
#include "fixes.h"
#include "MinHook.h"

namespace pm {

static Fixes g_fixes;

static void read_fixes() {
    char text[128];
    if (read_data_file(L"fixes.txt", text, sizeof text)) fixes_parse(text, &g_fixes);
}

static uint8_t* g_offline[2];  // where the game looks at Steam's answer, once changed

// Before the game's own code runs: it asks early on.
static void start_offline() {
    // The answer comes back in al, then: test al,al; je (not online).
    uint8_t* started = find_pattern("4C 8B 00 48 8B C8 41 FF 50 08 84 C0 74 2F 48 8D 9F 60 01 00 00");
    uint8_t* reported = find_pattern("48 8B 10 48 8B C8 FF 52 08 84 C0 74 36 C6 83 99 01 00 00 01");
    if (!started || !reported) {
        logf("offline: not found: unknown game version?");
        return;
    }
    uint8_t* tests[2] = {started + 10, reported + 9};
    // They're close together, maybe in one page of memory: both unlocked, both changed, both locked again.
    DWORD old[2];
    if (!VirtualProtect(tests[0], 2, PAGE_EXECUTE_READWRITE, &old[0])) {
        logf("offline: couldn't be set");
        return;
    }
    const bool both = VirtualProtect(tests[1], 2, PAGE_EXECUTE_READWRITE, &old[1]);
    if (both) {
        for (int i = 0; i < 2; i++) {
            tests[i][0] = 0x30;  // test al,al -> xor al,al: never online
            FlushInstructionCache(GetCurrentProcess(), tests[i], 2);
            g_offline[i] = tests[i];
        }
        VirtualProtect(tests[1], 2, old[1], &old[1]);
    }
    VirtualProtect(tests[0], 2, old[0], &old[0]);
    if (!both) {
        logf("offline: couldn't be set");
        return;
    }
    logf("offline: the game takes Steam as offline");
}

struct MenuByte {
    const char* pattern;
    int offset;
    uint8_t was, now;
    uint8_t* at;
};
static MenuByte g_menu[] = {
    // test al,al; je (no button yet) -> or al,C0: always pressed
    {"84 C0 0F 84 ?? ?? ?? ?? 48 8D 4B 18 E8 ?? ?? ?? ?? 48 8B CF E8", 0, 0x84, 0x0C, nullptr},
    // test al,al; jne (still fading) -> xor al,al: never
    {"E8 ?? ?? ?? ?? 84 C0 75 EA 48 8B 4F 38 33 D2 48 8B 01 FF 10 C7 47 30 04 00 00 00", 5, 0x84, 0x30, nullptr},
    // the step after answer 2 (Steam is offline) and after answer 3
    {"C7 40 08 24 00 00 00 C6 40 0C 01 C7 40 10 FF FF FF FF 48 89 28 C7 40 20 02 00 00 00", 3, 0x24, 0x47, nullptr},
    {"C7 40 08 29 00 00 00 C6 40 0C 01 C7 40 10 FF FF FF FF 48 89 28 C7 40 20 03 00 00 00", 3, 0x29, 0x47, nullptr},
};

static bool find_menu() {
    for (MenuByte& m : g_menu) {
        uint8_t* p = find_pattern(m.pattern);
        if (!p) return false;
        m.at = p + m.offset;
    }
    return true;
}

// One byte in each place, so it can change while the game runs. It counts from the next title screen.
static void faster_menu() {
    static int found = -1;  // not looked for yet
    static bool on;
    if (g_fixes.menu == on || !found) return;
    if (found < 0) {
        found = find_menu();
        if (!found) {
            logf("faster menu: not found: unknown game version?");
            return;
        }
    }
    bool ok = true;
    for (MenuByte& m : g_menu) {
        DWORD old;
        if (!VirtualProtect(m.at, 1, PAGE_EXECUTE_READWRITE, &old)) {
            ok = false;
            continue;
        }
        *m.at = g_fixes.menu ? m.now : m.was;
        VirtualProtect(m.at, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), m.at, 1);
    }
    on = g_fixes.menu;
    logf("faster menu: %s%s", on ? "on" : "off", ok ? "" : ", but not all of it could be set");
}

static void skip_logos() {
    uint8_t* p = find_pattern("33 C0 38 05 ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 01 0F 95 C0 89 41 10");
    if (!p) {
        logf("logos: not found: unknown game version?");
        return;
    }
    int32_t to;
    memcpy(&to, p + 4, 4);
    p[8 + to] = 1;
    logf("logos: skipped");
}

void fixes_early() {
    read_fixes();
    if (g_fixes.logos) skip_logos();
    if (g_fixes.offline) start_offline();
    faster_menu();
}

// 0: not there; 1: there, the game's own code; 2: the original mod is in it already.
static int find_jump(uint8_t** store) {
    // addss, shufps, sqrtps, movaps [rsp+20],xmm0 (the store), call [rax+20], movss xmm6,[rsp+20]
    uint8_t* p = find_pattern("F3 0F 58 C8 0F C6 C9 00 0F 51 C1 0F 29 44 24 20 FF 50 20 F3 0F 10 74 24 20");
    if (p) {
        *store = p + 11;
        return 1;
    }
    // The mod's jump over the same 16 bytes.
    return find_pattern("49 BA ?? ?? ?? ?? ?? ?? ?? ?? 41 FF E2 90 90 90 FF 50 20 F3 0F 10 74 24 20") ? 2 : 0;
}

static bool hook_jump(uint8_t* store) {
    // The store is 5 bytes, just what MinHook replaces.
    // MinHook wants a hook that can run already, and only then says where to go next.
    uint8_t* code = (uint8_t*)VirtualAlloc(nullptr, JUMP_CODE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    void* next = nullptr;
    if (!code || MH_CreateHook(store, code, &next) != MH_OK) return false;
    jump_code(code, next);
    DWORD old;
    return VirtualProtect(code, JUMP_CODE_SIZE, PAGE_EXECUTE_READ, &old) && FlushInstructionCache(GetCurrentProcess(), code, JUMP_CODE_SIZE);
}

void fixes_poll() {
    static int found = -1;  // not looked for yet
    static uint8_t* store;
    static bool on;
    static HANDLE signal, borderless_signal;
    read_fixes();
    look_switch(g_fixes.looks);
    signal_app(&borderless_signal, BORDERLESS_SIGNAL, borderless_poll(g_fixes.borderless));
    if (g_offline[0]) {  // once: did the change outlast the game's own start?
        if (g_offline[0][0] != 0x30 || g_offline[1][0] != 0x30) logf("offline: the game's code was put back");
        g_offline[0] = nullptr;
    }
    faster_menu();
    if (g_fixes.jump && found < 0) {
        found = find_jump(&store);
        if (found == 1 && !hook_jump(store)) found = 0, logf("baby jump fix: hook FAILED");
        else if (found == 2) logf("baby jump fix: the Baby Jump mod is doing it");
        else if (!found) logf("baby jump fix: not found: unknown game version?");
    }
    if (found == 1 && g_fixes.jump != on) {
        const MH_STATUS st = g_fixes.jump ? MH_EnableHook(store) : MH_DisableHook(store);
        if (st == MH_OK) {
            on = g_fixes.jump;
            logf("baby jump fix: %s", on ? "on" : "off");
        } else {
            found = 0;
            logf("baby jump fix: couldn't be switched (%d)", (int)st);
        }
    }
    signal_app(&signal, JUMPFIX_SIGNAL, on || (found == 2 && g_fixes.jump));
}

}  // namespace pm
