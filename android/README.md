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
