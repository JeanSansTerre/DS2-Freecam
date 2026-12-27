// DS2 Freecam updater: a small window that installs the newest build of the mod.
//
// Put DS2Freecam-Update.exe in the game folder, next to DarkSoulsII.exe. The Update button asks
// GitHub for the latest release of the (private) DS2-Freecam repository, downloads its files and
// puts them beside itself. A file the game has open is renamed out of the way first (Windows
// allows renaming a loaded DLL), so updating works even with the game running; the new build
// is used the next time the game starts.
//
// The mod is on while this window is open. It holds a named mutex that the mod's DLL looks for
// (src/dllmain.cpp), also while the game runs. Windows drops the mutex when this program ends,
// whatever ended it, so the mod can't stay on by accident. Minimised counts as open.
//
// The repository is private, so GitHub wants a key: a fine-grained personal access token with
// read-only access to that repository's contents. It is pasted once and kept in
// %LOCALAPPDATA%\ds2-freecam\github-key.bin, encrypted for this Windows user (DPAPI).
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include "controls.h"

#ifndef FC_VERSION
#define FC_VERSION "dev"
#endif

static const wchar_t* OWNER_REPO = L"/repos/JeanSansTerre/DS2-Freecam/releases/latest";
static const wchar_t* UA = L"DS2Freecam-Updater";
// Files of a release that are installed; anything else in the release is ignored.
static const char* WANTED[] = {"xinput1_3.dll", "DS2Freecam-Update.exe", "ds2-freecam-licenses.txt"};

enum { ID_KEY = 101, ID_SAVE, ID_UPDATE, ID_HELP, ID_STATUS, ID_STATE, WM_STATUS = WM_APP + 1, WM_DONE };

static const wchar_t* DLL = L"xinput1_3.dll";
static const wchar_t* DLL_OFF = L"xinput1_3.dll.off";  // what Turn off in builds 30 to 32 renamed it to

static HWND g_wnd, g_key, g_save, g_update, g_status, g_state;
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

// ---- the key, encrypted for this Windows user
static std::wstring key_path() { return g_data + L"github-key.bin"; }
static bool save_key(const std::string& key) {
    DATA_BLOB in{(DWORD)key.size(), (BYTE*)key.data()}, out{};
    if (!CryptProtectData(&in, L"DS2 Freecam GitHub key", nullptr, nullptr, nullptr, 0, &out)) return false;
    bool ok = write_file(key_path(), std::string((char*)out.pbData, out.cbData));
    LocalFree(out.pbData);
    return ok;
}
static std::string load_key() {
    std::string blob;
    if (!read_file(key_path(), blob) || blob.empty()) return "";
    DATA_BLOB in{(DWORD)blob.size(), (BYTE*)blob.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return "";
    std::string key((char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return key;
}

// ---- HTTPS
struct Resp {
    DWORD code = 0;
    std::string body;
    std::wstring location;
    std::wstring error;
};

static Resp https_get(const std::wstring& url, const std::wstring& headers, bool follow) {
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
    if (!WinHttpSendRequest(q, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : (DWORD)-1, nullptr, 0, 0, 0) ||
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

// ---- just enough JSON for a GitHub release
static std::string json_str_after(const std::string& j, size_t from, const char* key, size_t* at = nullptr) {
    std::string k = std::string("\"") + key + "\":";
    size_t p = j.find(k, from);
    if (p == std::string::npos) return "";
    p += k.size();
    while (p < j.size() && j[p] == ' ') p++;
    if (p >= j.size() || j[p] != '"') return "";
    size_t e = j.find('"', p + 1);
    if (e == std::string::npos) return "";
    if (at) *at = e;
    return j.substr(p + 1, e - p - 1);
}

struct Asset { std::string name, api_url; };

static std::vector<Asset> assets_of(const std::string& j) {
    std::vector<Asset> out;
    size_t p = j.find("\"assets\":");
    while (p != std::string::npos) {
        size_t at;
        std::string url = json_str_after(j, p, "url", &at);
        if (url.empty()) break;
        p = at;
        if (url.find("/releases/assets/") == std::string::npos) continue;  // e.g. the uploader's url
        std::string name = json_str_after(j, at, "name", &at);
        out.push_back({name, url});
        p = at;
    }
    return out;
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

static void show_state() {
    SetWindowTextW(g_state, !exists(DLL) ? L"DS2 Freecam isn't installed yet: press Update."
                            : !g_signal  ? L"Something went wrong: DS2 Freecam is off. Close this window and open it again."
                                         : L"DS2 Freecam is ON while this window is open (minimised is fine). Close it to turn it off.");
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

static DWORD WINAPI update_thread(void*) {
    std::string key = load_key();
    if (key.empty()) { status(L"Paste your GitHub key above and press Save key first."); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
    std::wstring auth = L"Authorization: Bearer " + widen(key) + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";

    status(L"Asking GitHub for the newest build...");
    Resp r = https_get(std::wstring(L"https://api.github.com") + OWNER_REPO,
                       auth + L"Accept: application/vnd.github+json\r\n", true);
    if (!r.error.empty()) { status(L"Failed: " + r.error); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
    if (r.code == 401) { status(L"GitHub refused the key (wrong or expired). Paste a new one and press Save key."); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
    if (r.code == 404) { status(L"No build found. Either nothing is published yet, or the key can't read the DS2-Freecam repository."); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
    if (r.code != 200) { status(L"GitHub answered " + std::to_wstring(r.code) + L". Try again in a minute."); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }

    std::wstring tag = widen(json_str_after(r.body, 0, "tag_name"));
    std::vector<Asset> assets = assets_of(r.body);
    if (tag == installed_version() && exists(DLL)) {
        status(L"You already have the newest build, " + tag + L".");
        PostMessageW(g_wnd, WM_DONE, 0, 0);
        return 0;
    }
    int installed = 0;
    for (const Asset& a : assets) {
        bool want = false;
        for (const char* w : WANTED) want |= a.name == w;
        if (!want) continue;
        status(L"Downloading " + widen(a.name) + L"...");
        // The asset API answers with a redirect to a signed download address, which must be
        // fetched without our key.
        Resp d = https_get(widen(a.api_url), auth + L"Accept: application/octet-stream\r\n", false);
        if (d.error.empty() && (d.code == 301 || d.code == 302 || d.code == 307) && !d.location.empty())
            d = https_get(d.location, L"", true);
        if (!d.error.empty() || d.code != 200 || d.body.empty()) {
            status(L"Failed to download " + widen(a.name) + (d.error.empty() ? L" (code " + std::to_wstring(d.code) + L")" : L": " + d.error));
            PostMessageW(g_wnd, WM_DONE, 0, 0);
            return 0;
        }
        std::wstring err;
        if (!install(widen(a.name), d.body, err)) { status(L"Failed: " + err); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
        installed++;
    }
    if (!installed) { status(L"The newest build, " + tag + L", has no files to install."); PostMessageW(g_wnd, WM_DONE, 0, 0); return 0; }
    write_file(g_dir + L"ds2-freecam-version.txt", narrow(tag) + "\n");
    status(L"Installed " + tag + L". To use it, close this window and open it again, and restart the game if it's running.");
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

static void show_start_status() {
    std::wstring s = L"Installed build: " + installed_version() + L".";
    if (GetFileAttributesW((g_dir + L"DarkSoulsII.exe").c_str()) == INVALID_FILE_ATTRIBUTES)
        s += L"\r\nWarning: DarkSoulsII.exe isn't in this folder. Put this updater in the game's Game folder.";
    if (load_key().empty()) s += L"\r\nFirst time: make a GitHub key (How to make a key), paste it above and press Save key.";
    SetWindowTextW(g_status, s.c_str());
}

// ---- the list of controls (controls.h), drawn straight onto the window: the first sections under
// the buttons, the rest in a second column. Sized by measuring the text, so any font fits.
struct Text { RECT rc; std::wstring s; bool head; };
static std::vector<Text> g_texts;
static HFONT g_font, g_bold;
static const int MARGIN = 12, LEFT_W = 520, LEFT_TOP = 270;  // the buttons and status above the list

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

static SIZE layout_controls() {  // fills g_texts; the client size the window needs
    const int N = sizeof CONTROLS / sizeof CONTROLS[0], GAP = 20;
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
    line += 3;
    const int width = w[0] + w[1] + w[2] + 2 * GAP;
    const int right = MARGIN + (width > LEFT_W ? width : LEFT_W) + 2 * MARGIN;

    auto height = [&](int from, int to) {
        int h = 0;
        for (int i = from; i < to; i++) h += CONTROLS[i].pad || i == from ? line : line + line / 2;
        return h;
    };
    int split = N, best = 1 << 30;  // the section that starts the second column: where the window is lowest
    for (int i = 0; i < N; i++) {
        if (CONTROLS[i].pad) continue;
        int l = LEFT_TOP + height(0, i), r = MARGIN + height(i, N);
        if ((l > r ? l : r) < best) best = l > r ? l : r, split = i;
    }
    g_texts.clear();
    int x = MARGIN, y = LEFT_TOP;
    for (int i = 0; i < N; i++) {
        const Control& c = CONTROLS[i];
        if (i == split) x = right, y = MARGIN;
        if (!c.pad) {
            if (i && i != split) y += line / 2;
            g_texts.push_back({{x, y, x + width, y + line}, c.what, true});
        } else {
            const std::wstring cell[3] = {c.what, c.pad, key_names(c.keys)};
            for (int k = 0, cx = x; k < 3; cx += w[k++] + GAP) g_texts.push_back({{cx, y, cx + w[k] + 2, y + line}, cell[k], false});
        }
        y += line;
    }
    return SIZE{right + width + MARGIN, best + MARGIN};
}

static void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
    HGDIOBJ was = SelectObject(dc, g_font);
    for (Text& t : g_texts) {
        SelectObject(dc, t.head ? g_bold : g_font);
        DrawTextW(dc, t.s.c_str(), -1, &t.rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_NOCLIP);
    }
    SelectObject(dc, was);
    EndPaint(w, &ps);
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == ID_SAVE) {
            wchar_t buf[512] = {};
            GetWindowTextW(g_key, buf, 512);
            std::string k = narrow(buf);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\r' || k.back() == '\n')) k.pop_back();
            while (!k.empty() && k.front() == ' ') k.erase(0, 1);
            if (k.empty()) { SetWindowTextW(g_status, L"Paste the key into the box first."); break; }
            if (save_key(k)) { SetWindowTextW(g_key, L""); SetWindowTextW(g_status, L"Key saved. Press Update."); }
            else SetWindowTextW(g_status, L"Could not save the key.");
        } else if (LOWORD(wp) == ID_UPDATE) {
            EnableWindow(g_update, FALSE);
            HANDLE t = CreateThread(nullptr, 0, update_thread, nullptr, 0, nullptr);
            if (t) CloseHandle(t); else PostMessageW(w, WM_DONE, 0, 0);
        } else if (LOWORD(wp) == ID_HELP) {
            ShellExecuteW(w, L"open", L"https://github.com/JeanSansTerre/DS2-Freecam/blob/main/docs/github-key.md",
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case WM_STATUS: {
        auto* s = (std::wstring*)lp;
        SetWindowTextW(g_status, s->c_str());
        delete s;
        break;
    }
    case WM_DONE: EnableWindow(g_update, TRUE); show_state(); break;
    case WM_PAINT: paint(w); break;
    case WM_INPUTLANGCHANGE:  // another keyboard layout: other letters
        layout_controls();
        InvalidateRect(w, nullptr, TRUE);
        return DefWindowProcW(w, m, wp, lp);
    case WM_DESTROY: PostQuitMessage(0); break;
    default: return DefWindowProcW(w, m, wp, lp);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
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

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"DS2FreecamUpdater";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    std::wstring title = L"DS2 Freecam (" + widen(FC_VERSION) + L")";
    g_wnd = CreateWindowW(wc.lpszClassName, title.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          CW_USEDEFAULT, CW_USEDEFAULT, 560, 310, nullptr, nullptr, inst, nullptr);
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    NONCLIENTMETRICSW ncm{sizeof ncm};
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0)) font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf{};
    GetObjectW(font, sizeof lf, &lf);
    lf.lfWeight = FW_BOLD;
    g_font = font;
    g_bold = CreateFontIndirectW(&lf);
    SIZE size = layout_controls();
    RECT rc{0, 0, size.cx, size.cy};
    AdjustWindowRect(&rc, (DWORD)GetWindowLongPtrW(g_wnd, GWL_STYLE), FALSE);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    RECT area{};  // the screen without the taskbar
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) area = {0, 0, ww, wh};
    int wx = area.left + (area.right - area.left - ww) / 2, wy = area.top + (area.bottom - area.top - wh) / 2;
    SetWindowPos(g_wnd, nullptr, wx > area.left ? wx : area.left, wy > area.top ? wy : area.top, ww, wh, SWP_NOZORDER);
    auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int cw, int ch, int id) {
        HWND h = CreateWindowW(cls, text, WS_CHILD | WS_VISIBLE | style, x, y, cw, ch, g_wnd, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
        return h;
    };
    mk(L"STATIC", L"GitHub key (only needed once):", 0, 12, 14, 200, 20, 0);
    g_key = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | ES_PASSWORD, 12, 36, 400, 24, ID_KEY);
    g_save = mk(L"BUTTON", L"Save key", BS_PUSHBUTTON, 420, 35, 110, 26, ID_SAVE);
    mk(L"BUTTON", L"How to make a key", BS_PUSHBUTTON, 12, 70, 150, 26, ID_HELP);
    g_update = mk(L"BUTTON", L"Update", BS_DEFPUSHBUTTON, 380, 70, 150, 40, ID_UPDATE);
    g_status = mk(L"STATIC", L"", 0, 12, 172, 520, 90, ID_STATUS);
    g_state = mk(L"STATIC", L"", SS_CENTERIMAGE, 12, 124, 520, 32, ID_STATE);
    show_state();
    show_start_status();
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
