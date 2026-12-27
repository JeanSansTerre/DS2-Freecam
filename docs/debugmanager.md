# Using DebugManager with DS2 Freecam

DebugManager (v2.22, for Scholar 1.03) turns on the game's own debug tools, including a real pause.
DS2 Freecam no longer needs it (it has its own freeze and camera modes, on F11 or L3+R3), but both can be
installed together.

1. Unpack the game with UXM (Nexus Mods: "UXM Selective Unpacker").
2. Copy `Boot`, `font` and the `.properties` files from the DebugManager download into the `Game`
   folder, next to `DarkSoulsII.exe`.
3. Copy `DebugManager.dll` there too and rename it `dinput8.dll`.
4. Keep `xinput1_3.dll` (DS2 Freecam) in the same folder: both load with the game.

The game opens on a green screen with a SceneSelect window; load your save from there.
L3+Y cycles DebugManager's own camera modes; in time-freeze, Y steps one frame. DebugManager forces offline play.
