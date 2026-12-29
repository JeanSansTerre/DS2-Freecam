// A saved look (look.cpp): the file it's kept in, without Windows headers, so tests/look_test.cpp shares it.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace pm {

const int LOOK_RECORD = 0xA2;   // the game's own record of a face and body
const int LOOK_CHOICES = 10;    // the creation menu's choices; the first two (class and gift) aren't part of a look
const int LOOK_GENDER = 0x92;   // in the record
const int LOOK_FLAGS = 0x95;    // in the record; its top bit is the game's own mark, not the look's

struct Look {
    uint8_t rec[LOOK_RECORD];
    int32_t choice[LOOK_CHOICES];
};

inline uint32_t look_sum(const Look& l) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < LOOK_RECORD; i++) h = (h ^ l.rec[i]) * 16777619u;
    for (int i = 2; i < LOOK_CHOICES; i++) h = (h ^ (uint32_t)l.choice[i]) * 16777619u;
    return h;
}

const int LOOK_NAME = 164;  // room for a preset's name: 40 characters of up to 4 bytes
const int LOOK_TEXT = 900;  // room for the file
inline int look_format(const Look& l, char* out, size_t n, const char* name = "") {
    int k = snprintf(out, n, "ds2 look 1\nrecord=");
    for (int i = 0; i < LOOK_RECORD; i++) k += snprintf(out + k, n - k, "%02x", l.rec[i]);
    k += snprintf(out + k, n - k, "\nchoices=");
    for (int i = 2; i < LOOK_CHOICES; i++) k += snprintf(out + k, n - k, "%d ", (int)l.choice[i]);
    k += snprintf(out + k, n - k, "\nsum=%08x\n", look_sum(l));
    if (name[0]) k += snprintf(out + k, n - k, "name=%.*s\n", LOOK_NAME - 1, name);
    return k;
}
// The name in the file, empty if it has none. After the sum, so whatever it says can't be taken for the look.
inline void look_name(const char* text, char out[LOOK_NAME]) {
    const char* p = strstr(text, "\nsum=");
    p = p ? strstr(p, "\nname=") : nullptr;
    int n = 0;
    if (p)
        for (p += 6; *p && *p != '\r' && *p != '\n' && n < LOOK_NAME - 1; p++) out[n++] = *p;
    out[n] = 0;
}

// False: not a whole file of ours, *out is left as it was. The sum keeps anything damaged out of the game.
inline bool look_parse(const char* text, Look* out) {
    Look l = {};
    const char* p = strstr(text, "record=");
    if (strncmp(text, "ds2 look 1", 10) || !p) return false;
    p += 7;
    for (int i = 0; i < LOOK_RECORD; i++, p += 2) {
        unsigned v;
        if (!p[0] || !p[1] || sscanf(p, "%2x", &v) != 1) return false;
        l.rec[i] = (uint8_t)v;
    }
    if (!(p = strstr(p, "choices="))) return false;
    p += 8;
    for (int i = 2; i < LOOK_CHOICES; i++) {
        char* end;
        l.choice[i] = (int32_t)strtol(p, &end, 10);
        if (end == p) return false;
        p = end;
    }
    if (!(p = strstr(p, "sum=")) || strtoul(p + 4, nullptr, 16) != look_sum(l)) return false;
    *out = l;
    return true;
}

// The look of a character that's already playing: its record, and the menu's choices worked out from that as the
// game does it (0xe2450). Which ready-made face it started from isn't in the record: the first is taken.
// False: an empty record, not a character's.
inline bool look_from_record(const uint8_t* rec, Look* out) {
    Look l = {};
    bool any = false;
    for (int i = 0; i < LOOK_GENDER; i++) any = any || rec[i];
    if (!any) return false;
    memcpy(l.rec, rec, LOOK_RECORD);
    l.rec[LOOK_FLAGS] &= 0x7F;
    const int hair = (rec[0x94] & 0x3F) - (rec[0x94] & 0x40), brow = (int8_t)rec[0x96];
    const int low = (rec[LOOK_FLAGS] & 7) - (rec[LOOK_FLAGS] & 8), last = (int8_t)rec[0x98];
    l.choice[2] = rec[LOOK_GENDER];
    l.choice[4] = hair < 0 ? 0 : hair < 0x14 ? hair : hair - 0x13;
    l.choice[5] = brow < 0 ? 0 : brow < 3 ? brow : brow - 1;
    l.choice[6] = low < 0 ? 0 : low;
    l.choice[7] = (int8_t)rec[0x99];
    l.choice[8] = (rec[LOOK_FLAGS] >> 4 & 3) - (rec[LOOK_FLAGS] >> 4 & 4);
    l.choice[9] = last < 0 ? 11 : last;
    *out = l;
    return true;
}

// The same look? The game keeps some of it as fractions and rounds them, so one step off still is.
inline bool look_same(const uint8_t* a, const uint8_t* b) {
    for (int i = 0; i < LOOK_RECORD; i++) {
        if (i == LOOK_FLAGS && ((a[i] ^ b[i]) & 0x7F) == 0) continue;
        if (i >= 0x9A) {  // four 16-bit numbers
            int16_t x, y;
            memcpy(&x, a + i, 2);
            memcpy(&y, b + i, 2);
            if (abs(x - y) > 1) return false;
            i++;
        } else if (abs(a[i] - b[i]) > (i < LOOK_GENDER ? 1 : 0)) {
            return false;
        }
    }
    return true;
}

}  // namespace pm
