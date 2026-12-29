#include "common.h"
#include "MinHook.h"
#include "shots.h"

namespace pm {

// The mod is on while its app (updater/, DS2Freecam-Update.exe) is open. The app holds a named
// mutex, which Windows drops with it however it ends, so a crash or a shutdown can't leave the
// mod on. With the app closed when the game starts, none of that is hooked and this DLL
// only passes the controller on; opening the app installs the hooks then. Closing it puts
// everything back (overlay.cpp's frame()) and the hooks only pass through from there on.
// The stick deadzone (deadzone.cpp), the jump fix, the logo skip, starting offline and the faster menu (fixes.cpp) are apart from this:
// if they're on, they work with the app closed too. So does saving and loading a look (look.cpp).
static bool g_mh_ok, g_early;
static ULONGLONG g_loaded_at;
static volatile bool g_on;
bool mod_on() { return g_on; }

static bool app_open() {
#ifdef PM_DEV
    return true;
#endif
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\DS2FreecamAppOpen");
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    CloseHandle(h);  // at once: an open handle here would keep the mutex alive
    return true;
}

uintptr_t game_base() { return (uintptr_t)GetModuleHandleW(nullptr); }

// What works by its own settings, whether the app is open or not.
static void settings_poll() {
    deadzone_poll();
    fixes_poll();
}

static DWORD WINAPI init_thread(void*) {
    if (!g_mh_ok) return 0;
    if (!g_early) {
        logf("the app is closed: standing by");
        for (;; settings_poll()) {
            Sleep(500);  // first: the game's import isn't touched before it has started
            look_init();
            if (app_open()) break;
        }
        logf("the app was opened: starting");
    }
    // These hook the game's code, which the protection unpacks at start: not under the loader
    // lock, and a moment later.
    Sleep(500);
    xinput_init();
    xinput_hooks();
    camera_init();
    freecam_init();
    blur_init();
    shots_init();
    pose_init();
    position_init();
    hide_init();
    look_init();
    npc_init();
    npcpose_init();
    spot_init();
    kbm_init();
    g_on = true;
    if (!g_early) {
        // The game's own swap chain wasn't caught as it was made: find Present the other way,
        // no sooner than overlay_thread would.
        while (GetTickCount64() - g_loaded_at < 30000) Sleep(500), settings_poll();
        overlay_init_late();
    }
#ifdef PM_DEV
    devchan_start();
#endif
    for (;; Sleep(300)) {
        settings_poll();
        bool open = app_open();
        if (open == g_on) continue;
        g_on = open;
        logf("the app was %s: %s", open ? "opened" : "closed", open ? "on" : "off");
    }
}

}  // namespace pm

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        pm::log_init(inst);
        #ifndef FC_VERSION
#define FC_VERSION "dev"
#endif
        pm::logf("DS2 Freecam %s loaded (based on DS2 Photo Mode by reeleese), game base %p", FC_VERSION, (void*)pm::game_base());
        pm::fixes_early();
        // The swap-chain hook goes in now, before the game's code runs and makes its factory
        // (only exports of dxgi.dll, which is loaded: the game imports it).
        pm::g_mh_ok = MH_Initialize() == MH_OK;
        pm::g_loaded_at = GetTickCount64();
        pm::g_early = pm::app_open();
        if (pm::g_mh_ok && pm::g_early) pm::overlay_init();
        else if (!pm::g_mh_ok) pm::logf("MH_Initialize failed");
        HANDLE t = CreateThread(nullptr, 0, pm::init_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
