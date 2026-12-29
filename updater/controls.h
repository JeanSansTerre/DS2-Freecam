// The controls listed in the app's window. This is the one place to add, change or remove a line:
// the window lays itself out around whatever is here, in this order.
//
// A line is {what it does, controller, keyboard}. A section starts with {name} alone.
// Letter keys go by where they sit on the keyboard, not by their letter (key_at in src/kbm.cpp):
// write such a key as ~ and its QWERTY letter, and the window shows the one on the keyboard in
// use ("~W" is Z on AZERTY). Function keys, Tab, Space and so on are written as they are.
#pragma once

struct Control { const wchar_t *what, *pad, *keys; };

static const Control CONTROLS[] = {
    {L"Any time (L3 and R3: press the stick in)"},
    {L"Camera: frozen, then locked, then normal", L"L3 + R3", L"F11"},
    {L"Open or close the settings", L"L3 + A", L"~H"},
    {L"Hide or show your character", L"hold L3, press LB", L"F3"},

    {L"On the character creation screen (app open or not)"},
    {L"Save the look", L"L3 + X", L"F1"},
    {L"Load the saved look", L"L3 + Y", L"F2"},
    {L"Load it but keep the gender", L"L3 + RB", L"F4"},
    {L"While playing: save your character's look", L"-", L"hold F1"},

    {L"Travelling shots"},
    {L"Set the start (A)", L"R3 + D-pad left", L"F5"},
    {L"Set the end (B)", L"R3 + D-pad right", L"F6"},
    {L"Play once, or stop", L"R3 + D-pad up", L"F7"},
    {L"Play on a loop, or stop", L"in the shot menu", L"F8"},
    {L"Open or close the shot menu", L"R3 + D-pad down", L"F9"},

    {L"Free camera (world frozen)"},
    {L"Move", L"Left stick", L"~W ~A ~S ~D"},
    {L"Look around", L"Right stick", L"Mouse"},
    {L"Up / down", L"RT / LT", L"~E / ~Q"},
    {L"Faster (hold)", L"B", L"Space"},
    {L"Slower (hold)", L"-", L"Ctrl"},
    {L"Zoom", L"in the settings", L"Mouse wheel"},
    {L"Next frame (hold to keep going)", L"Y", L"~N"},
    {L"Back to the game's own view", L"A", L"~R or Backspace"},

    {L"In the settings"},
    {L"Switch tab", L"RB / LB", L"Tab"},
    {L"Pick a row, change it", L"D-pad", L"Arrows"},
    {L"Reset the row (hold: the whole tab)", L"X", L"Delete (Suppr)"},

    {L"Playing as an NPC (settings, Misc tab)"},
    {L"Walk", L"Left stick", L"~W ~A ~S ~D"},
    {L"Run (hold)", L"B", L"Space"},

    {L"Copying an NPC's pose (settings, Pose tab)"},
    {L"Record nearest NPC: start, or stop", L"D-pad right", L"Right arrow"},

    {L"In the shot menu"},
    {L"Pick a row, change it", L"D-pad", L"Arrows"},
    {L"Use the row", L"A", L"Enter"},
    {L"Close", L"B", L"Backspace"},
};
