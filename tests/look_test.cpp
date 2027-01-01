// Native checks of the saved look's file (src/look.h).
#include "ds2cp.h"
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
    // sliders, and the Shopping Mod's files
    Sliders s, u;
    bool waiting = true;
    for (int i = 0; i < LOOK_SLIDERS; i++) s.v[i] = (i - 40) * 1.37f;
    const int k = look_format(l, t, sizeof t, big, &s);
    check(k < LOOK_TEXT && look_parse(t, &r, &waiting) && !waiting && look_sliders(t, &u) && !memcmp(&u, &s, sizeof s), "sliders come back");
    char* at = strstr(t, "sliders=") + 20;
    *at = *at == '1' ? '2' : '1';
    check(!look_sliders(t, &u), "damaged ones are refused");
    look_format(l, t, sizeof t, "sliders=");
    check(!look_sliders(t, &u), "none in the file");
    look_format(l, t, sizeof t, "", &s, true);
    check(!look_parse(t, &r) && look_parse(t, &r, &waiting) && waiting, "one that waits for its shape only goes to who asks");
    Look a = {}, b2;
    for (int i = 0; i < 16; i++) a.rec[i] = (uint8_t)(i * 17);
    a.rec[0x92] = 1, a.rec[0x94] = 0x15, a.rec[0x95] = 0x1F, a.rec[0x96] = 4, a.rec[0x98] = 0xFF, a.rec[0x99] = 21;
    const int16_t four[4] = {25, 0, -7, 130};
    memcpy(a.rec + 0x9A, four, 8);
    look_choices(&a);
    std::string name, file = cp_write(a, s, "L<y>r\"a & \xC3\xA9t\xC3\xA9 of a long name");
    check(cp_read(file, &b2, &u, &name) && !memcmp(&a, &b2, sizeof a) && !memcmp(&s, &u, sizeof s), "a .ds2cp comes back the same");
    check(name == "L<y>r\"a & \xC3\xA9t\xC3\xA9 of", "its name too, cut to a character's");
    check(file.find("CharName=\"L&lt;y&gt;r&quot;a &amp; ") != std::string::npos && file.find("<Gender>1</Gender><Build>21</Build><Physique>1</Physique>") != std::string::npos, "written as the other mod does");
    check(cp_read("\xEF\xBB\xBF<?xml version=\"1.0\"?>\r\n" + file, &b2, &u, &name), "with something before it");
    for (size_t cut = 0; cut < file.size() - 20; cut += 7) check(!cp_read(file.substr(0, cut), &b2, &u, &name), "half a .ds2cp is refused");
    u.v[3] = __builtin_nanf("");
    check(!cp_read(cp_write(a, u, "x"), &b2, &u, &name), "and one with no numbers in it");
    if (!fails) printf("look ok\n");
    return fails;
}
