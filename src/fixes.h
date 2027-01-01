// The jump fix, the logo skip, starting offline, the faster menu, the look presets and the borderless window: their settings file and the machine code of the jump fix, without
// Windows headers, so the app (updater/), the DLL and tests/fixes_test.cpp share them.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace pm {

struct Fixes {
    bool jump = true, logos = true, offline = true, menu = true, looks = true, borderless = true;  // on without a settings file: installing the mod is enough
};

// fixes.txt, beside the mod's other settings. The app writes it, the DLL reads it.
inline int fixes_format(const Fixes& f, char* out, size_t n) {
    return snprintf(out, n, "jumpfix=%d\nskiplogos=%d\noffline=%d\nfastermenu=%d\nlookpresets=%d\nborderless=%d\n", f.jump ? 1 : 0, f.logos ? 1 : 0, f.offline ? 1 : 0, f.menu ? 1 : 0,
                    f.looks ? 1 : 0, f.borderless ? 1 : 0);
}
// False: not a whole file of ours, *out is left as it was.
inline bool fixes_parse(const char* text, Fixes* out) {
    int jump, logos, offline = 1, menu = 1, looks = 1, borderless = 1;  // older files end before these
    if (sscanf(text, "jumpfix=%d skiplogos=%d offline=%d fastermenu=%d lookpresets=%d borderless=%d", &jump, &logos, &offline, &menu, &looks, &borderless) < 2) return false;
    out->jump = jump != 0;
    out->logos = logos != 0;
    out->offline = offline != 0;
    out->menu = menu != 0;
    out->looks = looks != 0;
    out->borderless = borderless != 0;
    return true;
}

// Held by the DLL while the jump fix is in place in the game; the app shows it.
#define JUMPFIX_SIGNAL L"Local\\DS2FreecamJumpFixOn"
// The same for the game's window, while it's borderless.
#define BORDERLESS_SIGNAL L"Local\\DS2FreecamBorderlessOn"

// The code that runs in the middle of the game's jump sum (fixes.cpp): xmm0 becomes the character's
// steady speed, then on to `next`. rdi is the game's PlayerGameParamCalculator, +0x10 its character.
// Only xmm0 changes; if anything on the way is missing, not even that.
const int JUMP_CODE_SIZE = 64;
inline int jump_code(uint8_t* out, const void* next) {
    static const uint8_t code[] = {
        0x50,                                            // push rax
        0x48, 0x8B, 0x47, 0x10,                          // mov rax,[rdi+10]
        0x48, 0x85, 0xC0, 0x74, 0x20,                    // null: to the pop
        0x48, 0x8B, 0x80, 0xF8, 0x00, 0x00, 0x00,        // mov rax,[rax+F8]
        0x48, 0x85, 0xC0, 0x74, 0x14,
        0x48, 0x8B, 0x80, 0xF0, 0x00, 0x00, 0x00,        // mov rax,[rax+F0]  (MorphemeChrCtrl)
        0x48, 0x85, 0xC0, 0x74, 0x08,
        0xF3, 0x0F, 0x10, 0x80, 0x98, 0x37, 0x00, 0x00,  // movss xmm0,[rax+3798]
        0x58,                                            // pop rax
        0xFF, 0x25, 0x00, 0x00, 0x00, 0x00,              // jmp [the address that follows]
    };
    static_assert(sizeof code + 8 <= JUMP_CODE_SIZE, "");
    memcpy(out, code, sizeof code);
    const uint64_t to = (uint64_t)(uintptr_t)next;
    memcpy(out + sizeof code, &to, 8);
    return (int)sizeof code + 8;
}

}  // namespace pm
