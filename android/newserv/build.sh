#!/bin/sh
# Build newserv (the bundled server) for Android arm64 -> third_party/build-newserv/newserv.
# build_apk.sh then packs it into the APK with its data (android/stage_newserv.py).
#
# Sources, at the versions this was tested with (cloned when missing):
#   newserv        https://github.com/fuzziqersoftware/newserv       -> ./newserv
#   phosg          https://github.com/fuzziqersoftware/phosg         -> third_party/phosg
#   resource_dasm  https://github.com/fuzziqersoftware/resource_dasm -> third_party/resource_dasm
#   asio           https://github.com/chriskohlhoff/asio             -> third_party/asio (headers only)
# Android fixes (newserv-android.patch, resource_dasm-android.patch): explicit `template` keywords
# the NDK's clang requires, and a constant renamed that clashes with Android's PAGE_SIZE macro.
# Android's libc iconv lacks ISO-8859-1 and Shift-JIS, so iconv_shim.c replaces it.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
SDK=${ANDROID_SDK:-$HOME/AppData/Local/Android/Sdk}
NDKROOT=$SDK/ndk/27.2.12479018
BIN=$NDKROOT/toolchains/llvm/prebuilt/windows-x86_64/bin
TP=$ROOT/third_party
mkdir -p "$TP"
fetch() {   # fetch <dir> <url> <commit>
    [ -d "$1/.git" ] || git clone -q "$2" "$1"
    git -C "$1" cat-file -e "$3^{commit}" 2>/dev/null || git -C "$1" fetch -q origin
    git -C "$1" checkout -q "$3"
}
fetch newserv https://github.com/fuzziqersoftware/newserv.git 83bb8994f98d2c4b894dac7e59738441f58334f0
fetch "$TP/phosg" https://github.com/fuzziqersoftware/phosg.git dd7d59e7b81df5ef156691d7cf18f79f77e3bc6c
fetch "$TP/resource_dasm" https://github.com/fuzziqersoftware/resource_dasm.git 5883ac957c1571d3ee05d1be05ee7caebce9f3d6
fetch "$TP/asio" https://github.com/chriskohlhoff/asio.git 18358e8d8161f7f998f8c495b1c32976f035bc81
apply() { git -C "$1" apply --check "$2" 2>/dev/null && git -C "$1" apply "$2" || echo "($2 already applied)"; }
apply newserv "$ROOT/android/newserv/newserv-android.patch"
apply "$TP/resource_dasm" "$ROOT/android/newserv/resource_dasm-android.patch"

w() { cygpath -m "$1" 2>/dev/null || echo "$1"; }   # Windows-style path for the Windows-hosted compiler
P=$(w "$TP/android-prefix"); S=$(w "$TP/shim")
mkdir -p "$TP/shim"
"$BIN/llvm-ar.exe" rcs "$TP/shim/libpthread.a"   # pthread and rt are part of Android's libc
"$BIN/llvm-ar.exe" rcs "$TP/shim/librt.a"
python android/newserv/gen_sjis.py "$TP/shim/sjis_table.h"
"$BIN/clang.exe" --target=aarch64-linux-android30 -O2 -fPIC -Wall -I"$TP/shim" -c android/newserv/iconv_shim.c -o "$TP/shim/iconv_shim.o"

COMMON="-G Ninja -DCMAKE_TOOLCHAIN_FILE=$(w "$NDKROOT/build/cmake/android.toolchain.cmake") -DANDROID_ABI=arm64-v8a
  -DANDROID_PLATFORM=android-30 -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$P -DCMAKE_PREFIX_PATH=$P
  -DCMAKE_FIND_ROOT_PATH=$P -DCMAKE_EXE_LINKER_FLAGS=-L$S"
cmake -S "$TP/phosg" -B "$TP/build-phosg" $COMMON -DCMAKE_CXX_FLAGS="-Wno-error -Wno-invalid-constexpr"
cmake --build "$TP/build-phosg" -j16 && cmake --install "$TP/build-phosg"
cmake -S "$TP/resource_dasm" -B "$TP/build-rd" $COMMON -DCMAKE_CXX_FLAGS="-Wno-error -Wno-invalid-constexpr"
echo "(errors from smssynth below are expected: it's an audio tool newserv doesn't need, and the NDK can't build it)"
cmake --build "$TP/build-rd" -j16 -- -k 0 || true
[ -f "$TP/build-rd/libresource_file.a" ]
[ -f "$TP/build-rd/smssynth" ] || : > "$TP/build-rd/smssynth"
cmake --install "$TP/build-rd"
(cd newserv/src && sh Revision-generate.sh "$(pwd)/Revision.cc")
cmake -S newserv -B "$TP/build-newserv" $COMMON -DASIO_INCLUDE_DIR="$(w "$TP/asio/include")" \
  -DCMAKE_CXX_FLAGS="-Wno-invalid-constexpr -UANDROID -I$P/include" \
  -DCMAKE_EXE_LINKER_FLAGS="-L$S $(w "$TP/shim/iconv_shim.o")"
cmake --build "$TP/build-newserv" -j16
echo built "$TP/build-newserv/newserv"
