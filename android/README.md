# Android app

The reference for the app's controls, settings and switches. Building and installing are in the
[top README](../README.md) (`./make_apk.sh <PsoBB.exe>`, then `adb install` and push your game folder,
with `build/PsoBB_clean.exe` as its `PsoBB.exe`, to `/sdcard/Android/data/com.psobb.port/files/game`).

Log: `adb logcat -s psobb` or `files/log.txt`.

Controls: the controller is a DirectInput gamepad to the game (what x360ce-style wrappers do on
PC), so movement is analog and the game's own pad settings apply. It reports X/Y = left stick,
Rx/Ry = right stick, Z = triggers, a POV hat = d-pad, and buttons 0-11 = A X B Y R1 L1 Start
Select L3 R3 L2 R2 (in that order so the game's default layout gives B = cancel, L1 = camera
recentre) (L3 is kept for the soft keyboard). The right stick turns the camera (the port's
version of Ephinea's "Analog Camera Control"; `PSO_CAM_INVERT=1` reverses it); the game's own
recentre button still works. `PSO_PAD=0` turns this off; the pad then
types keys instead (A = Enter, B = Escape, X/Y/R1 = Z/X/C, L1 = Ctrl, R2 = Shift, L2 = Space,
d-pad / stick = arrows; override with `files/game/keymap.txt`, lines
`<android keycode> <DIK hex> <VK hex>`). Touch = mouse. Up/down on the right stick tilts the camera over or under the character
(`PSO_CAM_INVERT_Y=1` flips it), starting from the camera's current angle and holding the angle chosen
while the game would re-angle it for terrain; L1 (recentre) or a new area gives the angle back to the game. The game's auto camera (swinging behind the character while walking,
and after standing still) is off, since the stick turns the camera; the recentre button still works.
`PSO_CAM_FOLLOW=1` turns auto camera back on. The tilt is applied to the drawn view only, so name tags
and other 2D markers keep the game's untilted placement.

## Server

The app runs its own newserv (unless the APK was built with `--no-server`): on start it
unpacks newserv's data into the app's private storage and starts the server in the background; it
stops with the game. The game's `localhost` connections reach it, and a login waits while it is still
starting. Its saves (characters, bank, guild cards, accounts in `players`, `licenses`, `teams`) stay
in the app's private storage and are never overwritten by an update; a fresh server creates an account
for whatever user name and password you first log in with. newserv's patch folder holds links to the
game's own files in `files/game/data`, so it reads the same data and never replaces any of it. Its
output is in `files/newserv.log`.

To play against newserv on a PC instead:

- **USB:** `./android/adb_reverse.sh` tunnels newserv's ports from the phone to the PC (rerun after reconnecting the cable).
- **Wi-Fi:** put the PC's LAN address or host name in `files/game/server.txt`. The game's `localhost` and every
  connection to 127.0.0.1 (newserv's redirects) go there. newserv's `LocalAddress` must then be the PC's LAN address.

## Typing

Login is remembered, as with the Ephinea launcher's option: the port defaults the registry value
ACCOUNT_CHECK to 1, so after a successful login the game keeps the user ID and its encrypted
password (in `files/game/registry.txt`) and logs in with them next time. `PSO_REMEMBER_LOGIN=0`
turns this off.

The soft keyboard opens by itself while a game text field is being edited (select the field and press A)
and closes when the field is confirmed (keyboard's done key / Enter) or left. The lobby chat bar does
not open it (it is always live): open the keyboard for chat with L3 or a two-finger tap. The picture moves above the
keyboard while it is open. Left-stick click (L3) or a two-finger tap toggles it by hand;
`PSO_AUTO_KEYBOARD=0` turns the automatic behaviour off. Hardware keyboards work too.

Soft keyboards deliver text through an InputConnection, which a bare NativeActivity lacks, so the app's
activity (`android/java/.../PsoActivity.java`) adds a hidden text view that forwards it to the game.

## Display

The game renders at the screen's native resolution (1920x1080 on a 16:9 device), not 640x480:
3D scenes widen to fill 16:9 (Hor+), 2D menus stay 4:3 in the centre, and full-width 2D layers
(fades, backgrounds) stretch to the edges. Override with `PSO_RES=WxH` or `PSO_ASPECT=4:3`.

## Debug

`files/game/env.txt`: `KEY=VALUE` lines set environment variables (`INPUT_TRACE=1`, `IMPORT_TRACE=1`, `FILE_TRACE=1`,
`D3D_DUMP=n` + `D3D_DUMP_DIR=...` to save every n-th frame).
`PSO_FPS=n` overrides the game's frame limiter, but the game logic runs one step per frame, so anything
other than 30 changes game speed; it is a test switch, not a 60 fps mode.
`files/log_prev.txt` keeps the previous run's log.

## Frame rate

The game itself ticks at 30 Hz. The port shows 60 frames per second by recording each tick's draws
and drawing an extra frame between two ticks, with the camera and every object's position, rotation
and moving vertices blended halfway. Camera cuts and objects that jump are not blended. This adds
about half a tick (17 ms) of delay. `PSO_INTERP` sets the frames shown per tick (default 2, 1 = off).

## Settings overlay

A small gear button floats over the game (drag it anywhere); tapping it, or holding Select and
pressing Start on the controller, opens the settings panel. The panel works by touch or with the
d-pad and A; Back or a tap outside closes it. Changes apply at once and are saved on the device:

- Camera: turn speed, tilt speed, invert left/right and up/down, the game's auto camera.
- Frame rate: 30, 60 (default) or 120 (switches the display to 120 Hz).
- Texture filtering: off or 2x-16x anisotropic.
- Widescreen HUD (default on): windows in the left or right part of the game's centred 4:3 area (the
  status panel with HP/TP, level and name, the lobby's info box, side menus) move out to that screen
  edge. Each frame, overlapping 2D draws are grouped into windows and a window moves as one, so menus
  are never split or cut off; windows across the middle stay centred.
- The floating button can be hidden; Select + Start still opens the panel.

A setting never changed in the panel keeps its default or its environment variable from env.txt.
