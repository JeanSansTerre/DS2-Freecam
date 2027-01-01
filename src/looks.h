// The saved looks (presets): one file each, looks\<number>.txt in the mod's folder, written as look.h says with
// the preset's name at the end, and looks\chosen.txt with the number of the one the game loads. The game adds
// presets (look.cpp); the app (updater/) names them, chooses one and deletes them. Both share this.
// dir is always the mod's folder, with its trailing backslash.
#pragma once
#include <windows.h>
#include <algorithm>
#include <vector>
#include "look.h"

// The window class of the app (updater/): the preset hotkeys count with it in front too.
#define APP_CLASS L"DS2FreecamUpdater"

namespace pm {

struct Preset {
    int id = 0;
    Look look = {};
    char name[LOOK_NAME] = "";  // UTF-8; "Preset 3" until it's given one
    Sliders sliders = {};
    bool has_sliders = false;  // the game adds them, for the export (ds2cp.h)
    bool waiting = false;      // imported: the game still has to make the shape from the sliders
};

inline bool looks_path(const wchar_t* dir, const wchar_t* name, wchar_t* out) {
    if (!dir[0] || lstrlenW(dir) + lstrlenW(name) >= MAX_PATH) return false;
    lstrcpyW(out, dir);
    lstrcatW(out, name);
    return true;
}
inline bool looks_file(const wchar_t* dir, int id, wchar_t* out) {
    wchar_t name[32];
    wsprintfW(name, L"looks\\%d.txt", id);
    return looks_path(dir, name, out);
}
inline bool looks_text(const wchar_t* path, char* text, DWORD n) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const bool ok = ReadFile(h, text, n - 1, &got, nullptr);
    CloseHandle(h);
    text[ok ? got : 0] = 0;
    return ok;
}
// Whole or not at all; replace false: only if there's no such file yet.
inline bool looks_put(const wchar_t* dir, const wchar_t* path, const char* text, bool replace) {
    wchar_t folder[MAX_PATH], tmp[MAX_PATH], name[48];
    wsprintfW(name, L"looks\\%u.tmp", GetCurrentProcessId());  // the app and the game may both be writing
    if (!looks_path(dir, L"looks", folder) || !looks_path(dir, name, tmp)) return false;
    CreateDirectoryW(folder, nullptr);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const DWORD n = (DWORD)strlen(text);
    DWORD put = 0;
    const bool ok = WriteFile(h, text, n, &put, nullptr) && put == n;
    CloseHandle(h);
    if (ok && MoveFileExW(tmp, path, replace ? MOVEFILE_REPLACE_EXISTING : 0)) return true;
    DeleteFileW(tmp);
    return false;
}

inline bool looks_read(const wchar_t* dir, int id, Preset* out) {
    wchar_t path[MAX_PATH];
    char text[LOOK_TEXT];
    Preset p;
    if (id <= 0 || !looks_file(dir, id, path) || !looks_text(path, text, sizeof text) || !look_parse(text, &p.look, &p.waiting)) return false;
    p.id = id;
    p.has_sliders = look_sliders(text, &p.sliders);
    if (p.waiting && !p.has_sliders) return false;
    look_name(text, p.name);
    if (!p.name[0]) snprintf(p.name, sizeof p.name, "Preset %d", id);
    *out = p;
    return true;
}
inline std::vector<int> looks_ids(const wchar_t* dir) {
    std::vector<int> ids;
    wchar_t all[MAX_PATH], back[32];
    if (!looks_path(dir, L"looks\\*.txt", all)) return ids;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(all, &fd);
    if (h == INVALID_HANDLE_VALUE) return ids;
    do {
        int id = 0;
        for (const wchar_t* c = fd.cFileName; *c >= L'0' && *c <= L'9' && id < 100000; c++) id = id * 10 + (*c - L'0');
        wsprintfW(back, L"%d.txt", id);
        if (id > 0 && !lstrcmpiW(back, fd.cFileName)) ids.push_back(id);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(ids.begin(), ids.end());
    return ids;
}
inline std::vector<Preset> looks_all(const wchar_t* dir) {  // in the order they were saved, damaged ones left out
    std::vector<Preset> all;
    Preset p;
    for (int id : looks_ids(dir))
        if (looks_read(dir, id, &p)) all.push_back(p);
    return all;
}

inline bool looks_choose(const wchar_t* dir, int id) {
    wchar_t path[MAX_PATH];
    char text[16];
    snprintf(text, sizeof text, "%d\n", id);
    return looks_path(dir, L"looks\\chosen.txt", path) && looks_put(dir, path, text, true);
}
// The one the game loads: the chosen one, or the first if that's gone. False: there are none.
inline bool looks_chosen(const wchar_t* dir, Preset* out) {
    wchar_t path[MAX_PATH];
    char text[16];
    if (looks_path(dir, L"looks\\chosen.txt", path) && looks_text(path, text, sizeof text) && looks_read(dir, atoi(text), out)) return true;
    for (int id : looks_ids(dir))
        if (looks_read(dir, id, out)) return true;
    return false;
}

enum Added { ADD_FAILED, ADD_NEW, ADD_KNOWN };
// In its own file again, with another name if that's given.
inline bool looks_write(const wchar_t* dir, const Preset& p, const char* name = nullptr) {
    wchar_t path[MAX_PATH];
    char text[LOOK_TEXT], plain[24];
    snprintf(plain, sizeof plain, "Preset %d", p.id);
    if (!name) name = strcmp(p.name, plain) ? p.name : "";
    look_format(p.look, text, sizeof text, name, p.has_sliders ? &p.sliders : nullptr, p.waiting);
    return looks_file(dir, p.id, path) && looks_put(dir, path, text, true);
}
// A new preset, or the one that's already this very look.
inline Added looks_add(const wchar_t* dir, const Look& l, Preset* out, const Sliders* s = nullptr, const char* name = "") {
    int last = 0;
    for (int id : looks_ids(dir)) {
        last = id;
        if (!looks_read(dir, id, out)) continue;
        if (s) {  // imported: compared by its sliders and all but the shape, which may be made already
            uint8_t a[LOOK_RECORD], b[LOOK_RECORD];
            memcpy(a, out->look.rec, sizeof a);
            memcpy(b, l.rec, sizeof b);
            memset(a + LOOK_SHAPE, 0, LOOK_SHAPE_N);
            memset(b + LOOK_SHAPE, 0, LOOK_SHAPE_N);
            if (out->has_sliders && !memcmp(&out->sliders, s, sizeof *s) && !memcmp(a, b, sizeof a)) return ADD_KNOWN;
        } else if (!out->waiting && look_sum(out->look) == look_sum(l) && !memcmp(out->look.rec, l.rec, LOOK_RECORD)) {
            return ADD_KNOWN;
        }
    }
    wchar_t path[MAX_PATH];
    char text[LOOK_TEXT];
    look_format(l, text, sizeof text, name, s, s != nullptr);
    for (int id = last + 1; id < last + 10; id++)  // (the other program may just have taken a number)
        if (looks_file(dir, id, path) && looks_put(dir, path, text, false)) return looks_read(dir, id, out) ? ADD_NEW : ADD_FAILED;
    return ADD_FAILED;
}
inline bool looks_rename(const wchar_t* dir, int id, const char* name) {
    Preset p;
    return looks_read(dir, id, &p) && looks_write(dir, p, name);
}

// Overwriting a preset: the app asks with an empty looks\take.txt, the game answers with the look it has now in
// looks\taken.txt, and the app puts that in the preset's place (so it can keep the name and the old file).
inline bool looks_ask(const wchar_t* dir) {
    wchar_t ask[MAX_PATH], answer[MAX_PATH];
    if (!looks_path(dir, L"looks\\take.txt", ask) || !looks_path(dir, L"looks\\taken.txt", answer)) return false;
    DeleteFileW(answer);
    return looks_put(dir, ask, "", true);
}
inline void looks_unask(const wchar_t* dir) {
    wchar_t path[MAX_PATH];
    if (looks_path(dir, L"looks\\take.txt", path)) DeleteFileW(path);
}
inline bool looks_asked(const wchar_t* dir) {
    wchar_t path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!looks_path(dir, L"looks\\take.txt", path) || !GetFileAttributesExW(path, GetFileExInfoStandard, &a)) return false;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    auto t = [](const FILETIME& f) { return (long long)((unsigned long long)f.dwHighDateTime << 32 | f.dwLowDateTime); };
    const long long age = t(now) - t(a.ftLastWriteTime);
    return age > -50000000 && age < 50000000;  // 5 s: one left behind by an app that was closed isn't answered
}
inline bool looks_answer(const wchar_t* dir, const Look& l) {
    wchar_t path[MAX_PATH];
    char text[LOOK_TEXT];
    look_format(l, text, sizeof text);
    looks_unask(dir);
    return looks_path(dir, L"looks\\taken.txt", path) && looks_put(dir, path, text, true);
}
inline bool looks_answered(const wchar_t* dir, Look* out) {
    wchar_t path[MAX_PATH];
    char text[LOOK_TEXT];
    if (!looks_path(dir, L"looks\\taken.txt", path) || !looks_text(path, text, sizeof text)) return false;
    const bool ok = look_parse(text, out);
    DeleteFileW(path);
    return ok;
}

// Builds up to 72 kept one look, in look.txt, and the one before it: they become presets.
inline void looks_import(const wchar_t* dir) {
    static const wchar_t* OLD[] = {L"look.txt", L"look-previous.txt"};
    for (int i = 0; i < 2; i++) {
        wchar_t path[MAX_PATH];
        char text[LOOK_TEXT];
        Look l;
        Preset p;
        if (!looks_path(dir, OLD[i], path) || !looks_text(path, text, sizeof text) || !look_parse(text, &l)) continue;
        if (looks_add(dir, l, &p) == ADD_FAILED) continue;
        if (i == 0) looks_choose(dir, p.id);
        DeleteFileW(path);
    }
}

}  // namespace pm
