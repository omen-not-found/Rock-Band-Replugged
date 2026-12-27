set -e; : "${ROOT:?the folder that holds PortableKit and Unplugged, deps/ and thirdparty/ (docs/BUILDING.md)}"; ROOTW="$(cygpath -m "$ROOT")"; cd "$ROOT"
# Builds the port for Android without game code or keys, for the recompiler's Android kit (make_android_kit.py).
export PATH="$ROOT/deps/dl_android/hostcc:/c/VulkanSDK/1.4.363.0/Bin:/c/Program Files/CMake/bin:$PATH:/c/devkitPro/msys2/usr/bin"
export TMP="$(cygpath -m "$LOCALAPPDATA/Temp")" TEMP="$(cygpath -m "$LOCALAPPDATA/Temp")"
export PATH="/c/Program Files/CMake/bin:$ROOT/deps/dl_android/hostcc:/c/devkitPro/msys2/usr/bin:$PATH"  # one MSYS2 throughout: TMP is lost between two, and clang needs it
export MAKEFLAGS=" -- TMP=$TMP TEMP=$TEMP"
NDK=$ROOTW/deps/android/ndk/29.0.14206865
A="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29"
if [ ! -f deps/sdl3-android/lib/libSDL3.so ]; then
cmake -S deps/dl_android/sdl/SDL3-3.4.16 -B deps/dl_android/sdl-build $A -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DCMAKE_INSTALL_PREFIX=$ROOTW/deps/sdl3-android && cmake --build deps/dl_android/sdl-build -j 4 && cmake --install deps/dl_android/sdl-build || exit 1
fi
cmake -S Unplugged -B android-kit-build $A -DPORTABLEKIT_ANDROID_APP=ON -DPORTABLEKIT_RENDERER=ON -DPSPRECOMP_BUILD_TESTS=OFF -DPORTABLEKIT_RELEASE=ON -DPORTABLEKIT_NO_KEYS=ON \
 -DPORTABLEKIT_GENERATED_DIR=$ROOTW/switch-kit-empty -DSDL3_DIR=$ROOTW/deps/sdl3-android/lib/cmake/SDL3 -DCMAKE_FIND_ROOT_PATH=$ROOTW/deps/sdl3-android -DPSPRECOMP_GENERATED_JOBS=4 || exit 2
cmake --build android-kit-build "$@"
