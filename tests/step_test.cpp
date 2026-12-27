#include "stepmath.h"
#include <cstdio>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static int run(pm::StepKey& k, bool held, bool frozen, int frames, float dt = 1 / 60.0f) {
    int n = 0;
    for (int i = 0; i < frames; i++) n += k.frame(held, frozen, dt);
    return n;
}

int main() {
    pm::StepKey k;
    CHECK(run(k, false, true, 60) == 0);
    CHECK(run(k, true, true, 10) == 1);  // a tap is one frame, however many it's held for
    CHECK(run(k, false, true, 5) == 0);
    CHECK(run(k, true, true, 1) == 1);   // and again
    int held = run(k, true, true, 120);  // 2 s more: 0.4 s, then ten a second
    CHECK(held >= 15 && held <= 17);
    CHECK(run(k, false, true, 5) == 0);
    CHECK(run(k, true, false, 60) == 0);  // not frozen
    CHECK(run(k, true, true, 60) == 0);   // held into the freeze: waits for a new press
    CHECK(run(k, false, true, 1) == 0 && run(k, true, true, 1) == 1);
    pm::StepKey slow;  // a slow game never steps on two frames in a row while held
    run(slow, true, true, 1);
    bool prev = false;
    for (int i = 0; i < 100; i++) {
        bool s = slow.frame(true, true, 0.05f);
        CHECK(!(s && prev));
        prev = s;
    }
    pm::ResetKey r;
    int rows = 0, tabs = 0;
    auto hold = [&](bool held, bool open, int frames) {
        rows = tabs = 0;
        for (int i = 0; i < frames; i++) {
            auto w = r.frame(held, open, 1 / 60.0f);
            rows += w == pm::ResetKey::ROW;
            tabs += w == pm::ResetKey::TAB;
        }
    };
    hold(true, true, 20);  // a tap: the row only
    CHECK(rows == 1 && tabs == 0);
    hold(false, true, 5);
    CHECK(rows == 0 && tabs == 0);
    hold(true, true, 200);  // held: the row, then the tab, once
    CHECK(rows == 1 && tabs == 1);
    hold(false, true, 1);
    hold(true, false, 60);  // the panel is closed
    CHECK(rows == 0 && tabs == 0);
    hold(true, true, 60);  // and opens with it held: nothing until a new press
    CHECK(rows == 0 && tabs == 0);
    if (!fails) puts("step: ok");
    return fails != 0;
}
