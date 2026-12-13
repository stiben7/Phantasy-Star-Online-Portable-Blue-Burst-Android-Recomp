#!/usr/bin/env python3
"""Stage the bundled newserv for the APK (build_apk.sh runs this).

  build/newserv/lib/arm64-v8a/libnewserv.so   the server, an Android executable named like a library
                                              so the installer unpacks it where apps may run programs
  build/newserv/assets/newserv/system/...     its data: config, maps, quests, tables, and the saves
                                              (players, licenses, teams) from the PC server
  build/newserv/assets/newserv/files.txt      every staged data file, for the app to unpack
  build/newserv/assets/newserv/patch-bb.txt   game files the patch server indexes: on the phone these
                                              are links to the game's own files, not copies

Inputs: NEWSERV_BIN (default third_party/build-newserv/newserv, built for Android) and
NEWSERV_SYSTEM (default newserv-release/release/system, the PC server's data folder).
Nothing is staged (and the APK has no server) if either is missing.
"""
import os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get('NEWSERV_BIN', os.path.join(ROOT, 'third_party/build-newserv/newserv'))
SYSTEM = os.environ.get('NEWSERV_SYSTEM', os.path.join(ROOT, 'newserv-release/release/system'))
OUT = os.path.join(ROOT, 'build/newserv')
STRIP = sys.argv[1] if len(sys.argv) > 1 else None   # llvm-strip

# not needed on the phone: other consoles' data, logs, and the BB patch folder (linked instead)
SKIP = {'patch-bb', 'gba', 'dol', 'event-logs', 'config.json.orig'}   # patch-pc is tiny and newserv expects it

def main():
    shutil.rmtree(OUT, ignore_errors=True)
    if not (os.path.isfile(BIN) and os.path.isdir(SYSTEM)):
        print('stage_newserv: no Android newserv build or data folder: APK without a server')
        return
    lib = os.path.join(OUT, 'lib/arm64-v8a'); os.makedirs(lib)
    if STRIP: subprocess.check_call([STRIP, '-o', os.path.join(lib, 'libnewserv.so'), BIN])
    else: shutil.copy(BIN, os.path.join(lib, 'libnewserv.so'))
    dst = os.path.join(OUT, 'assets/newserv/system')
    files = []
    for top in sorted(os.listdir(SYSTEM)):
        if top in SKIP or top.startswith('.'): continue
        src = os.path.join(SYSTEM, top)
        if os.path.isfile(src):
            os.makedirs(dst, exist_ok=True); shutil.copy(src, os.path.join(dst, top)); files.append(top); continue
        for d, _, names in os.walk(src):
            for n in sorted(names):
                if n.startswith('.'): continue
                rel = os.path.relpath(os.path.join(d, n), SYSTEM).replace('\\', '/')
                os.makedirs(os.path.dirname(os.path.join(dst, rel)), exist_ok=True)
                shutil.copy(os.path.join(d, n), os.path.join(dst, rel)); files.append(rel)
    with open(os.path.join(OUT, 'assets/newserv/files.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(files) + '\n')
    patch = []
    pdata = os.path.join(SYSTEM, 'patch-bb/data')
    for d, _, names in os.walk(pdata):
        for n in sorted(names):
            if not n.startswith('.'): patch.append(os.path.relpath(os.path.join(d, n), pdata).replace('\\', '/'))
    with open(os.path.join(OUT, 'assets/newserv/patch-bb.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(patch) + '\n')
    print(f'stage_newserv: {len(files)} data files, {len(patch)} patch links')

main()
