# The recompiler as a player gets it: make_release.sh <new folder>. Kits and the locked pack come from builder-out/bin.
set -e; : "${ROOT:?the folder that holds PortableKit, Unplugged, deps/, thirdparty/ and builder-out/ (docs/BUILDING.md)}"; : "${PYTHON312:?a Python 3.12 with mido and miniaudio}"
O="$1"; R=$ROOT; [ -e "$O" ] && { echo "$O exists: name a new folder"; exit 1; }
export PATH="$R/deps/llvm-mingw-20260922-ucrt-x86_64/bin:$PATH"
cmake -DPORTABLEKIT_RELEASE=ON -DPORTABLEKIT_APP_OUTPUT_NAME=Rockband_Replugged_Recompiler $R/builder-out > /dev/null
cmake --build $R/builder-out -j ${JOBS:-10} | tail -1
mkdir -p "$O"/{fonts,ui,toolchain/bin,kits}
B=$R/builder-out/bin; U=$R/Unplugged
cp $B/Rockband_Replugged_Recompiler.exe $B/psp_recomp.exe $B/*.dll $B/*.txt "$O"/; cp -r $B/share "$O"/
L=$R/deps/llvm-mingw-20260922-ucrt-x86_64
cp $L/bin/lib{c++,unwind}.dll "$O"/
cp $U/assets/fonts/* "$O"/fonts/; cp $U/assets/ui/* "$O"/ui/; cp $R/{README.md,LICENSE,THIRD_PARTY.md} "$O"/; mkdir -p "$O/docs"; cp -r $R/docs/{images,BUILDING.md} "$O/docs/"
mkdir -p "$O"/licenses; cp $R/PortableKit/LICENSE "$O"/licenses/PortableKit-LICENSE.txt
cp $R/PortableKit/third_party/imgui/LICENSE.txt "$O"/licenses/DearImGui-LICENSE.txt; cp $R/PortableKit/third_party/xxhash/LICENSE "$O"/licenses/xxHash-LICENSE.txt
cp $R/PortableKit/third_party/tiny_aes/UNLICENSE "$O"/licenses/tiny-AES-c-UNLICENSE.txt; cp $R/deps/dl_android/sdl/SDL3-3.4.16/LICENSE.txt "$O"/licenses/SDL3-LICENSE.txt
cp $R/builder-out/bin/Rockband_Replugged_HD.pack "$O"/
# The compiler: what a 64-bit Windows build and the Android kit run, and nothing else.
T="$O"/toolchain; cp $L/LICENSE.TXT "$T"/
for f in clang.exe clang++.exe clang-23.exe ld.lld.exe libLLVM-23.dll libclang-cpp.dll libc++.dll libunwind.dll libwinpthread-1.dll; do [ -f $L/bin/$f ] && cp $L/bin/$f "$T"/bin/; done
cp $L/bin/*.cfg "$T"/bin/ 2>/dev/null || true
cp -r $L/include $L/x86_64-w64-mingw32 "$T"/; mkdir -p "$T"/share; cp -r $L/share/mingw32 "$T"/share/ 2>/dev/null || true
V=$(ls $L/lib/clang); mkdir -p "$T"/lib/clang/$V/lib/windows; cp -r $L/lib/clang/$V/include "$T"/lib/clang/$V/
find $L/lib/clang/$V/lib -name "*builtins-x86_64*" -exec sh -c 'd="$2/${1#$3/}"; mkdir -p "$(dirname "$d")"; cp "$1" "$d"' _ {} "$T" $L \;
find $L/lib/clang/$V/lib -path "*x86_64*windows-gnu*" -name "*builtins*" -exec sh -c 'd="$2/${1#$3/}"; mkdir -p "$(dirname "$d")"; cp "$1" "$d"' _ {} "$T" $L \;
cp -r $R/builder-out/bin/kits/* "$O"/kits/
# What My Songs makes songs with. MODEL=0 leaves Demucs' model out (no declared licence).
PY="$(cygpath -u "$PYTHON312")"
$PY/python.exe -I $U/tools/make_song_tools.py $R/thirdparty "$(cygpath -m $PY)" $HOME/.cache/huggingface/hub/models--adefossez--HTDemucs-6s "$(cygpath -m "$O")/song-tools"
[ "${MODEL:-1}" = 0 ] && mv "$O/song-tools/model" "$O.model-left-out"
du -sh "$O" "$O"/*
