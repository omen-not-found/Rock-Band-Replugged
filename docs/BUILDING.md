# Building

You only need this to change the program: the release has everything in it already. All the code is in this repository:

```
PortableKit/     the recompiler and the runtime, with this port's changes
Unplugged/       the port itself
```

Run what follows from the folder that holds both.

## The recompiler (Windows)

The program a player uses to make the game from their own disc. It needs [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), CMake, Ninja, and SDL3's mingw development files. No game file is needed to build it.

```powershell
$u = "Unplugged/host"
$sources = "my_songs","music_video","menu_pointer","hidden_marks","touch_lanes","tall_screen","font_metrics" |
    ForEach-Object { (Resolve-Path "$u/$_.cpp").Path -replace '\\','/' }
$sources += (Resolve-Path "Unplugged/assets/unplugged.rc").Path -replace '\\','/'
cmake -S PortableKit/apps/portablekit -B builder-out -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang "-DSDL3_DIR=<SDL3 mingw>/cmake" `
  "-DPORTABLEKIT_APP_PROFILES=$((Resolve-Path "$u/unplugged_profile.cpp").Path -replace '\\','/')" `
  "-DPORTABLEKIT_APP_SOURCES=$($sources -join ';')" `
  -DPORTABLEKIT_APP_EDITION=unplugged_profile -DPORTABLEKIT_APP_OUTPUT_NAME=Rockband_Replugged_Recompiler
cmake --build builder-out
```

Then copy `Unplugged/assets/fonts` to `builder-out/bin/fonts` and `Unplugged/assets/ui` to `builder-out/bin/ui`. PortableKit's `docs/DESKTOP_APP.md` says what else the program expects beside it, and has the command line.

The HD texture pack comes with the release, not in the repository (GitHub takes no file over 100 MB there). Without `Rockband_Replugged_HD.pack` beside it, the recompiler makes the game with its own textures.

## Building for Switch and Android with it

The recompiler offers a device when it finds a kit for it in `kits/<device>` beside the program. Each is made once from a build of this repository without any game code or keys (an empty folder as `PORTABLEKIT_GENERATED_DIR`, `PORTABLEKIT_NO_KEYS=ON`, `PORTABLEKIT_RELEASE=ON`):

- **Switch**: devkitPro with devkitA64, libnx, deko3d and FFmpeg, then `PortableKit/tools/make_switch_kit.py`.
- **Android**: the NDK, `PortableKit/packaging/android/build_apk.sh` for the app without its game, then `PortableKit/tools/make_android_kit.py`.

`Unplugged/tools/release` has the scripts the release is made with: `switch-kit-build.sh`, `android-kit-build.sh` and `android-kit-apk.sh` make those builds, and `make_release.sh` puts the recompiler, its compiler, the kits and the song tools in one folder. They run in Git Bash (the Switch one in devkitPro's shell) with `ROOT` set to this repository's folder, without spaces in its path, and expect the tools in `deps/` and `thirdparty/`; read them before running them, as versions are written in them.

The two kit scripts say what they need in their first lines; PortableKit's `docs/DESKTOP_APP.md` ("Kits") describes the result.

## The port directly

`Unplugged/CMakeLists.txt` builds the game itself, once PortableKit's tools have generated its code from your decrypted executable: see PortableKit's `docs/BUILDING.md` and `docs/BRINGING_UP_A_GAME.md`. The generated code is the game's, so it is never committed or shared.
