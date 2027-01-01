// The preset files of the Shopping Mod for Scholar of the First Sin (.ds2cp, by _DTG_), read and written by the app.
// No Windows headers, so tests/look_test.cpp shares it. Worked out from a file it made and from how the game keeps a
// face: the name, gender, body (Build, Physique) and, in base64, 0x1D8 bytes that are the game's own face settings as
// Scholar has them in memory, from 0x30 in that object (0x4f6be0 uses them). All little-endian, like us.
#pragma once
#include <string>
#include "look.h"

namespace pm {

const int CP_SIZE = 0x1D8;
// Where things are in those bytes.
const int CP_NEXT = 0x00;     // brows, beard, 0 and tattoo again, as they'll be after the next update
const int CP_HAIR = 0x10, CP_BROW = 0x14, CP_BEARD = 0x18, CP_MORE = 0x1C, CP_TATTOO = 0x20;  // -1: none
const int CP_FOUR = 0x24;     // four fractions
const int CP_COLOUR = 0x40;   // five colours of four numbers, 0 to 255
const int CP_SLIDERS = 0x94;  // the sliders
// The colours in the record: where each starts, and how many numbers.
const int CP_COLOURS[5][2] = {{0, 3}, {6, 3}, {9, 3}, {3, 3}, {12, 4}};

inline std::string cp_base64(const uint8_t* p, size_t n) {
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        s += A[v >> 18];
        s += A[v >> 12 & 63];
        s += i + 1 < n ? A[v >> 6 & 63] : '=';
        s += i + 2 < n ? A[v & 63] : '=';
    }
    return s;
}
inline std::string cp_bytes(const std::string& s) {
    std::string out;
    uint32_t v = 0;
    int bits = 0;
    for (char c : s) {
        const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        if (d < 0) break;
        v = v << 6 | (uint32_t)d;
        if ((bits += 6) >= 8) out += (char)(v >> (bits -= 8) & 0xFF);
    }
    return out;
}

// What's between <tag> and </tag>.
inline bool cp_tag(const std::string& x, const char* tag, std::string* out) {
    const size_t a = x.find(std::string("<") + tag + ">"), b = x.find(std::string("</") + tag + ">");
    if (a == std::string::npos || b == std::string::npos || b < a) return false;
    const size_t from = a + strlen(tag) + 2;
    *out = x.substr(from, b - from);
    return true;
}
inline bool cp_number(const std::string& x, const char* tag, int low, int high, int* out) {
    std::string s;
    if (!cp_tag(x, tag, &s)) return false;
    char* end;
    const long v = strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || v < low || v > high) return false;
    *out = (int)v;
    return true;
}

// A name in XML, and back. Cut to what fits, at a whole character.
inline std::string cp_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else if ((uint8_t)c >= 32) o += c;
    }
    return o;
}
inline std::string cp_unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 10) {
            if ((uint8_t)s[i] >= 32) o += s[i];
            continue;
        }
        const std::string e = s.substr(i + 1, end - i - 1);
        unsigned long c = e == "amp" ? '&' : e == "lt" ? '<' : e == "gt" ? '>' : e == "quot" ? '"' : e == "apos" ? '\'' : 0;
        if (e.size() > 1 && e[0] == '#') c = e[1] == 'x' ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10);
        if (c >= 32 && c < 0x80) o += (char)c;
        else if (c >= 0x80 && c < 0x800) o += (char)(0xC0 | c >> 6), o += (char)(0x80 | (c & 63));
        else if (c >= 0x800 && c < 0x10000 && (c < 0xD800 || c > 0xDFFF))
            o += (char)(0xE0 | c >> 12), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
        i = end;
    }
    return o;
}
inline std::string cp_cut(std::string s, size_t characters) {
    size_t n = 0, i = 0;
    for (; i < s.size(); i++)
        if (((uint8_t)s[i] & 0xC0) != 0x80 && n++ == characters) break;
    s.resize(i);
    return s;
}

// A whole .ds2cp file into a look whose shape the game still has to make. False: not one, or not one we know.
inline bool cp_read(const std::string& x, Look* out, Sliders* sliders, std::string* name) {
    std::string b;
    int gender, build, physique;
    if (x.find("<DS2CharPresets") == std::string::npos || !cp_tag(x, "CharPresets", &b) || !cp_number(x, "Gender", 0, 1, &gender) ||
        !cp_number(x, "Build", -128, 127, &build) || !cp_number(x, "Physique", -4, 3, &physique))
        return false;
    b = cp_bytes(b);
    if (b.size() != (size_t)CP_SIZE) return false;
    auto number = [&](int at) { int32_t v; memcpy(&v, b.data() + at, 4); return v; };
    auto fraction = [&](int at) { float v; memcpy(&v, b.data() + at, 4); return v; };
    for (int at = CP_HAIR; at <= CP_TATTOO; at += 4)
        if (number(at) < -1 || number(at) > 63) return false;
    if (number(CP_BEARD) > 7) return false;

    Look l = {};
    for (int c = 0; c < 5; c++)
        for (int i = 0; i < CP_COLOURS[c][1]; i++) {
            const float v = fraction(CP_COLOUR + c * 16 + i * 4);
            l.rec[CP_COLOURS[c][0] + i] = !(v > 0) ? 0 : v > 255 ? 255 : (uint8_t)v;
        }
    l.rec[LOOK_GENDER] = (uint8_t)gender;
    l.rec[0x94] = (uint8_t)(number(CP_HAIR) & 0x7F);
    l.rec[LOOK_FLAGS] = (uint8_t)((number(CP_BEARD) & 15) | (physique & 7) << 4);
    l.rec[0x96] = (uint8_t)number(CP_BROW);
    l.rec[0x97] = (uint8_t)number(CP_MORE);
    l.rec[0x98] = (uint8_t)number(CP_TATTOO);
    l.rec[0x99] = (uint8_t)build;
    for (int i = 0; i < 4; i++) {
        const float v = fraction(CP_FOUR + i * 4);
        if (!(v >= -300 && v <= 300)) return false;
        const int16_t n = (int16_t)(v * 100 + (v < 0 ? -0.5f : 0.5f));
        memcpy(l.rec + 0x9A + i * 2, &n, 2);
    }
    Sliders s;
    memcpy(s.v, b.data() + CP_SLIDERS, sizeof s.v);
    if (!sliders_ok(s)) return false;
    look_choices(&l);

    const size_t a = x.find("CharName=\"");
    const size_t e = a == std::string::npos ? a : x.find('"', a + 10);
    *name = e == std::string::npos ? "" : cp_cut(cp_unescape(x.substr(a + 10, e - a - 10)), 40);
    *out = l;
    *sliders = s;
    return true;
}

// The name becomes the character's when the Shopping Mod imports it, so it's no longer than one of those.
inline std::string cp_write(const Look& l, const Sliders& s, const std::string& name) {
    uint8_t b[CP_SIZE] = {};
    auto number = [&](int at, int32_t v) { memcpy(b + at, &v, 4); };
    auto fraction = [&](int at, float v) { memcpy(b + at, &v, 4); };
    const uint8_t* r = l.rec;
    const int hair = (r[0x94] & 0x3F) - (r[0x94] & 0x40), beard = (r[LOOK_FLAGS] & 7) - (r[LOOK_FLAGS] & 8);
    const int brow = (int8_t)r[0x96], more = (int8_t)r[0x97], tattoo = (int8_t)r[0x98];
    number(CP_NEXT, brow);
    number(CP_NEXT + 4, beard);
    number(CP_NEXT + 8, more);
    number(CP_NEXT + 12, tattoo);
    number(CP_HAIR, hair);
    number(CP_BROW, brow);
    number(CP_BEARD, beard);
    number(CP_MORE, more);
    number(CP_TATTOO, tattoo);
    for (int i = 0; i < 4; i++) {
        int16_t n;
        memcpy(&n, r + 0x9A + i * 2, 2);
        fraction(CP_FOUR + i * 4, n / 100.0f);
    }
    for (int c = 0; c < 5; c++)
        for (int i = 0; i < CP_COLOURS[c][1]; i++) fraction(CP_COLOUR + c * 16 + i * 4, r[CP_COLOURS[c][0] + i]);
    memcpy(b + CP_SLIDERS, s.v, sizeof s.v);
    const int physique = (r[LOOK_FLAGS] >> 4 & 3) - (r[LOOK_FLAGS] >> 4 & 4);
    char body[96];
    snprintf(body, sizeof body, "<Gender>%d</Gender><Build>%d</Build><Physique>%d</Physique>", r[LOOK_GENDER] ? 1 : 0, (int8_t)r[0x99], physique);
    return "<DS2CharPresets CharName=\"" + cp_escape(cp_cut(name, 16)) + "\">" + body + "<CharPresets>" + cp_base64(b, CP_SIZE) +
           "</CharPresets></DS2CharPresets>";
}

}  // namespace pm
