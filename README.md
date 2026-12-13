<p align="center"><img src="android/res/mipmap-xxxhdpi/ic_launcher.png" width="128" alt=""></p>

# Phantasy Star Online Blue Burst for Android

A native Android port of the PC version of **Phantasy Star Online Blue Burst**, made from **your own copy** of the
game. It isn't an emulator: the game's x86 code is statically recompiled to C ahead of time and built for ARM64, and
this project rewrites the parts of Windows it talks to (files, threads, the registry, input, audio, sockets, and
Direct3D 8 on top of OpenGL ES 3). It runs on its own, with its own server inside the app: no PC, no cable, no
internet needed.

> **Free, unofficial fan project.** Not affiliated with, endorsed or sponsored by SEGA, Sonic Team or Ephinea. All
> trademarks belong to their owners. This repository has **no game code and no game assets**: you must provide your
> own copy of the game, and the recompiled code is generated on your machine from it.

**Servers:** the app runs [newserv](https://github.com/fuzziqersoftware/newserv) on the device, or connects to a
newserv you run on a PC. It is not meant for Ephinea's or any other public server, and it does nothing to get around
their anti-cheat.

## Features

**Runs natively, fully offline**
- The whole game (about 25,500 functions, 1.36 million x86 instructions, including x87, SSE, MMX and 3DNow! code and
  Windows structured exception handling) recompiled to C and built for ARM64.
- A built-in server: the app starts newserv in the background and stops it with the game. Characters, bank, guild
  cards and teams are saved on the device. Login, the lobby, Pioneer 2, parties and missions work.
- English text throughout, from Ephinea's own data: the port adds the three script commands Ephinea's NPC scripts
  use (normally provided by its DLL), so its English town scripts run as they are.
- Or play on a newserv on your PC, over USB or Wi-Fi.

**Graphics**
- Renders at the screen's native resolution (1920x1080 on a 16:9 device), not 640x480.
- Widescreen: 3D fills 16:9 (Hor+), 2D menus keep their 4:3 proportions, and full-screen layers stretch to the
  edges.
- **60 or 120 fps** on a 30 Hz game. Extra frames are drawn between the game's ticks, blending the camera and every
  object's position, rotation and animated vertices; 120 switches the display to 120 Hz. Text keeps the game's own
  30 updates per second, so it never smears while it appears or changes.
- **Widescreen HUD:** the status panel and other side windows move out to the screen's edges instead of sitting at
  the edges of the 4:3 area. Whole menus move together, so nothing is cut off, and a speech bubble or screen flash
  passing over the status panel does not pull it back.
- Anisotropic texture filtering up to 16x.
- Direct3D 8 implemented on OpenGL ES 3, with persistently mapped streaming buffers that keep crowded areas smooth.

**Controls**
- Controllers work as a DirectInput gamepad, so movement is analog and the game's own pad settings apply.
- **Analog camera** on the right stick: turn left and right, and tilt over or under your character, holding the angle
  you chose. It stops the moment you let go. This is the port's take on Ephinea's "Analog Camera Control". The game's
  auto camera can be switched back on.
- Touch works as the mouse. The soft keyboard opens by itself for text fields; a two-finger tap toggles it.
  Hardware keyboards work too.
- Key and button mapping can be changed (`files/game/keymap.txt`).

**Settings overlay**
- A floating gear button (drag it anywhere), or Select + Start on the controller, opens the settings panel over the
  game. It works by touch or with the d-pad.
- Settings: camera turn and tilt speed, inverting each axis, auto camera, frame rate (30/60/120), texture filtering,
  and the widescreen HUD. They apply at once and are saved.

**Convenience**
- The login is remembered, like the Ephinea launcher's option.
- Whenever the game reaches for Windows, it finds this project's version: files, the registry (kept in
  `files/game/registry.txt`), threads, sockets, DirectSound (played with AAudio) and GDI text (drawn with Android's
  font engine).

**Still to come:** render scaling and anti-aliasing options, touch controls for the title menu, and the
"! DLL ERROR !" label on the title screen.

## What you need

- **Your own PSO Blue Burst PC install from Ephinea.** You need its `PsoBB.exe` and its `data` folder. The build
  checks that your `PsoBB.exe` is the version this project was made for (sha256
  `f4d4bd463c07fec2542452735deb5237641634100d9223d2d0f0ae4000315cc0`).
- An **arm64 Android device**, Android 11 or newer. Tested on an AYN Odin 2 Portal (Snapdragon 8 Gen 2).
- **To build**, on Windows with Git Bash:
  - Python 3 with `pip install pefile pypcode`.
  - The Android SDK (build-tools 36, platform 37) and NDK 27.2.12479018, as Android Studio installs them. Android
    Studio's bundled Java is used for the Java part (or set `JAVA_HOME`).
  - For the built-in server only: git, CMake and Ninja (`pip install cmake ninja`).

**Ghidra is not needed.** The analysis of the exe that Ghidra did (where every function starts and ends, the targets
of switch tables) ships with this repository as a profile, `recomp/profile/psobb.profile.gz`. It holds addresses
only, no code. The code is decoded from your exe with SLEIGH (via [pypcode](https://github.com/angr/pypcode)), the
same decoder Ghidra uses, and the generated C is identical to what the Ghidra route produces.

## Building

```sh
git clone https://github.com/stiben7/Phantasy-Star-Online-Portable-Blue-Burst-Android-Recomp
cd Phantasy-Star-Online-Portable-Blue-Burst-Android-Recomp
./make_apk.sh "C:/Games/EphineaPSO/PsoBB.exe"
```

`make_apk.sh` does everything, in four steps:

1. **Clean exe.** It restores the game's original entry point and points its servers at `localhost`
   (`analysis/tools/make_clean.py`), writing `build/PsoBB_clean.exe`.
2. **P-code.** It decodes your exe using the profile (`recomp/export_pcode.py`) into `build/all.pcode.gz`.
3. **C code.** `recomp/gen.py` writes it to `gen/all`.
4. **APK.** It builds the built-in server the first time (`android/newserv/build.sh`, which downloads newserv and its
   libraries into `third_party/`), then builds the app (`build_apk.sh`) into `build/psobb.apk`.

Add `--no-server` to leave the server out; the app then needs a newserv on a PC. Set `ANDROID_SDK` if the SDK isn't
in `%LOCALAPPDATA%/Android/Sdk`. Rebuilds only recompile what changed.

**Your server's data:** by default the built-in server starts fresh: log in with any user name and password, and the
account is created. To bring characters over from a newserv you already play on, point `NEWSERV_SYSTEM` at its
`system` folder when building (`NEWSERV_SYSTEM=path/to/newserv/system ./make_apk.sh ...`). Its players, licenses and
teams come along with the first install. Either way, the server's settings are adjusted for the phone automatically.

## Installing

With the device connected over USB (USB debugging on):

```sh
adb install -r build/psobb.apk
adb shell mkdir -p /sdcard/Android/data/com.psobb.port/files
adb push "C:/Games/EphineaPSO" /sdcard/Android/data/com.psobb.port/files/game
adb push build/PsoBB_clean.exe /sdcard/Android/data/com.psobb.port/files/game/PsoBB.exe
```

That copies your game folder (about 1.4 GB) and replaces its `PsoBB.exe` with the clean one. Then start
**PSO Blue Burst** from the launcher. On the first start the app unpacks the server, which takes a second or two.

Updating later only needs `adb install -r build/psobb.apk`: your game folder and saves stay. Don't push files the
game writes itself, such as `registry.txt`, into `files/game`: the app can't rewrite files that adb put there. To
reset one, delete it (`adb shell rm ...`) and let the game recreate it.

## Playing

- **Controller:** the left stick moves, the right stick turns and tilts the camera. The face buttons, shoulders and
  d-pad work as on a PC pad, with the game's own button settings. Select + Start opens the settings.
- **Touch:** tap where you would click. Two fingers toggle the keyboard.
- **Logs:** the server's is `files/newserv.log` and the game's is `files/log.txt`, both in
  `/sdcard/Android/data/com.psobb.port/` on the device.

Every control, setting and environment switch is described in [android/README.md](android/README.md).

## How it works

| Part | Where |
| --- | --- |
| Clean exe: entry point and server addresses | `analysis/tools/make_clean.py` |
| Profile and Ghidra-free p-code export | `recomp/profile/`, `recomp/export_pcode.py`, `recomp/make_profile.py` |
| Recompiler: p-code to C | `recomp/gen.py` |
| Windows, Direct3D 8, DirectInput, DirectSound, Winsock | `runtime/` |
| Android activity, input, text, settings overlay, server launcher | `platform/`, `android/java/` |
| Built-in server build and packaging | `android/newserv/`, `android/stage_newserv.py` |

**Making a profile** (only needed if Ephinea releases a new `PsoBB.exe`): import the clean exe into a Ghidra 12
project at `analysis/ghidra`, and export its p-code with `analysis/scripts/ExportPcode.java` (arguments
`@recomp/extras.txt @recomp/branch_extras.txt`) to `analysis/out/all.pcode.gz`. Then run
`python recomp/make_profile.py build/PsoBB_clean.exe analysis/out/all.pcode.gz recomp/profile/psobb.profile.gz`.
`recomp/extras.txt` lists code that Ghidra's analysis misses (made with `analysis/tools/find_code_ptrs.py` and
`seh_scan.py`). The runtime's hard-coded game addresses (in `runtime/game.c` and the camera and HUD code) would need
checking against a new exe too.

## Credits

Built with the help of an AI assistant, primarily Claude. Thanks to the authors of
[newserv](https://github.com/fuzziqersoftware/newserv), [Ghidra](https://github.com/NationalSecurityAgency/ghidra)
and [pypcode](https://github.com/angr/pypcode), and to the Ephinea team for keeping PSO Blue Burst alive.
