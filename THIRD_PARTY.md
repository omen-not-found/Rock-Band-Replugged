# Third-party components

Everything here keeps its own licence. The port's own code is MIT ([LICENSE](LICENSE)).

## In this repository

| Component | Licence | Where |
| --- | --- | --- |
| [Poppins](https://github.com/itfoundry/Poppins) | SIL Open Font License 1.1 | `Unplugged/assets/fonts`, with `OFL-Poppins.txt` |
| [New Rocker](https://fonts.google.com/specimen/New+Rocker) by Pablo Impallari, Brenda Gallo and Rodrigo Fuenzalida | SIL Open Font License 1.1 | `Unplugged/assets/fonts`, with `OFL-NewRocker.txt` |

## In the program

| Component | Licence |
| --- | --- |
| [PortableKit](https://github.com/TeamGDB/PortableKit), with changes for this game | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT |
| [SDL3](https://www.libsdl.org/) | zlib |
| [stb](https://github.com/nothings/stb) | MIT or public domain |
| [tiny-AES-c](https://github.com/kokke/tiny-AES-c) | public domain |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [FFmpeg](https://ffmpeg.org/) (separate, replaceable DLLs on Windows) | LGPL 3 or later |

PortableKit's `docs/SOURCE_PROVENANCE.md` has the versions and where each comes from.

## With the recompiler

The compiler it uses on your computer is a part of [llvm-mingw](https://github.com/mstorsjo/llvm-mingw): LLVM and Clang (Apache 2.0 with LLVM exceptions) and the mingw-w64 runtime (its own permissive licences), with their licence files in `toolchain`.

## Making songs

`song-tools`, beside the recompiler and in the PC games it makes (`Unplugged/tools/make_song_tools.py` puts it together; each part keeps its licence file):

| Component | Licence |
| --- | --- |
| [Pocket Encore](https://github.com/omar-guuu/pocket-encore) by omar-guuu, with small changes | MIT |
| [Node.js](https://nodejs.org/) | MIT, and its parts' own |
| [Python](https://www.python.org/) 3.12 | PSF |
| [Demucs](https://github.com/adefossez/demucs) | MIT |
| [PyTorch](https://pytorch.org/) (CPU), NumPy, SymPy, NetworkX, soundfile with libsndfile, and the other packages in `python/Lib/site-packages` | BSD, MIT, Apache 2.0, MPL 2.0 and LGPL (libsndfile, LAME), each in its `dist-info` folder |
| [atracdenc](https://github.com/dcherednik/atracdenc), changed to build with MSVC; its source is in `encoders/atracdenc-source` | LGPL 2.1 or later |

Demucs' trained model (`htdemucs_6s`) is published by its author without a licence of its own. A release made with `MODEL=0` leaves it out, and Demucs then downloads it (55 MB) the first time a song is made.

## Building for Android

The recompiler's `kits/android` holds the headers and libraries of the [Android NDK](https://developer.android.com/ndk)'s system (Apache 2.0, BSD and similar), LLVM's C++ runtime (Apache 2.0 with LLVM exceptions), SDL3 (zlib) and FFmpeg (LGPL 2.1 or later, as separate libraries). Their notices are in `kits/android/licenses` and, for a finished app, in its `assets/licenses`.

## Building for Switch

The recompiler's `kits/switch` is built with [devkitPro](https://devkitpro.org/)'s devkitA64 (GCC and binutils, GPL 3 with the GCC runtime exception), libnx (ISC) and deko3d (zlib). devkitPro's FFmpeg is configured with GPL parts, so a finished `.nro` as a whole is under the GPL 2 or later: whoever shares one, or the tools to link one, must also give its source and FFmpeg's. The licences and the list of sources are in `kits/switch/licenses`.

## Used to make the texture pack

[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) (BSD-3-Clause). The television of the credits screen starts from a photograph from [Pexels](https://www.pexels.com/license/).
