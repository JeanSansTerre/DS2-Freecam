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
    // names
    char nm[LOOK_NAME], big[LOOK_NAME + 40];
    look_name(t, nm);
    check(!nm[0], "no name yet");
    look_format(l, t, sizeof t, "Ch\xC3\xA9valier record=00 sum=1");
    look_name(t, nm);
    check(!strcmp(nm, "Ch\xC3\xA9valier record=00 sum=1") && look_parse(t, &r) && !memcmp(r.rec, l.rec, LOOK_RECORD), "a name comes back, whatever it says");
    memset(big, 'x', sizeof big), big[sizeof big - 1] = 0;
    const int m = look_format(l, t, sizeof t, big);
    look_name(t, nm);
    check(m < LOOK_TEXT && strlen(nm) == LOOK_NAME - 1 && look_parse(t, &r), "a long name is cut");
    // a playing character's record
    uint8_t c[LOOK_RECORD] = {};
    r = l;
    check(!look_from_record(c, &r) && !memcmp(&r, &l, sizeof r), "an empty record is refused");
    c[5] = 1, c[0x92] = 1, c[0x94] = 0x15, c[0x95] = 0x80 | 3 << 4 | 2, c[0x96] = 4, c[0x98] = 0xFF, c[0x99] = 6;
    check(look_from_record(c, &r) && r.rec[LOOK_FLAGS] == 0x32 && r.rec[5] == 1, "a character's record is taken, without the game's mark");
    const int32_t want[] = {0, 0, 1, 0, 2, 3, 2, 6, 3, 11};
    check(!memcmp(r.choice, want, sizeof want), "and the choices follow from it");
    c[0x94] = 0x7F, c[0x95] = 0x7F, c[0x96] = 0xFF, c[0x98] = 5;
    check(look_from_record(c, &r) && r.choice[4] == 0 && r.choice[5] == 0 && r.choice[6] == 0 && r.choice[8] == -1 && r.choice[9] == 5, "also where it says none");
    if (!fails) printf("look ok\n");
    return fails;
}
