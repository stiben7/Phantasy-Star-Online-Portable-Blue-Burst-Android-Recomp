#!/bin/sh
# Cross-compile the generated code + runtime for Android arm64.
# usage: ./build.sh <gen dir> <output binary> <main .c> [-O level]
set -e
GEN=$1; OUT=$2; MAIN=$3; OPT=${4:--O2}
NDK=${NDK:-${ANDROID_SDK:-$HOME/AppData/Local/Android/Sdk}/ndk/27.2.12479018/toolchains/llvm/prebuilt/windows-x86_64/bin}
CC="$NDK/clang.exe --target=aarch64-linux-android30"
OBJ=build/obj/$(basename "$GEN"); mkdir -p "$OBJ"
CFLAGS="$OPT -Iruntime -I$GEN -w -fwrapv -fno-strict-aliasing"
ls "$GEN"/*.c | xargs -P ${JOBS:-16} -I{} sh -c 'o='"$OBJ"'/$(basename {} .c).o; [ "$o" -nt {} ] || '"$CC $CFLAGS"' -c {} -o $o'
$CC $CFLAGS -o "$OUT" $(ls "$OBJ"/*.o | grep -v "\.pic\.o$") runtime/runtime.c runtime/uops.c runtime/seh.c runtime/win32.c runtime/win32_mem.c runtime/win32_file.c runtime/win32_kernel.c runtime/win32_misc.c runtime/win32_user.c runtime/com.c runtime/d3d8.c runtime/d3d8_gl.c runtime/dinput.c runtime/winsock.c runtime/dsound.c runtime/crash.c runtime/game.c -rdynamic "$MAIN" -lm -lEGL -lGLESv3 -laaudio
echo built "$OUT"
