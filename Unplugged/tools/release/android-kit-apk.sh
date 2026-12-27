set -e; : "${ROOT:?the folder that holds PortableKit and Unplugged, deps/ and thirdparty/ (docs/BUILDING.md)}"; ROOTW="$(cygpath -m "$ROOT")"; cd "$ROOT"
# The Android build tools under their Unix names, and Java.
export JAVA_HOME="$(ls -d $ROOT/deps/jdk/jdk*)"; J="$(cygpath -m "$JAVA_HOME")"
export PATH="$ROOT/deps/dl_android/hostcc:/usr/bin:$JAVA_HOME/bin:$PATH:/c/devkitPro/msys2/usr/bin"
export ANDROID_HOME=$ROOTW/deps/android ANDROID_NDK=$ROOTW/deps/android/ndk/29.0.14206865
B=deps/android/build-tools/35.0.0
[ -f $B/d8 ] || printf '#!/bin/sh\nexec java -cp "%s/lib/d8.jar" com.android.tools.r8.D8 "$@"\n' "$ROOTW/$B" > $B/d8
[ -f $B/apksigner ] || printf '#!/bin/sh\nexec java -jar "%s/lib/apksigner.jar" "$@"\n' "$ROOTW/$B" > $B/apksigner
# The app without its game, for the recompiler's Android kit: android-kit-apk.sh (after android-kit-build.sh)
# Leaves android-kit-build/apk/unsigned.apk.
R=$ROOT/android-kit-build/bundled; mkdir -p $R/fonts $R/ui
cp Unplugged/assets/android/environment.txt $R/; cp Unplugged/assets/ui/menu_{header,panel}.png $R/ui/
cp Unplugged/assets/fonts/{Poppins-SemiBold,NewRocker-Regular}.ttf Unplugged/assets/fonts/OFL* $R/fonts/
APP_ID=omen.replugged GAME_RES=$ROOTW/Unplugged/assets/android/res GAME_REPO=$ROOTW BUNDLED=$R NOTICES=$ROOTW/THIRD_PARTY.md \
VERSION_NAME=1.0.0 VERSION_CODE="${VERSION_CODE:-7}" \
bash PortableKit/packaging/android/build_apk.sh $ROOTW/android-kit-build $ROOTW/deps/dl_android/sdl/SDL3-3.4.16 $ROOTW/deps/sdl3-android/lib/libSDL3.so $ROOTW/android-kit-build/no_game.apk
