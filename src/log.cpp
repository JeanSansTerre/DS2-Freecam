// photo-mode.log, in the mod's own folder outside the game folder
// (%LOCALAPPDATA%\ds2-freecam\, under Proton inside the game's Wine prefix), so the
// mod adds nothing to the game folder besides its own files.
#include "common.h"
#include <stdio.h>
#include <stdarg.h>

namespace pm {

static wchar_t g_dir[MAX_PATH];
static CRITICAL_SECTION g_lock;
static FILE* g_file;

static void pick_dir() {
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!n || n >= MAX_PATH - 32) n = GetTempPathW(MAX_PATH, base);
    if (!n || n >= MAX_PATH - 32) { g_dir[0] = 0; return; }
    if (base[n - 1] == L'\\' || base[n - 1] == L'/') base[--n] = 0;
    _snwprintf(g_dir, MAX_PATH, L"%ls\\ds2-freecam\\", base);
    CreateDirectoryW(g_dir, nullptr);
}

void log_init(HMODULE) {
    InitializeCriticalSection(&g_lock);
    pick_dir();
    if (!g_dir[0]) return;
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%lsphoto-mode.log", g_dir);
    wchar_t old[MAX_PATH];  // the last session's log is kept, for when the game had to be killed
    _snwprintf(old, MAX_PATH, L"%lsphoto-mode-previous.log", g_dir);
    MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
    g_file = _wfopen(path, L"w");
}

const wchar_t* data_dir() { return g_dir; }

bool read_data_file(const wchar_t* name, char* text, size_t n) {
    if (!g_dir[0] || lstrlenW(g_dir) + lstrlenW(name) >= MAX_PATH) return false;
    wchar_t path[MAX_PATH];
    lstrcpyW(path, g_dir);
    lstrcatW(path, name);
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const bool ok = ReadFile(h, text, (DWORD)n - 1, &got, nullptr);
    CloseHandle(h);
    text[ok ? got : 0] = 0;
    return ok;
}

bool signal_app(HANDLE* held, const wchar_t* name, bool on) {
    if (on == !!*held) return false;
    if (!on) {
        CloseHandle(*held);
        *held = nullptr;
        return false;
    }
    // Open to everyone, as the app's own mutex: only one of the two may run as administrator.
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
    SECURITY_ATTRIBUTES sa{sizeof sa, &sd, FALSE};
    *held = CreateMutexW(&sa, FALSE, name);
    return *held != nullptr;
}

void logf(const char* fmt, ...) {
    if (!g_file) return;
    EnterCriticalSection(&g_lock);
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_file, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_file, fmt, ap);
    va_end(ap);
    fputc('\n', g_file);
    fflush(g_file);
    LeaveCriticalSection(&g_lock);
}

}  // namespace pm
