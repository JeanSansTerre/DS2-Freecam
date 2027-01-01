# DS2 Freecam

A free camera and travelling-shot tool for Dark Souls II: Scholar of the First Sin
(and later the original Dark Souls II). Offline use only.

Based on [DS2 Photo Mode](https://github.com/reeleese/DS2-Photo-Mode) by reeleese
(Apache-2.0); see `NOTICE.txt`. The world-freeze hook location comes from
[SilkySouls2](https://github.com/borgCode/SilkySouls2) by borgCode (MIT).

## Install and update

1. From the [latest release](../../releases/latest), download `DS2Freecam-Update.exe` and put it in
   the game's `Game` folder, next to `DarkSoulsII.exe`
   (usually `C:\Program Files (x86)\Steam\steamapps\common\Dark Souls II Scholar of the First Sin\Game`).
2. Run it and press **Update**. It installs `xinput1_3.dll` (the mod) next to the game. Press Update again
   whenever there's a new build; it also updates itself. If the game is open, restart it afterwards.
3. **Launch Dark Souls II** starts the game through Steam. **Show controls** opens the list of all shortcuts, and
   the app remembers whether you left it open.

**The mod is on while this window is open** (minimised is fine) and off when it's closed. That also works
while the game is running: open it and the mod starts within a second or so (up to half a minute if the game
has only just started); close it and the game is back to normal, with the world running, the normal camera and
all its buttons. With the window closed the DLL in the game folder only passes the controller on, with the stick deadzone, baby jump fix, logo skip, offline start and faster menu below if they're on. If the app
is killed or the PC shuts down, the mod is off too.

To remove the mod for good, delete `xinput1_3.dll` from the game folder.

## Borderless window

With the game set to windowed in its own options, its window fills the screen without a title bar or edges, so you can switch to
other windows at once. Any resolution works, and your screen's own is the sharpest. A picture of another shape keeps it, with black
bars. Full screen stays as it is. It works with the app closed too, and **Borderless window** in the app turns it off.

## Stick deadzone

The game ignores small stick movements, a lot of them. The app's **Stick deadzone** evens that out, as the
[Durazno](https://github.com/KrossX/Durazno) mod by KrossX does with its LinearADZ on, so Durazno isn't needed (its `xinput1_3.dll` can't be installed together with this one).

- **Deadzone**: how much of the stick's middle does nothing. Raise it if the character or camera drifts by itself.
- **Anti-deadzone**: where the game starts to notice the stick. Lower it if the smallest push already moves too much,
  raise it if there's still a dead middle.

It's for playing normally: it's saved, and **it works with the app closed too**, until you turn it off. While it's on, the
DLL redirects the game's own controller read, also with the app closed. Changes work at once, with the game running. The app says "working in game" once the game has
really read the sticks through it. The first time, the app takes over the values of a `Durazno.INI` in the game folder.

## Baby jump fix, startup logos, starting offline and faster menu

Four small fixes, on from the first install. They're saved and **work with the app closed too**. The app turns each on or off.
The first two do what the SotFS BabyJump & No-logo mod does, so its `dinput8.dll` isn't needed.

- **Baby jump fix**: the length of a jump comes from the running speed at that moment, which the game reads from a noisy source,
  so a sprinting jump sometimes comes out short for no reason. With the fix the game uses a steady reading of the same
  speed. It works at once, with the game running. If the BabyJump mod itself is installed too, ours leaves the jump to it.
- **Startup logos**: skipped when the game starts. A change counts from the next start.
- **Start offline**: the game behaves as if Steam were in offline mode, so it doesn't try to reach its servers and there's no
  connection attempt to cancel. Steam stays online, for friends, downloads and achievements. Turn it off to play online. A
  change counts from the next start.
- **Faster menu**: the title screen goes on to the main menu by itself. It doesn't wait for a button or for the picture to fade in,
  and the messages about being offline are left out. The idea comes from "Faster Menu" in
  [SilkySouls2](https://github.com/borgCode/SilkySouls2) by Shilkey (borgCode). Unlike there, the game still loads its saved
  settings on the way. It never decides whether the game is online: that's Start offline above, and with that off the game
  signs in as always. A change counts from the next title screen.

## Using it (Scholar 1.03)

The app lists all the controls (**Show controls**). That list is `updater/controls.h`: change it there with any shortcut.

**F11**, or **L3+R3** on the controller, cycles the camera:

1. World frozen, free camera. It has its own speed setting and flies through walls.
2. Camera locked where you left it, game running, so you can play in front of it.
3. Back to the normal camera.

The freeze is the game's own (the one it uses while waiting for a piece of map to load), so no other
mod is needed. A loading screen always goes back to the normal camera.

Free camera on the controller: sticks move and look, RT/LT go up and down as the camera sees it, hold B to go faster,
A puts the camera back on the character. While the world is frozen, each press of Y (N on the keyboard) moves it
on by one frame; hold it for about ten frames a second. L3+A opens and closes the settings panel in every camera
mode, also while the game runs; RB/LB switch tabs and the D-pad picks and changes a row. X (Delete
on the keyboard) puts the selected row back to its default (no pose, 0, Off, or the game's own camera); held, the whole tab. With the game running
the character stands still until you close it. Poses need the game running to start. A pose stays on in the
locked and the frozen camera, and ends when you're back in the normal camera with the panel closed.
On the keyboard: ZQSD (WASD) and the mouse, E/Q (E/A on AZERTY) go up and down, Space/Ctrl faster and
slower, R to reset, H for the settings panel (Tab and the arrows work it).

**L3+LB** (hold L3, then press LB), **F3**, or "Hide character" in the settings' Misc tab hides your character with
armour, weapons and shadow, in every camera mode, and brings them back. Only the picture changes: the character is
still there, so the area around stays loaded, and enemies can still see and hit it. It stays hidden through loading
screens, and is back when the game restarts.

**Look presets**: on the character creation screen, **L3+X** or **F1** saves the character's whole look, face and
body, as a new preset, and **L3+Y** or **F2** puts the chosen preset on another character there, gender included.
Name, class and gift stay as you chose them. The app lists the presets: choose the one to load, name them or delete
them. **Overwrite** puts the look your character has in the game now in the chosen preset's place and keeps its name; the old
look goes to the Recycle Bin. The hotkeys also work while the app's window is in front. The last one saved is chosen by itself. To reuse the look of a character you already have, load that save and
hold **F1** for a second while playing. All of it works with the app closed too, only without the text on screen.
Looks can't be loaded anywhere but on the creation screen. **Look presets** in the app turns all of this off, hotkeys
included. The presets are in `%LOCALAPPDATA%\ds2-freecam\looks`, one
small file each.
**Import** and **Export** read and write `.ds2cp` files, the presets of the
[Shopping Mod](https://www.nexusmods.com/darksouls2/mods/917) by \_DTG\_, so looks shared for it work here and yours work there.
Only the game can turn such a file's face sliders into a face and back: an imported preset is made ready the first time you load
it, and a preset can be exported once the game has run with this version, in character creation or playing a character.

**Play as nearest NPC** (Misc tab, a first version, not yet tried in game) lets you walk as an NPC standing within
15 m: the left stick walks and B runs, as the camera on screen sees it (ZQSD and Space on the keyboard). Your own
character is hidden and brought along, so the camera and the area follow. There are no attacks. While you play as
them neither of you can be hurt, and nobody else thinks or moves on their own. Turn it off and you both go back to
where you stood. They can go 80 m from their place. It works with NPCs who have a body of their own (Lucatiel, Pate,
Lenigrast, Chloanne, Gilligan...), not with those made like a player character (Carhillion, the Forlorn...). Back up
your save first, and don't use it together with DebugManager's Switch.

**NPC pose** (Pose tab) puts an NPC's own pose and idle movement on your
character. Stand within 8 m of them with the game running, go down to "Record nearest NPC" and press right: it
records for 12 seconds (press again to stop sooner). Your character takes the pose straight away, and it stays in the "NPC pose" row
from then on, in any map, also after the game restarts. Frame and Freeze work on it as on the other poses. Only the
body is copied, not the wall or chair they lean or sit on. Recording the same pose again replaces it, another pose of
the same NPC gets a number. The recordings are files in `%LOCALAPPDATA%\ds2-freecam\npc-poses`: delete one there to
drop it from the list.

The Camera tab sets the move speed and the turn speed (stick and mouse). Both are remembered, also after
closing the game.

**Depth blur** in the Misc tab turns off the game's depth of field, the blur on things nearer or further than what
the game's camera focuses on. It works in every camera mode and is remembered too. On means as the game's own
graphics option has it.

[DebugManager](docs/debugmanager.md) can still be installed. L3+Y is its shortcut; L3+R3 (its debug dash) and F11 are ours.

The log is in `%LOCALAPPDATA%\ds2-freecam\photo-mode.log`. Send it along when something goes wrong.

## Plan

1. Runs alongside DebugManager, with automatic builds and the one-button updater. (now)
2. Travelling shots. Keyboard: F5 sets A and F6 sets B from the current camera, F7 plays once
   and goes back to the normal view, F8 loops until pressed again, F9 opens the menu. Pad: hold
   R3, then D-pad left sets A, right sets B, up plays once (or stops), down opens the menu; the
   menu's "Play looping" row loops. R3 alone still locks on, when you let go of it. Shots play in
   any camera mode, including while you control your character. The menu's Type row picks the
   shot: Straight A to B; Curve A to B (Curve sideways and Curve up/down: how far it bows left or right, and up or down);
   Orbit me (starts at A and circles your character, following you; no B needed); Orbit point B
   (starts at A and circles B: put the camera on the thing to circle and set B). Orbits have a
   turn (45 to 720 degrees) and a direction; they always look at the centre. While a shot plays you can keep playing: the menu's Walking row
   (Steady, the default) keeps walking by the game's camera as it was when the shot started, so the
   shot's moving view doesn't turn your character, with the controller or the keyboard alike (the
   direction is turned inside the game, after its stick deadzone and its keys); Follows the shot walks relative to the shot's view; On the spot makes
   the character walk or run by itself without leaving its place, facing the way it did when the shot started, for as
   long as the shot plays. The next row sets the pace, from 10% (slowest) to 100% (a full run). It does nothing while a pose is on.
3. Saved shots, grouped by map: list, replay, rename, delete. The Saved shots row lists every
   shot, this map's first. Load at: Its own place (where it was saved) or Around me, which replays
   the same moves around where your character stands now, turned with the way it faces. A shot
   from another map always loads around you. Shots saved before this (build-61) kept no facing,
   so around you they keep their compass directions: moved, not turned.

## Building

Every push to `main` builds on GitHub Actions and publishes a `build-N` release. Locally, on Linux:
`./build.sh` (needs bash and [uv](https://docs.astral.sh/uv/)), `tests/run.sh` for the maths checks.
