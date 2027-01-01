// The DS2 Freecam app: a small window, in the look of the in-game panels (src/ui.cpp), that turns
// the mod on, starts the game, installs the newest build, chooses and names the look presets, sets the stick deadzone and a few
// small fixes, and lists the controls.
//
// Put DS2Freecam-Update.exe in the game folder, next to DarkSoulsII.exe. The Update button asks
// GitHub for the latest release of the (public) DS2-Freecam repository, downloads its files and
// puts them beside itself. A file the game has open is renamed out of the way first (Windows
// allows renaming a loaded DLL), so updating works even with the game running; the new build
// is used the next time the game starts.
//
// The mod is on while this window is open. It holds a named mutex that the mod's DLL looks for
// (src/dllmain.cpp), also while the game runs. Windows drops the mutex when this program ends,
// whatever ended it, so the mod can't stay on by accident. Minimised counts as open.
//
// The stick deadzone is for playing normally, so it's apart from that: it's kept in deadzone.txt
// (src/deadzone.h), which the DLL goes by whether this is open or not. So are the jump fix, the
// logo skip, starting offline, the faster menu and the look presets, in fixes.txt (src/fixes.h), and the presets
// that are saved in the game (src/looks.h).
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include "controls.h"
#include "uifont.h"
#include "../src/deadzone.h"
#include "../src/fixes.h"
#include "../src/looks.h"
#include "../src/ds2cp.h"

#ifndef FC_VERSION
#define FC_VERSION "dev"
#endif

static const wchar_t* RELEASES = L"https://github.com/JeanSansTerre/DS2-Freecam/releases/";
static const wchar_t* UA = L"DS2Freecam-Updater";
// The files of a release that are installed.
static const char* WANTED[] = {"xinput1_3.dll", "DS2Freecam-Update.exe", "ds2-freecam-licenses.txt"};

enum { ID_LAUNCH = 101, ID_UPDATE, ID_CONTROLS, ID_DZ_ON, ID_DEAD_LESS, ID_DEAD_MORE, ID_ANTI_LESS, ID_ANTI_MORE, ID_JUMP, ID_LOGOS, ID_OFFLINE, ID_MENU, ID_BORDERLESS, ID_LOOKS, ID_LOOK, ID_RENAME, ID_DELETE, ID_OVERWRITE, ID_IMPORT, ID_EXPORT, ID_NAME, ID_TIMER, ID_FAST, WM_STATUS = WM_APP + 1, WM_DONE };

static const wchar_t* DLL = L"xinput1_3.dll";
static const wchar_t* DLL_OFF = L"xinput1_3.dll.off";  // what Turn off in builds 30 to 32 renamed it to

static HWND g_wnd, g_launch, g_update, g_controls, g_dz_on, g_dz_step[4], g_fix[6], g_look, g_rename, g_delete, g_overwrite, g_import, g_export, g_name;
static std::wstring g_dir;     // folder of this exe, trailing backslash
static std::wstring g_data;    // %LOCALAPPDATA%\ds2-freecam\ (trailing backslash)

// ---- small helpers
static std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static void status(const std::wstring& s) {  // from any thread
    PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM) new std::wstring(s));
}
static bool read_file(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(h, nullptr), got = 0;
    out.resize(size);
    bool ok = size == 0 || (ReadFile(h, &out[0], size, &got, nullptr) && got == size);
    CloseHandle(h);
    return ok;
}
static bool write_file(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size());
    CloseHandle(h);
    return ok;
}

// ---- HTTPS
struct Resp {
    DWORD code = 0;
    std::string body;
    std::wstring location;
    std::wstring error;
};

static Resp https_get(const std::wstring& url, bool follow) {
    Resp r;
    URL_COMPONENTS uc{sizeof uc};
    wchar_t host[256], path[4096];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 4096;
    wchar_t extra[4096]; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { r.error = L"bad address"; return r; }
    std::wstring full = std::wstring(path) + extra;
    HINTERNET s = WinHttpOpen(UA, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!s) s = WinHttpOpen(UA, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    HINTERNET c = s ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
    HINTERNET q = c ? WinHttpOpenRequest(c, L"GET", full.c_str(), nullptr, nullptr, nullptr,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (!q) { r.error = L"could not connect to " + std::wstring(host); goto done; }
    if (!follow) {
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(q, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    }
    if (!WinHttpSendRequest(q, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(q, nullptr)) {
        r.error = L"no answer from " + std::wstring(host) + L" (is the internet connected?)";
        goto done;
    }
    {
        DWORD sz = sizeof r.code;
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &r.code, &sz, nullptr);
        wchar_t loc[4096]; DWORD ls = sizeof loc;
        if (WinHttpQueryHeaders(q, WINHTTP_QUERY_LOCATION, nullptr, loc, &ls, nullptr)) r.location = loc;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(q, &avail) || !avail) break;
            size_t at = r.body.size();
            r.body.resize(at + avail);
            DWORD got = 0;
            if (!WinHttpReadData(q, &r.body[at], avail, &got)) { r.error = L"download cut off"; break; }
            r.body.resize(at + got);
        }
    }
done:
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return r;
}

// ---- on while this is open
static bool exists(const wchar_t* name) { return GetFileAttributesW((g_dir + name).c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool g_signal;

static void hold_mutex() {
    // Open to everyone, so the game finds it also when only one of the two runs as administrator.
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
    SECURITY_ATTRIBUTES sa{sizeof sa, &sd, FALSE};
    g_signal = CreateMutexW(&sa, FALSE, L"Local\\DS2FreecamAppOpen") != nullptr;  // never closed: it goes with this program
}

// A DLL that an older updater turned off gets its name back.
static void undo_turned_off() {
    if (exists(DLL)) DeleteFileW((g_dir + DLL_OFF).c_str());
    else if (exists(DLL_OFF)) MoveFileExW((g_dir + DLL_OFF).c_str(), (g_dir + DLL).c_str(), 0);
}

static const wchar_t* GAME = L"DarkSoulsII.exe";

// ---- the stick deadzone
static pm::Deadzone g_dz;
static bool g_dz_working;  // the game's sticks are going through it now

static bool save_for_game(const wchar_t* name, const char* text) {
    const std::wstring path = g_data + name, fresh = path + L".new";
    return write_file(fresh, text) && MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);  // whole or not at all
}
static bool save_deadzone() {
    char text[128];
    pm::deadzone_format(g_dz, text, sizeof text);
    return save_for_game(L"deadzone.txt", text);
}
// The first time, the values of a Durazno beside us (the mod this replaces) are taken over, and on.
static void load_deadzone() {
    std::string s;
    if (read_file(g_data + L"deadzone.txt", s) && pm::deadzone_parse(s.c_str(), &g_dz)) return;
    const std::wstring ini = g_dir + L"Durazno.INI";
    const int dead = (int)GetPrivateProfileIntW(L"Controller0", L"L_Deadzone", 0, ini.c_str());  // in thousandths
    const int anti = (int)GetPrivateProfileIntW(L"Controller0", L"L_AntiDeadzone", 0, ini.c_str());
    if (anti <= 0) return;
    g_dz.on = true;
    g_dz.dead = pm::deadzone_clamp((dead + 5) / 10);
    g_dz.anti = pm::deadzone_clamp((anti + 5) / 10);
    save_deadzone();
}
static bool held_by_game(const wchar_t* signal) {
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, signal);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    CloseHandle(h);
    return true;
}

// ---- the jump fix, the logo skip, starting offline and the faster menu
static pm::Fixes g_fixes;
static bool g_jump_working, g_borderless_working;  // it's in place in the running game

static bool save_fixes() {
    char text[128];
    pm::fixes_format(g_fixes, text, sizeof text);
    return save_for_game(L"fixes.txt", text);
}
static void load_fixes() {
    std::string s;
    if (read_file(g_data + L"fixes.txt", s)) pm::fixes_parse(s.c_str(), &g_fixes);
}

// ---- the look presets
static std::vector<pm::Preset> g_presets;
static int g_chosen;    // its number, 0 with none
static int g_renaming;  // the one whose name is being typed
static int g_sure, g_taking;      // the one Overwrite was pressed for once, and the one that's waiting for the game's look
static ULONGLONG g_over_until;    // how long either lasts

static const pm::Preset* chosen_preset() {
    for (const pm::Preset& p : g_presets)
        if (p.id == g_chosen) return &p;
    return nullptr;
}
static bool load_presets() {  // true: something changed
    std::vector<pm::Preset> now = pm::looks_all(g_data.c_str());
    pm::Preset c;
    const int chosen = pm::looks_chosen(g_data.c_str(), &c) ? c.id : 0;
    bool same = now.size() == g_presets.size() && chosen == g_chosen;
    for (size_t i = 0; same && i < now.size(); i++) same = now[i].id == g_presets[i].id && !strcmp(now[i].name, g_presets[i].name);
    if (same) return false;
    g_presets.swap(now);
    g_chosen = chosen;
    return true;
}
// To the Recycle Bin, so a slip can be undone.
static bool recycle(const wchar_t* path) {
    std::wstring from = std::wstring(path) + L'\0';  // (a list, so it ends in two)
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

static bool game_running() {
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    bool found = false;
    for (BOOL ok = Process32FirstW(h, &e); ok && !found; ok = Process32NextW(h, &e)) found = !lstrcmpiW(e.szExeFile, GAME);
    CloseHandle(h);
    return found;
}

// Through Steam, as from its library (335300 is Scholar of the First Sin); without Steam's link, the exe itself.
static bool launch_game() {
    if ((INT_PTR)ShellExecuteW(g_wnd, L"open", L"steam://rungameid/335300", nullptr, nullptr, SW_SHOWNORMAL) > 32) return true;
    return exists(GAME) &&
           (INT_PTR)ShellExecuteW(g_wnd, L"open", (g_dir + GAME).c_str(), nullptr, g_dir.c_str(), SW_SHOWNORMAL) > 32;
}

// ---- installing a file beside us
static bool install(const std::wstring& name, const std::string& data, std::wstring& err) {
    std::wstring target = g_dir + name, fresh = target + L".new";
    if (!write_file(fresh, data)) { err = L"could not write " + fresh; return false; }
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // Out of the way first: a running game (or this exe) can't be overwritten but can be renamed.
        std::wstring old;
        for (int i = 0; i < 50; i++) {
            old = target + L".old" + (i ? std::to_wstring(i) : L"");
            DeleteFileW(old.c_str());
            if (GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        }
        if (!MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            err = L"could not move the old " + name + L" aside";
            DeleteFileW(fresh.c_str());
            return false;
        }
    }
    if (!MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        err = L"could not put the new " + name + L" in place";
        return false;
    }
    return true;
}

static std::wstring installed_version() {
    std::string v;
    if (!read_file(g_dir + L"ds2-freecam-version.txt", v)) return L"none";
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return widen(v);
}

// The newest build's name and its files, by their public addresses (GitHub's API would do too, but
// it only answers so many questions an hour). What to tell the user goes in say.
static void update(std::wstring& say) {
    status(L"Asking GitHub for the newest build...");
    // releases/latest sends us on to releases/tag/build-N.
    Resp r = https_get(std::wstring(RELEASES) + L"latest", false);
    if (!r.error.empty()) { say = L"Failed: " + r.error; return; }
    const std::wstring mark = L"/releases/tag/";
    const size_t at = r.location.find(mark);
    if (at == std::wstring::npos) {
        say = r.code == 302 || r.code == 404 ? L"No build is published on GitHub."
                                             : L"GitHub answered " + std::to_wstring(r.code) + L". Try again in a minute.";
        return;
    }
    const std::wstring tag = r.location.substr(at + mark.size());
    if (tag == installed_version() && exists(DLL)) { say = L"You already have the newest build, " + tag + L"."; return; }

    std::vector<std::string> files;  // all of them first, so a failed download changes nothing
    for (const char* name : WANTED) {
        status(L"Downloading " + tag + L": " + widen(name) + L"...");
        Resp d = https_get(std::wstring(RELEASES) + L"download/" + tag + L"/" + widen(name), true);
        if (!d.error.empty() || d.code != 200 || d.body.empty()) {
            say = L"Failed to download " + widen(name) + (d.error.empty() ? L" (code " + std::to_wstring(d.code) + L")" : L": " + d.error);
            return;
        }
        files.push_back(d.body);
    }
    for (size_t i = 0; i < files.size(); i++) {
        std::wstring err;
        if (!install(widen(WANTED[i]), files[i], err)) { say = L"Failed: " + err; return; }
    }
    write_file(g_dir + L"ds2-freecam-version.txt", narrow(tag) + "\n");
    say = L"Installed " + tag + L". Close this window and open it again to use it, and restart the game if it's running.";
}

static DWORD WINAPI update_thread(void*) {
    std::wstring say;
    update(say);
    status(say);
    PostMessageW(g_wnd, WM_DONE, 0, 0);
    return 0;
}

// Old copies left by the last update (a running exe or a loaded DLL can be renamed but not
// deleted). They're free now unless the game still has the old DLL open; then they go next time.
static void remove_old_copies() {
    std::vector<std::wstring> names{DLL_OFF};
    for (const char* w : WANTED) names.push_back(widen(w));
    for (const std::wstring& w : names) {
        std::wstring pattern = g_dir + w + L".old*";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do DeleteFileW((g_dir + fd.cFileName).c_str());
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

// ---- the window. Drawn by hand in the in-game panel's colours (src/ui.cpp, src/overlay.cpp) and font.
static const COLORREF BG = RGB(13, 13, 18), TEXT = RGB(236, 230, 214), DIM = RGB(170, 162, 145), ACCENT = RGB(222, 178, 92);
static const COLORREF SEL = RGB(62, 52, 35);     // the panel's selected row: ACCENT at 60/255 over BG
static const COLORREF HOT = RGB(94, 77, 47), DOWN = RGB(45, 39, 29), LINE = RGB(51, 51, 55);

struct Text { RECT rc; std::wstring s; COLORREF color; };
static std::vector<Text> g_texts;    // the controls list, laid out
static HFONT g_font, g_big;
static HBRUSH g_bg;
static int g_dpi = 96;
static bool g_open;                  // the controls list is showing
static HWND g_hot;                   // the button under the mouse
static ULONGLONG g_launched;         // when Launch was pressed, until the game is there
static bool g_running, g_updating;
static std::wstring g_note;          // the line under the buttons

static int px(int v) { return MulDiv(v, g_dpi, 96); }
static const int MARGIN = 20, LEFT_W = 440, BUTTON_TOP = 92, BIG_H = 46, SMALL_H = 34, GAP = 10;
static const int DZ_TOP = BUTTON_TOP + BIG_H + GAP + SMALL_H + 22, DZ_ROW = 34, DZ_H = 3 * DZ_ROW + 24;  // the deadzone's part
static const int STEP_W = 34, VALUE_W = 56, STEP_X = MARGIN + LEFT_W - 2 * STEP_W - VALUE_W;
static const int FIX_TOP = DZ_TOP + DZ_H + 11, FIX_H = 6 * DZ_ROW + 24;  // the jump fix, the logos, offline, the menu, the borderless window and the look presets
static const int LOOK_TOP = FIX_TOP + FIX_H + 11, LOOK_H = 2 * DZ_ROW + 24;  // the look presets
static const int NOTE_TOP = LOOK_TOP + LOOK_H + 14, NOTE_H = 56, LIST_TOP = NOTE_TOP + NOTE_H + 8;

static std::wstring settings_path() { return g_data + L"app.txt"; }
static void load_settings() {
    std::string s;
    g_open = read_file(settings_path(), s) && s.find("controls=1") != std::string::npos;
}
static void save_settings() { write_file(settings_path(), g_open ? "controls=1\n" : "controls=0\n"); }

static void note(const std::wstring& s) {
    g_note = s;
    InvalidateRect(g_wnd, nullptr, FALSE);
}

static std::wstring key_names(const wchar_t* s) {  // "~W" is the letter on the key where QWERTY has W
    std::wstring out;
    for (; *s; s++) {
        if (*s != L'~' || !s[1]) { out += *s; continue; }
        s++;
        static const wchar_t* ROWS[] = {L"QWERTYUIOP", L"ASDFGHJKL", L"ZXCVBNM"};  // scan codes from 0x10, 0x1E, 0x2C
        static const UINT FIRST[] = {0x10, 0x1E, 0x2C};
        wchar_t c = *s;
        for (int r = 0; r < 3; r++)
            for (int i = 0; ROWS[r][i]; i++)
                if (ROWS[r][i] == *s) {
                    UINT ch = MapVirtualKeyW(MapVirtualKeyW(FIRST[r] + i, MAPVK_VSC_TO_VK), MAPVK_VK_TO_CHAR) & 0x7FFF;
                    if (ch > 32) c = (wchar_t)ch;
                }
        out += c;
    }
    return out;
}

// The list of controls (controls.h): the first sections under the buttons, the rest in a second
// column. Sized by measuring the text, so any font fits. Fills g_texts; gives the client size.
static SIZE layout_controls() {
    const int N = sizeof CONTROLS / sizeof CONTROLS[0], gap = px(20), margin = px(MARGIN), top = px(LIST_TOP);
    HDC dc = GetDC(g_wnd);
    HGDIOBJ was = SelectObject(dc, g_font);
    int w[3] = {}, line = 0;
    for (const Control& c : CONTROLS) {
        if (!c.pad) continue;
        const std::wstring cell[3] = {c.what, c.pad, key_names(c.keys)};
        for (int i = 0; i < 3; i++) {
            SIZE s{};
            GetTextExtentPoint32W(dc, cell[i].c_str(), (int)cell[i].size(), &s);
            if (s.cx > w[i]) w[i] = s.cx;
            if (s.cy > line) line = s.cy;
        }
    }
    SelectObject(dc, was);
    ReleaseDC(g_wnd, dc);
    line += px(3);
    int width = w[0] + w[1] + w[2] + 2 * gap;
    if (width < px(LEFT_W)) width = px(LEFT_W);
    const int right = margin + width + 2 * margin;

    auto height = [&](int from, int to) {
        int h = 0;
        for (int i = from; i < to; i++) h += CONTROLS[i].pad || i == from ? line : line + line / 2;
        return h;
    };
    int split = N, best = 1 << 30;  // the section that starts the second column: where the window is lowest
    for (int i = 0; i < N; i++) {
        if (CONTROLS[i].pad) continue;
        int l = top + height(0, i), r = margin + height(i, N);
        if ((l > r ? l : r) < best) best = l > r ? l : r, split = i;
    }
    g_texts.clear();
    int x = margin, y = top;
    for (int i = 0; i < N; i++) {
        const Control& c = CONTROLS[i];
        if (i == split) x = right, y = margin;
        if (!c.pad) {
            if (i && i != split) y += line / 2;
            g_texts.push_back({{x, y, x + width, y + line}, c.what, ACCENT});
        } else {
            const std::wstring cell[3] = {c.what, c.pad, key_names(c.keys)};
            static const COLORREF COLORS[3] = {DIM, TEXT, TEXT};
            for (int k = 0, cx = x; k < 3; cx += w[k++] + gap) g_texts.push_back({{cx, y, cx + w[k] + 2, y + line}, cell[k], COLORS[k]});
        }
        y += line;
    }
    return SIZE{right + width + margin, best + margin};
}

// Sizes the window for what it shows, inside the screen; centred the first time, then from where it is.
static void fit_window(bool centre) {
    SIZE size{px(2 * MARGIN + LEFT_W), px(NOTE_TOP + NOTE_H)};
    if (g_open) size = layout_controls();
    RECT rc{0, 0, size.cx, size.cy}, at{};
    AdjustWindowRect(&rc, (DWORD)GetWindowLongPtrW(g_wnd, GWL_STYLE), FALSE);
    const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    RECT area{0, 0, ww, wh};  // the screen without the taskbar
    if (GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &mi)) area = mi.rcWork;
    GetWindowRect(g_wnd, &at);
    int x = at.left, y = at.top;
    if (centre) x = area.left + (area.right - area.left - ww) / 2, y = area.top + (area.bottom - area.top - wh) / 2;
    if (x + ww > area.right) x = area.right - ww;
    if (y + wh > area.bottom) y = area.bottom - wh;
    if (x < area.left) x = area.left;
    if (y < area.top) y = area.top;
    SetWindowPos(g_wnd, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

static void set_button(HWND b, const wchar_t* text, bool on) {
    wchar_t now[64];
    GetWindowTextW(b, now, 64);
    if (lstrcmpW(now, text)) SetWindowTextW(b, text);
    if (!!IsWindowEnabled(b) != on) EnableWindow(b, on);
}
static void refresh_buttons() {
    g_running = game_running();
    if (g_running || GetTickCount64() - g_launched > 60000) g_launched = 0;
    set_button(g_launch, g_running ? L"Dark Souls II is running" : g_launched ? L"Starting..." : L"Launch Dark Souls II",
               !g_running && !g_launched);
    set_button(g_update, g_updating ? L"Updating..." : L"Update", !g_updating);
    set_button(g_controls, g_open ? L"Hide controls" : L"Show controls", true);
    set_button(g_dz_on, g_dz.on ? L"Turn off" : L"Turn on", true);
    for (int i = 0; i < 4; i++) {
        const int v = i < 2 ? g_dz.dead : g_dz.anti;
        set_button(g_dz_step[i], i % 2 ? L"+" : L"-", i % 2 ? v < pm::DEADZONE_MAX : v > 0);
    }
    set_button(g_fix[0], g_fixes.jump ? L"Turn off" : L"Turn on", true);
    set_button(g_fix[1], g_fixes.logos ? L"Turn off" : L"Turn on", true);
    set_button(g_fix[2], g_fixes.offline ? L"Turn off" : L"Turn on", true);
    set_button(g_fix[3], g_fixes.menu ? L"Turn off" : L"Turn on", true);
    set_button(g_fix[4], g_fixes.borderless ? L"Turn off" : L"Turn on", true);
    set_button(g_fix[5], g_fixes.looks ? L"Turn off" : L"Turn on", true);
    if (!g_renaming && load_presets()) InvalidateRect(g_wnd, nullptr, FALSE);
    const pm::Preset* p = chosen_preset();
    set_button(g_look, p ? widen(p->name).c_str() : L"No look saved yet", p != nullptr);
    set_button(g_rename, g_renaming ? L"OK" : L"Rename", p != nullptr);
    set_button(g_delete, g_renaming ? L"Cancel" : L"Delete", p != nullptr);
    set_button(g_overwrite, g_sure ? L"Sure?" : g_taking ? L"..." : L"Overwrite", p != nullptr && !g_renaming && !g_taking);
    set_button(g_import, L"Import", !g_renaming);
    set_button(g_export, L"Export", p != nullptr && !g_renaming);
    const bool dz = g_dz.on && held_by_game(DEADZONE_SIGNAL), jump = g_fixes.jump && held_by_game(JUMPFIX_SIGNAL),
               borderless = held_by_game(BORDERLESS_SIGNAL);
    if (dz != g_dz_working || jump != g_jump_working || borderless != g_borderless_working) {
        g_dz_working = dz;
        g_jump_working = jump;
        g_borderless_working = borderless;
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

static void show_start_note() {
    if (!exists(GAME)) note(L"DarkSoulsII.exe isn't in this folder. Move this app to the game's Game folder.");
    else if (!exists(DLL)) note(L"Press Update to install DS2 Freecam.");
}

static void draw_text(HDC dc, HFONT f, COLORREF c, const std::wstring& s, RECT rc, UINT how) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), -1, &rc, how | DT_NOPREFIX);
}
static void draw_box(HDC dc, const RECT& rc, COLORREF fill, COLORREF edge, int round) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, round, round);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(w, &ps);
    RECT all;
    GetClientRect(w, &all);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, all.right, all.bottom);
    HGDIOBJ was_bmp = SelectObject(dc, bmp), was_font = SelectObject(dc, g_font);
    FillRect(dc, &all, g_bg);
    SetBkMode(dc, TRANSPARENT);

    const int l = px(MARGIN), r = px(MARGIN + LEFT_W);
    draw_text(dc, g_big, ACCENT, L"DS2 Freecam", {l, px(16), r, px(46)}, DT_SINGLELINE | DT_VCENTER);
    const std::wstring build = installed_version();
    if (build != L"none") draw_text(dc, g_font, DIM, build, {l, px(16), r, px(46)}, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    const bool here = exists(DLL), on = here && g_signal;
    draw_text(dc, g_font, on ? TEXT : DIM,
              !here       ? L"Not installed yet"
              : !g_signal ? L"Off: something went wrong. Open this window again."
                          : L"Free camera on while this window is open",
              {l + px(18), px(52), r, px(76)}, DT_SINGLELINE | DT_VCENTER);
    draw_box(dc, {l, px(60), l + px(9), px(69)}, on ? ACCENT : BG, on ? ACCENT : DIM, px(9));

    // The deadzone: whether it's on and, with the game open, whether the game is getting it.
    HPEN line = CreatePen(PS_SOLID, 1, LINE);
    HGDIOBJ was_pen = SelectObject(dc, line);
    for (int y : {DZ_TOP - 11, DZ_TOP + DZ_H, FIX_TOP + FIX_H, LOOK_TOP + LOOK_H}) MoveToEx(dc, l, px(y), nullptr), LineTo(dc, r, px(y));
    SelectObject(dc, was_pen);
    DeleteObject(line);
    auto row_at = [&](int top, int i) { return RECT{l, px(top + i * DZ_ROW), r, px(top + (i + 1) * DZ_ROW - 4)}; };
    auto row = [&](int i) { return row_at(DZ_TOP, i); };
    auto lamp_row = [&](RECT at, bool lit, const std::wstring& text) {  // a dot, filled when it's on, and what it is
        const int mid = (at.top + at.bottom) / 2;
        draw_box(dc, {l, mid - px(4), l + px(9), mid - px(4) + px(9)}, lit ? ACCENT : BG, lit ? ACCENT : DIM, px(9));
        at.left += px(18);
        draw_text(dc, g_font, lit ? TEXT : DIM, text, at, DT_SINGLELINE | DT_VCENTER);
    };
    auto state = [&](bool lit, bool working) { return !lit ? L" off" : working ? L" on, working in game" : g_running ? L" on, not in game yet" : L" on"; };
    lamp_row(row(0), g_dz.on, std::wstring(L"Stick deadzone") + state(g_dz.on, g_dz_working));
    RECT rc;
    const wchar_t* names[2] = {L"Deadzone", L"Anti-deadzone (linear)"};
    for (int i = 0; i < 2; i++) {
        rc = row(i + 1);
        draw_text(dc, g_font, DIM, names[i], rc, DT_SINGLELINE | DT_VCENTER);
        rc.left = px(STEP_X + STEP_W);
        rc.right = rc.left + px(VALUE_W);
        draw_text(dc, g_font, g_dz.on ? TEXT : DIM, std::to_wstring(i ? g_dz.anti : g_dz.dead) + L"%", rc, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    draw_text(dc, g_font, DIM, L"Works in normal play, also with this window closed.", {l, px(DZ_TOP + 3 * DZ_ROW - 2), r, px(DZ_TOP + DZ_H - 4)},
              DT_SINGLELINE | DT_VCENTER);

    lamp_row(row_at(FIX_TOP, 0), g_fixes.jump, std::wstring(L"Baby jump fix") + state(g_fixes.jump, g_jump_working));
    lamp_row(row_at(FIX_TOP, 1), g_fixes.logos, g_fixes.logos ? L"Startup logos skipped" : L"Startup logos shown");
    lamp_row(row_at(FIX_TOP, 2), g_fixes.offline, g_fixes.offline ? L"Game starts offline" : L"Game goes online with Steam");
    lamp_row(row_at(FIX_TOP, 3), g_fixes.menu, std::wstring(L"Faster menu") + (g_fixes.menu ? L" on" : L" off"));
    lamp_row(row_at(FIX_TOP, 4), g_fixes.borderless, std::wstring(L"Borderless window") + state(g_fixes.borderless, g_borderless_working));
    lamp_row(row_at(FIX_TOP, 5), g_fixes.looks, std::wstring(L"Look presets") + (g_fixes.looks ? L" on" : L" off"));
    draw_text(dc, g_font, DIM, L"These work with this window closed too.", {l, px(FIX_TOP + 6 * DZ_ROW - 2), r, px(FIX_TOP + FIX_H - 4)},
              DT_SINGLELINE | DT_VCENTER);

    draw_text(dc, g_font, DIM, g_renaming          ? L"Type a name, then press Enter."
                               : !g_fixes.looks    ? L"Turned off above, with their hotkeys."
                               : g_presets.empty() ? L"Character creation: L3+X or F1 saves one."
                                                   : L"Character creation: L3+Y or F2 loads this one.",
              {l, px(LOOK_TOP + 2 * DZ_ROW - 2), r, px(LOOK_TOP + LOOK_H - 4)}, DT_SINGLELINE | DT_VCENTER);
    if (g_renaming) {  // the frame around the field
        rc = row_at(LOOK_TOP, 0);
        draw_box(dc, rc, BG, ACCENT, px(8));
    }

    draw_text(dc, g_font, DIM, g_note, {l, px(NOTE_TOP), r, px(NOTE_TOP + NOTE_H)}, DT_WORDBREAK);
    if (g_open)
        for (const Text& t : g_texts) draw_text(dc, g_font, t.color, t.s, t.rc, DT_SINGLELINE | DT_VCENTER | DT_NOCLIP);

    BitBlt(screen, 0, 0, all.right, all.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, was_font);
    SelectObject(dc, was_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(w, &ps);
}

// The list the preset's button opens, in our colours. An item's number is its preset's.
static void draw_preset_item(const DRAWITEMSTRUCT& d) {
    const bool sel = d.itemState & ODS_SELECTED;
    HBRUSH b = CreateSolidBrush(sel ? HOT : SEL);
    FillRect(d.hDC, &d.rcItem, b);
    DeleteObject(b);
    SetBkMode(d.hDC, TRANSPARENT);
    HGDIOBJ was = SelectObject(d.hDC, g_font);
    RECT rc = d.rcItem;
    const int mid = (rc.top + rc.bottom) / 2, x = rc.left + px(12);
    const bool on = (int)d.itemID == g_chosen;
    draw_box(d.hDC, {x, mid - px(4), x + px(9), mid - px(4) + px(9)}, on ? ACCENT : sel ? HOT : SEL, on ? ACCENT : DIM, px(9));
    rc.left = x + px(18);
    for (const pm::Preset& p : g_presets)
        if (p.id == (int)d.itemID) draw_text(d.hDC, g_font, on ? ACCENT : TEXT, widen(p.name), rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SelectObject(d.hDC, was);
}
static void pick_preset() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    HBRUSH back = CreateSolidBrush(SEL);
    MENUINFO mi{};
    mi.cbSize = sizeof mi;
    mi.fMask = MIM_BACKGROUND | MIM_STYLE;
    mi.dwStyle = MNS_NOCHECK;
    mi.hbrBack = back;
    SetMenuInfo(menu, &mi);
    for (const pm::Preset& p : g_presets) AppendMenuW(menu, MF_OWNERDRAW, p.id, nullptr);
    RECT rc;
    GetWindowRect(g_look, &rc);
    TPMPARAMS keep{sizeof keep, rc};  // not over the button
    const int id = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_VERTICAL, rc.left, rc.bottom, g_wnd, &keep);
    DestroyMenu(menu);
    DeleteObject(back);
    if (id && id != g_chosen) note(pm::looks_choose(g_data.c_str(), id) ? L"" : L"Couldn't choose the preset.");
    refresh_buttons();
}
static void end_rename(bool keep) {
    if (!g_renaming) return;
    if (keep) {
        wchar_t text[64];
        GetWindowTextW(g_name, text, 64);
        std::wstring s = text;
        while (!s.empty() && s.back() == L' ') s.pop_back();
        while (!s.empty() && s[0] == L' ') s.erase(0, 1);  // (nothing left: back to "Preset 3")
        note(pm::looks_rename(g_data.c_str(), g_renaming, narrow(s).c_str()) ? L"" : L"Couldn't rename the preset.");
    }
    g_renaming = 0;
    SetFocus(g_rename);
    ShowWindow(g_name, SW_HIDE);
    ShowWindow(g_look, SW_SHOW);
    refresh_buttons();
    InvalidateRect(g_wnd, nullptr, FALSE);
}
static void begin_rename() {
    load_presets();
    const pm::Preset* p = chosen_preset();
    if (!p) return refresh_buttons();
    g_renaming = p->id;
    SetWindowTextW(g_name, widen(p->name).c_str());
    ShowWindow(g_look, SW_HIDE);
    ShowWindow(g_name, SW_SHOW);
    SetFocus(g_name);
    SendMessageW(g_name, EM_SETSEL, 0, -1);
    refresh_buttons();
    InvalidateRect(g_wnd, nullptr, FALSE);
}
static void delete_preset() {
    load_presets();
    const pm::Preset* p = chosen_preset();
    wchar_t path[MAX_PATH];
    if (p && pm::looks_file(g_data.c_str(), p->id, path)) {
        const std::wstring name = widen(p->name);
        int next = 0;  // the one after it is chosen, or the one before
        for (const pm::Preset& q : g_presets)
            if (q.id < p->id || (q.id > p->id && next < p->id)) next = q.id;
        if (recycle(path)) {
            if (next) pm::looks_choose(g_data.c_str(), next);
            note(L"Deleted " + name + L". Its file is in the Recycle Bin.");
        } else {
            note(L"Couldn't delete " + name + L".");
        }
    }
    refresh_buttons();
}

// Overwrite puts the look that's in the game now in the chosen preset's place, name kept. It takes two presses.
static void overwrite() {
    load_presets();
    const pm::Preset* p = chosen_preset();
    if (!p || g_taking) return;
    if (g_sure != p->id) {
        g_sure = p->id;
        g_over_until = GetTickCount64() + 5000;
        note(L"Press Sure? to replace " + widen(p->name) + L" with the look your character has in the game now.");
    } else {
        g_sure = 0;
        if (!pm::looks_ask(g_data.c_str())) return note(L"Couldn't ask the game.");
        g_taking = p->id;
        g_over_until = GetTickCount64() + 3000;
        note(L"");
    }
    SetTimer(g_wnd, ID_FAST, 100, nullptr);
}
static void overwrite_goes_on() {  // every 100 ms
    pm::Look l;
    const bool late = GetTickCount64() > g_over_until;
    if (g_sure) {
        if (late || g_sure != g_chosen) g_sure = 0, note(L"");
    } else if (g_taking && pm::looks_answered(g_data.c_str(), &l)) {
        pm::Preset p;
        wchar_t path[MAX_PATH];
        char text[pm::LOOK_TEXT];
        const bool there = pm::looks_read(g_data.c_str(), g_taking, &p) && pm::looks_file(g_data.c_str(), g_taking, path);
        const std::wstring name = widen(p.name);
        pm::look_format(l, text, sizeof text, p.name);
        if (!there) note(L"That preset is gone.");
        else if (!memcmp(p.look.rec, l.rec, pm::LOOK_RECORD)) note(name + L" is that very look already.");
        else if (!recycle(path)) note(L"Couldn't overwrite " + name + L".");
        else if (!pm::looks_put(g_data.c_str(), path, text, true)) note(L"Couldn't write " + name + L". Its old look is in the Recycle Bin.");
        else note(L"Overwrote " + name + L". Its old look is in the Recycle Bin.");
        g_taking = 0;
    } else if (g_taking && late) {
        pm::looks_unask(g_data.c_str());
        g_taking = 0;
        note(!g_fixes.looks ? L"Nothing was overwritten: Look presets is off." : L"Nothing was overwritten: be in character creation, or playing a character, and try again.");
    }
    if (!g_sure && !g_taking) KillTimer(g_wnd, ID_FAST);
}

// Import and Export: the Shopping Mod's .ds2cp files.
static const wchar_t* CP_FILTER = L"Look presets (*.ds2cp)\0*.ds2cp\0";
static void import_presets() {
    std::vector<wchar_t> names(32768);
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = g_wnd;
    o.lpstrFilter = CP_FILTER;
    o.lpstrFile = names.data();
    o.nMaxFile = (DWORD)names.size();
    o.lpstrTitle = L"Import look presets";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_EXPLORER | OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&o)) return;
    std::vector<std::wstring> files;  // one path, or a folder and the names in it
    for (const wchar_t* p = names.data(); *p; p += lstrlenW(p) + 1) files.push_back(p);
    if (files.size() > 1) {
        std::wstring folder = files[0];
        if (folder.back() != L'\\') folder += L'\\';
        files.erase(files.begin());
        for (std::wstring& f : files) f = folder + f;
    }
    int done = 0;
    std::wstring last, bad;
    for (const std::wstring& f : files) {
        pm::Look l;
        pm::Sliders s;
        pm::Preset p;
        std::string text, name;
        const std::wstring file = f.substr(f.find_last_of(L'\\') + 1);
        if (!read_file(f, text) || text.size() > 100000 || !pm::cp_read(text, &l, &s, &name)) {
            bad = L"Couldn't import " + file + L": it isn't a look preset of the Shopping Mod.";
            continue;
        }
        if (name.empty()) name = pm::cp_cut(narrow(file.substr(0, file.find_last_of(L'.'))), 40);
        if (pm::looks_add(g_data.c_str(), l, &p, &s, name.c_str()) == pm::ADD_FAILED || !pm::looks_choose(g_data.c_str(), p.id)) {
            bad = L"Couldn't save " + file + L" as a preset.";
            continue;
        }
        done++;
        last = widen(p.name);
    }
    if (!bad.empty()) note(bad);
    else if (done) note(L"Imported " + (done > 1 ? std::to_wstring(done) + L" presets" : last) + L". Load " + (done > 1 ? L"the chosen one" : L"it") + L" in character creation with L3+Y or F2.");
}
static void export_preset() {
    load_presets();
    const pm::Preset* c = chosen_preset();
    if (!c) return;
    const pm::Preset p = *c;
    const std::wstring name = widen(p.name);
    if (!p.has_sliders)  // only the game can work them out, and it does that by itself
        return note(L"The game has to prepare it first: open character creation or play a character, then press Export again.");
    wchar_t path[MAX_PATH] = L"";
    for (size_t i = 0, n = 0; i < name.size() && n < 60; i++)
        if (name[i] >= 32 && !wcschr(L"<>:\"/\\|?*", name[i])) path[n++] = name[i];
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = g_wnd;
    o.lpstrFilter = CP_FILTER;
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"ds2cp";
    o.lpstrTitle = L"Export a look preset";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&o)) return;
    const std::wstring file = path;
    note(write_file(file, pm::cp_write(p.look, p.sliders, p.name)) ? L"Exported " + name + L" to " + file.substr(file.find_last_of(L'\\') + 1) + L"."
                                                                    : L"Couldn't write " + file + L".");
}

static void draw_button(const DRAWITEMSTRUCT& d) {
    const bool off = d.itemState & ODS_DISABLED, down = d.itemState & ODS_SELECTED, big = d.CtlID == ID_LAUNCH;
    const bool focus = (d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT);
    FillRect(d.hDC, &d.rcItem, g_bg);
    draw_box(d.hDC, d.rcItem, off ? BG : down ? DOWN : g_hot == d.hwndItem ? HOT : big ? SEL : BG,
             off ? LINE : big || focus || g_hot == d.hwndItem ? ACCENT : LINE, px(8));
    wchar_t text[64];
    GetWindowTextW(d.hwndItem, text, 64);
    SetBkMode(d.hDC, TRANSPARENT);
    HGDIOBJ was = SelectObject(d.hDC, g_font);
    draw_text(d.hDC, g_font, off ? DIM : big ? ACCENT : TEXT, text, d.rcItem, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (d.CtlID == ID_LOOK && !off) {  // a small triangle: it opens a list
        const int x = d.rcItem.right - px(16), y = (d.rcItem.top + d.rcItem.bottom) / 2, s = px(4);
        const POINT t[3] = {{x - s, y - s / 2}, {x + s, y - s / 2}, {x, y + s / 2 + 1}};
        HBRUSH b = CreateSolidBrush(DIM);
        HGDIOBJ ob = SelectObject(d.hDC, b), op = SelectObject(d.hDC, GetStockObject(NULL_PEN));
        Polygon(d.hDC, t, 3);
        SelectObject(d.hDC, op);
        SelectObject(d.hDC, ob);
        DeleteObject(b);
    }
    SelectObject(d.hDC, was);
}

static WNDPROC g_button_proc;
static bool under_mouse(HWND w) {
    POINT p;
    return GetCursorPos(&p) && WindowFromPoint(p) == w;
}
static void set_hot(HWND b) {
    const HWND was = g_hot;
    if (was == b) return;
    g_hot = b;
    if (was) {  // both: the mouse may go straight from one to the next
        KillTimer(was, 1);
        InvalidateRect(was, nullptr, FALSE);
        UpdateWindow(was);
    }
    if (b) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, b, 0};
        TrackMouseEvent(&t);
        SetTimer(b, 1, 30, nullptr);
        InvalidateRect(b, nullptr, FALSE);
    }
}
static LRESULT CALLBACK button_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {  // a button that knows the mouse is on it
    if (m == WM_MOUSEMOVE) {
        if (under_mouse(w)) set_hot(w);  // a fast mouse is past it by now
    } else if (m == WM_MOUSELEAVE) {
        if (g_hot == w) set_hot(nullptr);
    } else if (m == WM_TIMER && wp == 1) {  // Windows doesn't always say that the mouse has left, so we look
        if (g_hot == w && !under_mouse(w)) set_hot(nullptr);
        return 0;
    }
    return CallWindowProcW(g_button_proc, w, m, wp, lp);
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (g_sure && LOWORD(wp) != ID_OVERWRITE) g_sure = 0, note(L"");
        if (LOWORD(wp) == ID_LAUNCH) {
            if (launch_game()) g_launched = GetTickCount64(), note(L"");
            else note(L"Couldn't start the game. Start it from Steam.");
            refresh_buttons();
        } else if (LOWORD(wp) == ID_UPDATE && !g_updating) {
            g_updating = true;
            refresh_buttons();
            HANDLE t = CreateThread(nullptr, 0, update_thread, nullptr, 0, nullptr);
            if (t) CloseHandle(t); else PostMessageW(w, WM_DONE, 0, 0);
        } else if (LOWORD(wp) == ID_CONTROLS) {
            g_open = !g_open;
            save_settings();
            refresh_buttons();
            fit_window(false);
        } else if (LOWORD(wp) >= ID_DZ_ON && LOWORD(wp) <= ID_ANTI_MORE) {
            const int id = LOWORD(wp), by = id == ID_DEAD_MORE || id == ID_ANTI_MORE ? 1 : -1;
            if (id == ID_DZ_ON) {
                g_dz.on = !g_dz.on;
            } else {
                int& v = id <= ID_DEAD_MORE ? g_dz.dead : g_dz.anti;
                v = pm::deadzone_clamp(v + by);
            }
            if (!save_deadzone()) note(L"Couldn't save the deadzone.");
            refresh_buttons();
            InvalidateRect(w, nullptr, FALSE);
        } else if (LOWORD(wp) >= ID_JUMP && LOWORD(wp) <= ID_LOOKS) {
            bool* const all[6] = {&g_fixes.jump, &g_fixes.logos, &g_fixes.offline, &g_fixes.menu, &g_fixes.borderless, &g_fixes.looks};
            bool& on = *all[LOWORD(wp) - ID_JUMP];
            on = !on;
            if (!save_fixes()) note(L"Couldn't save the setting.");
            else if (LOWORD(wp) == ID_LOGOS && g_running) note(L"The logos: from the next time the game starts.");
            else if (LOWORD(wp) == ID_OFFLINE && g_running) note(L"Offline or online: from the next time the game starts.");
            else if (LOWORD(wp) == ID_BORDERLESS) note(on ? L"With the game set to windowed in its own options, it fills the screen, at any resolution." : L"");
            else if (LOWORD(wp) == ID_MENU && g_running) note(L"The menu: from the next title screen.");
            refresh_buttons();
            InvalidateRect(w, nullptr, FALSE);
        } else if (LOWORD(wp) == ID_LOOK) {
            pick_preset();
        } else if (LOWORD(wp) == ID_RENAME) {
            if (g_renaming) end_rename(true);
            else begin_rename();
        } else if (LOWORD(wp) == ID_DELETE) {
            if (g_renaming) end_rename(false);
            else delete_preset();
        } else if (LOWORD(wp) == ID_OVERWRITE) {
            overwrite();
            refresh_buttons();
        } else if (LOWORD(wp) == ID_IMPORT || LOWORD(wp) == ID_EXPORT) {
            if (LOWORD(wp) == ID_IMPORT) import_presets();
            else export_preset();
            refresh_buttons();
        } else if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {  // Enter and Escape
            end_rename(LOWORD(wp) == IDOK);
        }
        break;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, TEXT);
        SetBkColor((HDC)wp, BG);
        return (LRESULT)g_bg;
    case WM_MEASUREITEM: {
        auto* m = (MEASUREITEMSTRUCT*)lp;
        m->itemWidth = px(LEFT_W) - GetSystemMetrics(SM_CXMENUCHECK) - 2 * GetSystemMetrics(SM_CXFIXEDFRAME);  // (Windows adds the first)
        m->itemHeight = px(28);
        return TRUE;
    }
    case WM_TIMER:
        if (wp == ID_FAST) overwrite_goes_on();
        refresh_buttons();
        break;
    case WM_DRAWITEM:
        if (((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_MENU) draw_preset_item(*(const DRAWITEMSTRUCT*)lp);
        else draw_button(*(const DRAWITEMSTRUCT*)lp);
        return TRUE;
    case WM_STATUS: {
        auto* s = (std::wstring*)lp;
        note(*s);
        delete s;
        break;
    }
    case WM_DONE:
        g_updating = false;
        refresh_buttons();
        InvalidateRect(w, nullptr, FALSE);
        break;
    case WM_MOUSEMOVE: set_hot(nullptr); break;  // it's between the buttons
    case WM_ERASEBKGND: return 1;  // paint() covers everything
    case WM_PAINT: paint(w); break;
    case WM_INPUTLANGCHANGE:  // another keyboard layout: other letters
        if (g_open) fit_window(false);
        return DefWindowProcW(w, m, wp, lp);
    case WM_DESTROY: PostQuitMessage(0); break;
    default: return DefWindowProcW(w, m, wp, lp);
    }
    return 0;
}

static void dark_title_bar() {  // Windows 10 2004 and later; from Windows 11 on also in our own colours
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    auto set = (HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD))(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (!set) return;
    BOOL dark = TRUE;
    set(g_wnd, 20, &dark, sizeof dark);  // DWMWA_USE_IMMERSIVE_DARK_MODE
    set(g_wnd, 35, &BG, sizeof BG);      // DWMWA_CAPTION_COLOR
    set(g_wnd, 36, &DIM, sizeof DIM);    // DWMWA_TEXT_COLOR
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    SetProcessDPIAware();  // sharp text on a scaled screen
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe;
    g_dir = g_dir.substr(0, g_dir.find_last_of(L"\\/") + 1);
    wchar_t la[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH);
    g_data = (n && n < MAX_PATH) ? std::wstring(la) + L"\\ds2-freecam\\" : g_dir;
    CreateDirectoryW(g_data.c_str(), nullptr);
    remove_old_copies();
    undo_turned_off();
    hold_mutex();
    load_settings();
    load_deadzone();
    load_fixes();
    pm::looks_import(g_data.c_str());

    HDC dc = GetDC(nullptr);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    DWORD fonts = 0;
    const wchar_t* face = AddFontMemResourceEx((void*)UI_FONT, sizeof UI_FONT, nullptr, &fonts) && fonts ? L"DS2 Freecam UI" : L"Consolas";
    auto font = [&](int size) {
        return CreateFontW(-px(size), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, face);
    };
    g_font = font(15);
    g_big = font(24);
    g_bg = CreateSolidBrush(BG);

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = g_bg;
    wc.lpszClassName = APP_CLASS;
    auto icon = [&](int w, int h) {  // app.rc; the exact size, so Windows doesn't shrink a bigger one
        return (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(w), GetSystemMetrics(h), 0);
    };
    wc.hIcon = icon(SM_CXICON, SM_CYICON);
    wc.hIconSm = icon(SM_CXSMICON, SM_CYSMICON);
    RegisterClassExW(&wc);
    g_wnd = CreateWindowW(wc.lpszClassName, L"DS2 Freecam", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                          CW_USEDEFAULT, CW_USEDEFAULT, 480, 300, nullptr, nullptr, inst, nullptr);
    dark_title_bar();
    auto button = [&](int x, int y, int bw, int bh, int id) {
        HWND h = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, px(x), px(y), px(bw), px(bh),
                               g_wnd, (HMENU)(INT_PTR)id, inst, nullptr);
        g_button_proc = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)button_proc);
        return h;
    };
    const int half = (LEFT_W - GAP) / 2, second = BUTTON_TOP + BIG_H + GAP;
    g_launch = button(MARGIN, BUTTON_TOP, LEFT_W, BIG_H, ID_LAUNCH);
    g_update = button(MARGIN, second, half, SMALL_H, ID_UPDATE);
    g_controls = button(MARGIN + half + GAP, second, half, SMALL_H, ID_CONTROLS);
    g_dz_on = button(MARGIN + LEFT_W - 100, DZ_TOP, 100, 30, ID_DZ_ON);
    for (int i = 0; i < 4; i++)
        g_dz_step[i] = button(i % 2 ? MARGIN + LEFT_W - STEP_W : STEP_X, DZ_TOP + (1 + i / 2) * DZ_ROW, STEP_W, 30, ID_DEAD_LESS + i);
    for (int i = 0; i < 6; i++) g_fix[i] = button(MARGIN + LEFT_W - 100, FIX_TOP + i * DZ_ROW, 100, 30, ID_JUMP + i);
    g_look = button(MARGIN, LOOK_TOP, LEFT_W, 30, ID_LOOK);
    HWND* const small[5] = {&g_overwrite, &g_rename, &g_delete, &g_import, &g_export};
    const int small_id[5] = {ID_OVERWRITE, ID_RENAME, ID_DELETE, ID_IMPORT, ID_EXPORT}, small_w = (LEFT_W - 4 * GAP) / 5;
    for (int i = 0; i < 5; i++) *small[i] = button(MARGIN + i * (small_w + GAP), LOOK_TOP + DZ_ROW, small_w, 30, small_id[i]);
    g_name = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, px(MARGIN + 10), px(LOOK_TOP + 8), px(LEFT_W - 20),
                           px(18), g_wnd, (HMENU)(INT_PTR)ID_NAME, inst, nullptr);
    SendMessageW(g_name, WM_SETFONT, (WPARAM)g_font, FALSE);
    SendMessageW(g_name, EM_SETLIMITTEXT, 40, 0);
    refresh_buttons();
    show_start_note();
    fit_window(true);
    SetTimer(g_wnd, ID_TIMER, 2000, nullptr);
    ShowWindow(g_wnd, show);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
