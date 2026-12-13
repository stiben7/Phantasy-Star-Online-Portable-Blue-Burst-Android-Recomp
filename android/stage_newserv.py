#!/usr/bin/env python3
"""Stage the bundled newserv for the APK (build_apk.sh runs this).

  build/newserv/lib/arm64-v8a/libnewserv.so   the server, an Android executable named like a library
                                              so the installer unpacks it where apps may run programs
  build/newserv/assets/newserv/system/...     its data: config, maps, quests, tables, and the saves
                                              (players, licenses, teams) from the PC server
  build/newserv/assets/newserv/files.txt      every staged data file, for the app to unpack
  build/newserv/assets/newserv/patch-bb.txt   game files the patch server indexes: on the phone these
                                              are links to the game's own files, not copies

Inputs: NEWSERV_BIN (default third_party/build-newserv/newserv, built for Android by
android/newserv/build.sh) and NEWSERV_SYSTEM, newserv's data folder: by default a newserv release you
already play on (newserv-release/release/system, whose saves then come along), else the newserv
source's own (newserv/system, a fresh server). Its config is set up for the phone either way
(phone_config below). The game files the patch server indexes are listed from that folder's
patch-bb/data, or from android/newserv/patch-bb.txt when it holds none.
Nothing is staged (and the APK has no server) if the server or data folder is missing.
"""
import os, re, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get('NEWSERV_BIN', os.path.join(ROOT, 'third_party/build-newserv/newserv'))
SYSTEM = os.environ.get('NEWSERV_SYSTEM') or next(
    (d for d in (os.path.join(ROOT, 'newserv-release/release/system'), os.path.join(ROOT, 'newserv/system'))
     if os.path.isdir(d)), '')
OUT = os.path.join(ROOT, 'build/newserv')
STRIP = sys.argv[1] if len(sys.argv) > 1 else None   # llvm-strip

# not needed on the phone: other consoles' data, logs, and the BB patch folder (linked instead)
SKIP = {'patch-bb', 'gba', 'dol', 'event-logs', 'config.json.orig', 'config.json', 'config.example.json'}
# (patch-pc is tiny and newserv expects it)

def phone_config(text):
    """newserv's settings for running on the phone next to the game: everything on the loopback
    address, no DNS or emulator-network listeners, and the ports the patched client uses."""
    sub = lambda pat, val: re.sub(pat, val, text, count=1)
    text = sub(r'("LocalAddress":\s*)"[^"]*"', r'\1"127.0.0.1"')
    text = sub(r'("ExternalAddress":\s*)"[^"]*"', r'\1"127.0.0.1"')
    text = sub(r'("DNSServerPort":\s*)\d+', r'\g<1>0')
    for k in ('IPStackListen', 'PPPStackListen', 'PPPRawListen'):
        text = sub(r'("%s":\s*)\[[^\]]*\]' % k, r'\1[]')
    if '"bb-patch3"' not in text:
        text = sub(r'(\n(\s*)"bb-data2":[^\n]*\n)', r'\1\2"bb-data3":    [14000, "bb",    "game_server"],\n'
                   r'\2"bb-patch3":   [13000, "patch", "patch_server_bb"],\n')
    return text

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
    conf = os.path.join(SYSTEM, 'config.json')
    if not os.path.isfile(conf): conf = os.path.join(SYSTEM, 'config.example.json')
    with open(conf, encoding='utf-8') as f: text = phone_config(f.read())
    for k in ('"LocalAddress": "127.0.0.1"', '"bb-patch3"', '"DNSServerPort": 0'):
        assert k in text, 'stage_newserv: could not set up the config: ' + k
    os.makedirs(dst, exist_ok=True)
    with open(os.path.join(dst, 'config.json'), 'w', encoding='utf-8', newline='\n') as f: f.write(text)
    files.append('config.json')
    with open(os.path.join(OUT, 'assets/newserv/files.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(files) + '\n')
    patch = []
    pdata = os.path.join(SYSTEM, 'patch-bb/data')
    for d, _, names in os.walk(pdata):
        for n in sorted(names):
            if not n.startswith('.') and not n.startswith('newserv-test'):
                patch.append(os.path.relpath(os.path.join(d, n), pdata).replace('\\', '/'))
    if not patch:   # a fresh newserv: the game files its patch server should index, by name
        with open(os.path.join(ROOT, 'android/newserv/patch-bb.txt')) as f:
            patch = [l.strip() for l in f if l.strip()]
    with open(os.path.join(OUT, 'assets/newserv/patch-bb.txt'), 'w', newline='\n') as f:
        f.write('\n'.join(patch) + '\n')
    print(f'stage_newserv: {len(files)} data files, {len(patch)} patch links')

main()
