#!/bin/sh
# Your PsoBB.exe in, an Android app out. No Ghidra needed: the analysis comes from
# recomp/profile/psobb.profile.gz and the code is decoded from your exe.
# usage: ./make_apk.sh <Ephinea's PsoBB.exe> [--no-server]
#   build/PsoBB_clean.exe   the exe for the phone's game folder (rename it PsoBB.exe there)
#   build/psobb.apk         the app
set -e
cd "$(dirname "$0")"
EXE=$1
if [ ! -f "$EXE" ]; then
    echo "usage: ./make_apk.sh <path to Ephinea's PsoBB.exe> [--no-server]"; exit 1
fi
mkdir -p build
echo "== 1/4 clean exe (entry point restored, servers pointed at localhost)"
python analysis/tools/make_clean.py "$EXE" build/PsoBB_clean.exe
echo "== 2/4 p-code (from the profile; checks your exe is the version it was made for)"
python recomp/export_pcode.py build/PsoBB_clean.exe recomp/profile/psobb.profile.gz build/all.pcode.gz
echo "== 3/4 C code"
python recomp/gen.py build/all.pcode.gz gen/all recomp/seh.txt
if [ "$2" != "--no-server" ] && [ ! -f third_party/build-newserv/newserv ]; then
    echo "== building the bundled server (newserv)"
    ./android/newserv/build.sh
fi
echo "== 4/4 APK"
./build_apk.sh gen/all
echo
echo "Done: build/psobb.apk. Next: install it and copy your game folder to the device"
echo "(with build/PsoBB_clean.exe as its PsoBB.exe): see README.md, Installing."
