// Travelling shots (shots.cpp). The render thread drives them; the camera hook asks for the
// shot's camera on the game thread.
#pragma once
#include "common.h"
#include "shotmath.h"

namespace pm {

void shots_init();  // after the game has unpacked: finds the map id, loads the saved shots
void shots_frame(const Pad& pad, float dt);                // render thread, each frame
void shots_draw(float px, float py, float pw, float ph);   // render thread, inside the ImGui frame
bool shots_override(Key& out);   // camera hook: the shot's camera this frame, if one is playing
void shots_r3_used();     // this hold of R3 was a chord: no lock-on when it's let go
bool shots_playing();     // a shot has the picture: the free camera underneath stays put
void shots_off();         // render thread: stops the shot and closes the menu
void shots_menu_close();  // render thread
bool shots_menu_open();  // the shot menu has the pad and the keys: the game and our panels ignore them
bool shots_hide_from_game(DWORD user, WORD* buttons);  // xinput proxy: drops our chord's buttons
bool camera_game_key(Key& out);
bool camera_stick_map(float out[4]);
bool camera_walk_turn(float* x, float* z);  // camera.cpp: a level walking direction from the game (turned by the shot's view) turned to the shot's start view instead  // camera.cpp: while a shot plays, the left stick turn that keeps walking on the game's camera
bool shots_steady_walk();
bool shots_on_spot(float* pace);  // any thread: a shot plays and the character should walk on the spot, this fast (0..1)
bool camera_player_yaw(float* yaw);  // camera.cpp: the way the character faces
bool camera_player_pos(Vec3* out);  // camera.cpp: the character's feet (false: not in game)  // camera.cpp: the game's camera last frame (false: none yet)

}  // namespace pm
