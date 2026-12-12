#!/bin/sh
# Push a built test binary to the phone and run it in /data/local/tmp/psobb.
# usage: ./phone.sh build/<binary> [args...]
export MSYS_NO_PATHCONV=1
B=$(basename "$1"); shift
adb push "build/$B" /data/local/tmp/psobb/ >/dev/null && adb shell "cd /data/local/tmp/psobb && chmod 755 $B && ./$B $*; echo exit=\$?"
