// Native checks of the saved look's file (src/look.h).
#include "look.h"
using namespace pm;
static int fails;
static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
int main() {
    Look l = {}, r = {};
    for (int i = 0; i < LOOK_RECORD; i++) l.rec[i] = (uint8_t)(i * 37 + 200);
    l.rec[LOOK_FLAGS] &= 0x7F;
    for (int i = 0; i < LOOK_CHOICES; i++) l.choice[i] = i * 1000003 - 3000000;
    char t[LOOK_TEXT];
    const int n = look_format(l, t, sizeof t);
    check(n > 0 && n < LOOK_TEXT - 80, "it fits");
    check(look_parse(t, &r) && !memcmp(r.rec, l.rec, LOOK_RECORD) && !memcmp(r.choice + 2, l.choice + 2, 32), "it comes back as saved");
    check(r.choice[0] == 0 && r.choice[1] == 0, "class and gift aren't in it");
    for (int cut = 0; cut < n - 1; cut++) {
        char c[LOOK_TEXT];
        memcpy(c, t, cut);
        c[cut] = 0;
        Look x;
        memset(&x, 7, sizeof x);
        check(!look_parse(c, &x) && x.rec[0] == 7, "half a file is refused");
    }
    char d[LOOK_TEXT];
    memcpy(d, t, sizeof t);
    d[30] = d[30] == '1' ? '2' : '1';
    check(!look_parse(d, &r), "a damaged file is refused");
    uint8_t b[LOOK_RECORD];
    memcpy(b, l.rec, sizeof b);
    b[LOOK_FLAGS] |= 0x80;
    b[0x20]++;
    check(look_same(b, l.rec), "rounding and the game's mark don't count");
    b[0x20]++;
    check(!look_same(b, l.rec), "another slider does");
    memcpy(b, l.rec, sizeof b);
    b[LOOK_GENDER]++;
    check(!look_same(b, l.rec), "another gender does");
    if (!fails) printf("look ok\n");
    return fails;
}
