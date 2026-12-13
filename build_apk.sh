#!/bin/sh
# Build the NativeActivity APK: libpsobb.so (generated code + runtime + platform layer), packaged
# with aapt2, zipaligned for 16 KB pages, signed with the debug keystore.
# usage: ./build_apk.sh [gen dir]   -> build/psobb.apk
set -e
GEN=${1:-gen/all}
SDK=${ANDROID_SDK:-$HOME/AppData/Local/Android/Sdk}
BT=$SDK/build-tools/36.0.0
NDKROOT=$SDK/ndk/27.2.12479018
NDK=$NDKROOT/toolchains/llvm/prebuilt/windows-x86_64/bin
CC="$NDK/clang.exe --target=aarch64-linux-android30"
GLUE=$NDKROOT/sources/android/native_app_glue
OBJ=build/obj/$(basename "$GEN"); mkdir -p "$OBJ" build/apk/lib/arm64-v8a
CFLAGS="-O2 -fPIC -Iruntime -I$GEN -I$GLUE -w -fwrapv -fno-strict-aliasing"
ls "$GEN"/*.c | xargs -P ${JOBS:-16} -I{} sh -c 'o='"$OBJ"'/$(basename {} .c).pic.o; [ "$o" -nt {} ] || '"$CC $CFLAGS"' -c {} -o $o'
$CC $CFLAGS -shared -o build/apk/lib/arm64-v8a/libpsobb.so "$OBJ"/*.pic.o \
  runtime/runtime.c runtime/uops.c runtime/seh.c runtime/win32.c runtime/win32_mem.c runtime/win32_file.c \
  runtime/win32_kernel.c runtime/win32_misc.c runtime/win32_user.c runtime/com.c runtime/d3d8.c runtime/d3d8_gl.c \
  runtime/dinput.c runtime/winsock.c runtime/dsound.c runtime/crash.c runtime/game.c platform/android_main.c platform/android_text.c $GLUE/android_native_app_glue.c \
  -u ANativeActivity_onCreate -Wl,-z,max-page-size=16384 -lm -lEGL -lGLESv3 -landroid -llog -laaudio
"$BT/aapt2.exe" compile --dir android/res -o build/apk/res.zip
"$BT/aapt2.exe" link -o build/apk/base.apk -I "$SDK/platforms/android-37.0/android.jar" \
  --manifest android/AndroidManifest.xml build/apk/res.zip
JBR=${JAVA_HOME:-"C:/Program Files/Android/Android Studio/jbr"}
rm -rf build/apk/classes build/apk/dex; mkdir -p build/apk/classes build/apk/dex
"$JBR/bin/javac.exe" -source 8 -target 8 -nowarn -Xlint:-options -bootclasspath "$SDK/platforms/android-37.0/android.jar" \
  -d build/apk/classes $(find android/java -name '*.java')
JAVA_HOME="$JBR" "$BT/d8.bat" --min-api 30 --lib "$SDK/platforms/android-37.0/android.jar" --output build/apk/dex $(find build/apk/classes -name '*.class')
python android/stage_newserv.py "$NDK/llvm-strip.exe"   # the bundled server (build/newserv), if built
python - <<'PY'
import zipfile, shutil, os
shutil.copy('build/apk/base.apk', 'build/apk/unaligned.apk')
with zipfile.ZipFile('build/apk/unaligned.apk', 'a') as z:
    z.write('build/apk/dex/classes.dex', 'classes.dex')
    z.write('build/apk/lib/arm64-v8a/libpsobb.so', 'lib/arm64-v8a/libpsobb.so', compress_type=zipfile.ZIP_STORED)
    for d, _, names in os.walk('build/newserv'):
        for n in names:
            p = os.path.join(d, n)
            z.write(p, os.path.relpath(p, 'build/newserv').replace(os.sep, '/'), compress_type=zipfile.ZIP_DEFLATED)
PY
"$BT/zipalign.exe" -f -P 16 4 build/apk/unaligned.apk build/apk/aligned.apk
JAVA_HOME=${JAVA_HOME:-"C:/Program Files/Android/Android Studio/jbr"} "$BT/apksigner.bat" sign \
  --ks "$HOME/.android/debug.keystore" --ks-pass pass:android --ks-key-alias androiddebugkey \
  --out build/psobb.apk build/apk/aligned.apk
echo built build/psobb.apk
