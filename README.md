<p align="center"><img src="android/res/mipmap-xxxhdpi/ic_launcher.png" width="128" alt=""></p>

# Phantasy Star Online Blue Burst for Android

A native Android port of the PC version of **Phantasy Star Online Blue Burst**, made from **your own copy** of the
game. It isn't an emulator: the game's x86 code is statically recompiled to C ahead of time and built for ARM64, and
this project rewrites the parts of Windows it talks to (files, threads, the registry, input, audio, sockets, and
Direct3D 8 on top of OpenGL ES 3).

> **Free, unofficial fan project.** Not affiliated with, endorsed or sponsored by SEGA, Sonic Team or Ephinea. All
> trademarks belong to their owners. This repository has **no game code and no game assets**: you must provide your
> own copy of the game, and the recompiled code is generated on your machine from it.

**Servers:** the app bundles [newserv](https://github.com/fuzziqersoftware/newserv) and runs it on the device, so it
plays on its own, offline; it can also connect to a newserv you run on a PC. It is not meant for Ephinea's or any
other public server, and it does nothing to get around their anti-cheat.

## Status

**Playable** on a local server (tested on an AYN Odin 2 Portal, Snapdragon 8 Gen 2): login, the lobby, Pioneer 2,
parties and missions run.

- Controller support as a DirectInput gamepad, so the game's own pad settings apply.
- Right-stick camera in every direction, and it stops the moment you let go (the port's take on Ephinea's
  "Analog Camera Control").
- Soft keyboard for text fields, touch as the mouse, and the login is remembered.
- Still to come: 60 fps, upscaling and an in-game settings overlay.

## What you need

- Your own PSO Blue Burst PC install (the Ephinea client's `PsoBB.exe` and its `data` folder).
- An arm64 Android device (Android 11 or newer).
- To build: Ghidra 12, Python 3 with `pefile` and `capstone`, and the Android SDK with NDK 27.

## Building

1. Make the clean exe from your copy: `python analysis/tools/make_clean.py <your PsoBB.exe> PsoBB_clean.exe`.
   It restores the original entry point and points the game at `localhost`.
2. Import `PsoBB_clean.exe` into a Ghidra project at `analysis/ghidra` and export its p-code with
   `analysis/scripts/ExportPcode.java` (arguments `@recomp/extras.txt @recomp/branch_extras.txt`) to
   `analysis/out/all.pcode.gz`.
3. Generate the C code: `python recomp/gen.py analysis/out/all.pcode.gz gen/all recomp/seh.txt`.
4. Optional, the bundled server: `./android/newserv/build.sh` fetches newserv and its libraries and builds it for
   Android; `./build_apk.sh` then packs it with newserv's data folder (`NEWSERV_SYSTEM`, default
   `newserv-release/release/system`, from a newserv release, including any saves in it). Without it the APK has no
   server and needs one on a PC.
5. Build the APK: `./build_apk.sh` (set `ANDROID_SDK` if the SDK isn't in the default place) → `build/psobb.apk`.

Installing, adding your game files, reaching the server and the controls are covered in
[android/README.md](android/README.md).

## Credits

Built with the help of an AI assistant, primarily Claude. Thanks to the authors of
[newserv](https://github.com/fuzziqersoftware/newserv) and [Ghidra](https://github.com/NationalSecurityAgency/ghidra),
and to the Ephinea team for keeping PSO Blue Burst alive.
