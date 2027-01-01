// Native checks of the jump fix and the settings (src/fixes.h).
#include "fixes.h"
using namespace pm;
static int fails;
static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
#if defined(__x86_64__) && defined(__linux__)
#include <sys/mman.h>
// Runs the jump fix's code as the game would reach it: rdi the calculator, xmm0 the noisy speed.
static float run(void* calc, float noisy) {
    auto* m = (uint8_t*)mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    m[0] = 0xC3;  // what comes next: ret
    jump_code(m + 16, m);
    const float got = ((float (*)(void*, float))(m + 16))(calc, noisy);  // (rdi and xmm0 are this call's arguments)
    munmap(m, 4096);
    return got;
}
static void run_tests() {
    static uint8_t calc[0x20], chr[0x200], anim[0x200], morpheme[0x4000];
    auto put = [](uint8_t* at, void* p) { memcpy(at, &p, sizeof p); };
    const float steady = 6.15f;
    memcpy(morpheme + 0x3798, &steady, 4);
    check(run(calc, 5.5f) == 5.5f, "no character: the game's own speed");
    put(calc + 0x10, chr);
    check(run(calc, 5.5f) == 5.5f, "no animation: the game's own speed");
    put(chr + 0xF8, anim);
    check(run(calc, 5.5f) == 5.5f, "no morpheme: the game's own speed");
    put(anim + 0xF0, morpheme);
    check(run(calc, 5.5f) == steady, "the steady speed goes in");
}
#else
static void run_tests() {}
#endif
int main() {
    run_tests();
    Fixes f, r;
    check(f.jump && f.logos && f.offline && f.menu && f.looks && f.borderless, "all on without a file");
    char t[128];
    f.jump = f.offline = f.menu = f.looks = f.borderless = false;
    fixes_format(f, t, sizeof t);
    check(fixes_parse(t, &r) && !r.jump && r.logos && !r.offline && !r.menu && !r.looks && !r.borderless, "the settings come back as saved");
    check(!fixes_parse("jumpfix=1\nskip", &r) && !r.jump, "half a file changes nothing");
    check(fixes_parse("jumpfix=0\nskiplogos=0\n", &r) && !r.logos && r.offline, "an older file: offline is on");
    check(fixes_parse("jumpfix=0\nskiplogos=0\noffline=0\n", &r) && !r.offline && r.menu, "a file from before the faster menu: it's on");
    check(fixes_parse("jumpfix=0\nskiplogos=0\noffline=0\nfastermenu=0\n", &r) && !r.menu && r.looks, "a file from before the presets' switch: they're on");
    check(fixes_parse("jumpfix=0\nskiplogos=0\noffline=0\nfastermenu=0\nlookpresets=0\n", &r) && !r.looks && r.borderless, "a file from before the borderless window: it's on");
    if (!fails) printf("fixes ok\n");
    return fails;
}
