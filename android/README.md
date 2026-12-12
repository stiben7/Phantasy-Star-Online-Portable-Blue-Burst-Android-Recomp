# Android app

Build: `./build_apk.sh` (after `recomp/gen.py` has produced `gen/all`) -> `build/psobb.apk`.

Install and add game files (your own PSO BB install, with the patched exe from
`analysis/tools/make_clean.py` renamed to `PsoBB.exe`):

    adb install -r build/psobb.apk
    adb shell mkdir -p /sdcard/Android/data/com.psobb.port/files
    adb push <game folder> /sdcard/Android/data/com.psobb.port/files/game

Log: `adb logcat -s psobb` or `files/log.txt`.

Controls (defaults; override with `files/game/keymap.txt`, lines `<android keycode> <DIK hex> <VK hex>`):
A = Enter, B = Escape, X/Y/R1 = Z/X/C (action palette), L1 = Ctrl, R2 = Shift, L2 = Space,
Start = Enter, Select/Back = Escape, d-pad / left stick = arrow keys, touch = mouse.

## Server

The game connects to `localhost`. Two ways to reach newserv on the PC:

- **USB:** `./android/adb_reverse.sh` tunnels newserv's ports from the phone to the PC (rerun after reconnecting the cable).
- **Wi-Fi:** put the PC's LAN address or host name in `files/game/server.txt`. The game's `localhost` and every
  connection to 127.0.0.1 (newserv's redirects) go there. newserv's `LocalAddress` must then be the PC's LAN address.

## Typing

Left-stick click (L3) or a two-finger tap toggles the soft keyboard. Hardware keyboards work too.

## Debug

`files/game/env.txt`: `KEY=VALUE` lines set environment variables (`INPUT_TRACE=1`, `IMPORT_TRACE=1`, `FILE_TRACE=1`).
`files/log_prev.txt` keeps the previous run's log.
