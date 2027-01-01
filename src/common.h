// Shared declarations for the DS2 photo-mode DLL.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdint.h>

namespace pm {

// log.cpp: photo-mode.log in data_dir().
void log_init(HMODULE self);
void logf(const char* fmt, ...);
const wchar_t* data_dir();  // %LOCALAPPDATA%\ds2-photo-mode\ (trailing backslash), or "" if none
bool read_data_file(const wchar_t* name, char* text, size_t n);  // a small text file in there, as the app writes them
bool signal_app(HANDLE* held, const wchar_t* name, bool on);     // holds or drops a mutex the app looks for; true: newly held

// xinput_proxy.cpp
bool xinput_init();
void xinput_hooks();      // what the game reads goes through our filter
void xinput_game_hook();  // only the game's own read: all the deadzone needs
DWORD real_get_state(DWORD user, XINPUT_STATE* st);  // the pad as it really is

// deadzone.cpp: the stick deadzone for normal play, also with the app closed
void deadzone_poll();  // init_thread, twice a second or so: its settings file, and the sign for the app
LONG deadzone_before(XINPUT_GAMEPAD* g);         // what the game is about to read: drops small movements...
void deadzone_after(XINPUT_GAMEPAD* g, LONG s);  // ...and, after our own changes, steps past the game's deadzone

// fixes.cpp: the jump fix and the logo skip, also with the app closed
void fixes_early();  // DllMain, before the game runs: the logos
void fixes_poll();   // init_thread, as deadzone_poll: the jump

// borderless.cpp: the game's window fills the screen in windowed mode, also with the app closed
bool borderless_poll(bool on);  // as deadzone_poll; true: it's borderless now

// input.cpp: the pad as photo mode sees it, read once per frame on the render thread.
struct Pad {
    bool connected = false;
    WORD buttons = 0, pressed = 0;  // held, and newly pressed this frame
    float wheel = 0;  // mouse wheel notches this frame (up positive)
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;  // sticks -1..1 (dead zone applied), triggers 0..1
    // The free camera's actions, from whichever device: pad RT/LT, B, RB/LB, A; the keys in kbm.cpp.
    float rise = 0;              // up (1) or down (-1); 6DOF: roll right or left
    float fast = 0, slow = 0;    // 0..1
    int tab = 0;                 // next (1) or previous (-1) panel
    bool panel = false;          // open or close the settings panel (key H, pad L3+A)
    bool hide = false;           // hide or show the character (pad L3+LB; key F3 is in hide.cpp)
    bool step = false;           // held: move the frozen world on by a frame (pad Y, key N)
    bool reset = false;          // back to the game's camera
    bool undo = false;           // held: the settings' row, then tab, back to default (pad X, key Delete)
};
const Pad& pad_poll();  // once per frame
// kbm.cpp: keyboard and mouse as pad actions (while the free camera is on); blanks the game's own keyboard/mouse
void kbm_init();   // hooks the game's DirectInput keyboard and mouse reads
void kbm_poll(Pad& pad, WORD prev_buttons, float dt);
bool kbm_last_used();  // the last input was keyboard or mouse (the hints show keys), else the pad
void kbm_pad_used();
// Key positions (scan codes) of the QWERTY letters used, and their letter in the current layout.
enum { SC_Q = 0x10, SC_W = 0x11, SC_E = 0x12, SC_R = 0x13, SC_A = 0x1E, SC_S = 0x1F, SC_D = 0x20, SC_H = 0x23, SC_N = 0x31 };
UINT key_at(UINT sc);
char key_letter(UINT sc);
extern volatile bool g_photo_mode;  // photo mode on: the game sees a neutral pad


// overlay.cpp
bool mod_on();             // dllmain.cpp: the app is open (any thread)
bool overlay_init_late();  // the same, once the game has long been running
bool overlay_init();  // hooks IDXGISwapChain::Present on the game's own swap chain; call from DllMain

// camera.cpp
void camera_init();
void camera_frame(const Pad& pad, float dt);  // render thread, once per frame: the sticks

// freecam.cpp: F11 / L3+R3 cycles normal -> frozen world and free camera -> locked camera -> normal
void freecam_init();
void freecam_off();              // render thread: back to the normal camera, the world running
void freecam_cycle();            // a press, from any thread
bool freecam_in_world();         // the player is in the world (not a loading screen, a warp or the title)
bool freecam_locked();           // the camera is locked where it was left, the game runs
bool freecam_holding();          // the world is frozen (and not moving on by a frame right now)
void freecam_frame(const Pad& pad, float dt);  // render thread, each frame: applies presses, keeps the world frozen
void freecam_step_once();        // render thread: while frozen, let the world move on by one frame
void freecam_draw(float px, float py, float pw);  // the mode's name for a moment

// hide.cpp: the character isn't drawn (L3+LB, F3), in every camera mode
void hide_init();
bool hide_available();  // the game's switch was found
bool hide_on();
void hide_set(bool on);
void hide_frame(const Pad& pad, float dt);  // render thread, each frame
void hide_off();                            // render thread: shown again
void hide_draw(float px, float py, float pw);

// look.cpp: saves a look on the character creation screen and loads it there (L3+X / F1, L3+Y / F2),
// and saves a playing character's (F1 held). It works with the app closed too.
void look_init();                                // init_thread; once, further calls do nothing
void look_switch(bool on);                       // init_thread, twice a second: the presets and their shortcuts
void look_hide_from_game(DWORD user, WORD* buttons);         // xinput proxy: drops our chords' buttons
void look_draw(float px, float py, float pw);    // render thread: the shortcuts, while the screen is open

// npc.cpp: play as the nearest NPC (Misc tab), the player hidden and brought along
void npc_init();
bool npc_available();  // the game's functions were found
bool npc_on();
void npc_set(bool on);
void npc_frame(const Pad& pad, float dt);  // render thread, each frame
void npc_off();                            // render thread: the player has control again
void npc_draw(float px, float py, float pw);
void npc_hide_from_game(WORD* buttons);    // xinput proxy: drops the hidden player's buttons

const char* npc_short_name(int id);        // by ChrParam id; null: not one we know
uint8_t* npc_near(uint8_t* player, float reach, int* id);  // game thread: the nearest character, NPCs first
bool npc_present(uint8_t* chr);            // game thread: still in the world

// spot.cpp: the character walks or runs on the spot while a shot plays (the shot menu's Walking row)
void spot_init();        // after pose_init
bool spot_available();   // the game's functions were found
bool spot_on();          // it is now: the player gets no root motion (game thread)

// npcpose.cpp: an NPC's pose and idle movement on the player, recorded once and kept (Pose tab)
void npcpose_init();
void npcpose_frame(float dt);  // render thread, each frame
void npcpose_draw(float px, float py, float pw);
int npcpose_count();           // with "None", which is 0
const char* npcpose_name(int i);
int npcpose_selected();
void npcpose_select(int i);
float npcpose_frame_fraction();
void npcpose_set_frame_fraction(float f);  // goes there, and holds
bool npcpose_frozen();
void npcpose_set_freeze(bool on);
bool npcpose_recording();
void npcpose_record(bool on);  // false: that's enough, keep it

// blur.cpp: the game's depth of field, which can be turned off
void blur_init();
bool blur_hooked();
bool blur_on();          // false: left out of the picture while the mod is on
void blur_set(bool on);

// ui.cpp: the panels and their buttons (render thread)
bool ui_panel_open();  // the settings panel is open: the game gets no input (any thread)
void ui_close();
bool ui_scene_on();    // her pose and offset are kept: free or locked camera, or the panel is open
void ui_input(const Pad& pad, float dt);
void ui_draw(float pic_x, float pic_y, float pic_w, float pic_h);  // the game's picture, in pixels

// snap.cpp: Steam screenshot with the panels hidden
enum { SNAP_HIDE = 1, SNAP_CAPTURE = 2 };
void snap_request();
int snap_frame(float dt);   // render thread, each frame: SNAP_* flags for this frame
void snap_captured(const uint8_t* rgb, int w, int h);  // the frame's pixels (null: failed)
const char* snap_toast();   // a result to show for a moment, or null

// hud.cpp: the game's HUD, hidden while photo mode is on unless Y brings it back
void hud_init();
void hud_frame();   // render thread, each frame: applies the wanted state
void hud_toggle();  // Y
bool hud_shown();

// hint.cpp: the start hint (first run, or photo mode unopened for 30 days); records each opening
void hint_draw(float px, float py, float ph, float dt);  // render thread, each frame

// devchan.cpp (dev builds): file command channel for reverse engineering.
void devchan_start();
void devchan_frame();  // render thread: reapplies `hold` values

uintptr_t game_base();
uint8_t* find_pattern(const char* pat);
uint8_t* find_pattern_any(const char* pat);  // camera.cpp: the same over every code section  // camera.cpp: hex bytes, ?? wild, in the exe's first .text
void game_manager_find();              // camera.cpp: looks for it (init_thread)
uintptr_t* game_manager_ptr();         // camera.cpp: &GameManagerImp (null if not found)

// pose.cpp: the Pose panel's engine (plays the game's own animations on the player)
void pose_init();
void pose_frame(float dt);  // render thread, each frame (photo mode off: the character is given back)
bool pose_hooked();
int pose_count();
const char* pose_name(int i);
int pose_selected();             // 0: none
void pose_select(int i);         // plays it
float pose_frame_fraction();     // how far into the pose, 0..1
void pose_set_frame_fraction(float f);  // plays (or rewinds) to there, then holds
bool pose_frozen();
void pose_set_freeze(bool on);
float pose_turn();               // radians from where she faced
void pose_set_turn(float rad);
#ifdef PM_DEV
void pose_dev(const char* args, char* out, size_t n);  // devchan `pose ...`
#endif

// position.cpp: the Position panel's engine (moves and turns where the character is drawn;
// her physics stays put). Offsets in her own frame, from where she is; cleared when photo mode
// closes.
enum { POSN_X, POSN_Y, POSN_Z, POSN_PITCH, POSN_YAW, POSN_ROLL };
void position_init();
void position_frame(float dt);  // render thread, each frame
bool position_hooked();
float position_get(int axis);   // metres or radians
void position_set(int axis, float v);
void position_reset();
#ifdef PM_DEV
void position_dev(const char* args, char* out, size_t n);  // devchan `posn ...`
#endif

}  // namespace pm
