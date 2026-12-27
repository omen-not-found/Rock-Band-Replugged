# Rock Band Replugged

**An unofficial *Rock Band Unplugged* (PSP) recompiler for PC, Switch and Android. + HD texture pack compatible with PPSSPP.**

*Coded with Claude Opus 5.6.*

Rock Band Replugged turns the PSP game *Rock Band Unplugged* (ULUS-10418) into a native program for the device you choose: the game's own code, recompiled to run directly on it, with a modern renderer, keyboard, controller and touch support, and an optional HD texture pack. It is a fan project, by ØMEN, 2026.

**You bring the game.** There is no disc image, game code, key or music here, and nothing runs without your own copy. Your disc image also decrypts a high-resolution texture pack. You need:

- your own legally obtained copy of the game, as a disc image (`.iso`);
- the game's program from that disc, decrypted: an `EBOOT.BIN` that PPSSPP makes from your disc image ([how](#getting-the-decrypted-ebootbin)), or a keys file you made yourself.

## Before and after

The same moments, at the PSP's own resolution with the original textures (PSP), and at high resolution with the HD texture pack (Replugged):

![A song: the PSP picture on the left half, Rock Band Replugged on the right half](docs/images/compare_song.jpg)

![The main menu, close up: PSP, then Rock Band Replugged](docs/images/compare_menu.jpg)

![The difficulty screen, close up: PSP, then Rock Band Replugged](docs/images/compare_difficulty.jpg)

## What it adds to the PSP game

**Your own songs**

- Add your own music from inside the game, in the Music Store screen (My Songs). Each song is split into its instruments and gets notes for drums, bass, guitar and vocals, on every difficulty.
- **Music videos** work too: the clip plays behind the highway while you play, in place of the band on stage. You can turn this off, or give the video a vignette.
- **Song details are looked up online** (title, artist, album, year and genre, from MusicBrainz), and you can change them.
- **Choose what Quickplay shows**: turn any song on or off, your own or DLC. Nothing is deleted.
- Everything it needs comes with the PC version: nothing to install. The songs also play on the Switch and Android versions.

**Graphics and sound**

- Runs natively at high resolution (up to 4K) and full speed, in a window or full screen.
- An optional HD texture pack ([below](#the-hd-texture-pack)).
- A new animated title logo.
- A new credits screen.

**Controls**

- Keyboard, mouse and controller (Xbox, PlayStation, Switch), with keys you can change.
- The button prompts in the game match what you play with.
- On a touch screen, tap the coloured tabs themselves to play, sideways or with the phone held upright.

**Settings and saves**

- A menu of its own (Esc) for controls, display, audio and the texture pack.
- Saves move between PC, Switch, Android and a PSP.

**Mods**

- Moddable: textures are plain image files, and all the port's code is here to build on.

## Getting started

**Download the zip from this page's Releases.** Everything is in it: the recompiler, its compiler, the HD texture pack, what makes songs, and what builds the Switch and Android versions. There is nothing else to download or install; you only add your own disc image.

The recompiler is a Windows program that makes the game on your own computer, from your own disc image. You need 64-bit Windows 10 or 11, about 8 GB free, and what is listed above. It also runs on a Steam Deck: add it to Steam as a non-Steam game and turn on Proton for it.

1. Put its folder anywhere you can write to and start `Rockband_Replugged_Recompiler.exe`.
2. Under **Build for**, pick from the list: **This PC**, **Nintendo Switch** or **Android**.
3. Choose **Build the ... version**, then your `.iso`, then your decrypted `EBOOT.BIN` or your keys file.
4. Wait a few minutes. You can pause and go on later. Each version gets a folder of its own beside the recompiler, and you can build the others afterwards.

| Version | You get | You need | To play |
| --- | --- | --- | --- |
| **PC** | the folder `Rock Band Replugged` | a graphics card with Vulkan | Start `Rockband_Replugged.exe` in it. The folder can be moved anywhere, also to a Steam Deck (through Proton). |
| **Switch** | one file, `Rockband_Replugged.nro` (about 1.9 GB) | a Switch that runs homebrew | Copy it into the folder `switch` of the SD card, and start the game from the Homebrew Menu, opened by holding R while starting any game. |
| **Android** | one file, `Rock_Band_Replugged.apk` (about 1.7 GB) | a 64-bit phone or tablet with Android 10 or later and Vulkan | Copy it to the device and open it there to install it. |

**Unlock the HD textures only** writes the texture pack for the PPSSPP emulator instead. It needs only the `.iso`.

On Android, the app is signed with a key made on your computer (`data/android_key.bin`). Keep that file: an app signed with another key does not install over yours.

## Getting the decrypted EBOOT.BIN

The game's program is encrypted on the disc. The free emulator [PPSSPP](https://www.ppsspp.org/) can save a decrypted copy from your own disc image:

1. In PPSSPP, open **Settings**, then **Tools**, then **Developer tools**, and turn on **Dump decrypted EBOOT.BIN on game boot** (under **Dump files** in newer versions).
2. Start the game from your `.iso` and wait for its first screen. Then close it.
3. In PPSSPP's memory stick folder, open `PSP/SYSTEM/DUMP`. The file is `ULUS10418_EBOOT.BIN`. On Windows, **File**, then **Open Memory Stick** shows that folder.
4. Give that file to the recompiler, together with the same `.iso`. You can turn the setting off again.

The `EBOOT.BIN` copied straight from the disc does not work: it is still encrypted.

## Adding your own songs

Songs are made in the PC version. There is nothing extra to install:

1. Open **Music Store** in the game's main menu, then **Open The Songs Folder**. Put music there (MP3, FLAC, OGG, Opus, M4A, WAV), or a music video (MP4, MKV, WebM, MOV, M4V): the clip then plays behind the highway in place of the band.
2. Back in the game, choose the song, check its details (**Find Details Online** fills in the title, artist, album, year and genre) and choose **Add To Game**.
3. After a few minutes the song is split into its instruments and has notes for drums, bass, guitar and vocals, on every difficulty. It is in Quickplay when you leave the screen.

**Turning songs on and off:** new songs are on. In My Songs, choose a song in the game, or one of your DLC songs, to turn it off: Quickplay no longer shows it, and it stays where it is until you turn it on again. This works on PC, Switch and Android.

The notes are made by a program that listens to the song, so some songs come out better than others.

**On a Switch or phone:** songs are made on the PC. There, **Songs For Switch Or Phone** in My Songs opens the finished song folders (music videos first get a small copy that plays there). Copy them all (`ZZCUSTOMDB` too: it is the list of your songs) to `switch/Unplugged/My Songs` on the SD card, or to any folder on the phone and pick it in My Songs with **Choose A Songs Folder**.

## Moving saves

In the game's menu, **Export save** makes a folder. Copy it to the other device and pick it there with **Import save**. This works between PC, Switch, Android and a PSP. A save that gets replaced is kept.

Your disc image, keys and saves stay on your computer. Please do not share a finished game, its folder or its `.apk`: it holds the game.

## Good to know

- Only the US release (ULUS-10418) works.
- Songs are made on the PC only; the Switch and phone versions play them.
- Making songs has not been tried on a Steam Deck yet.
- Some of the newest bands' artwork is still low resolution in the texture pack.
- To build the recompiler from source, see [docs/BUILDING.md](docs/BUILDING.md).

## The HD texture pack

Your own disc image decrypts it: the pack opens with nothing else. On the PC it is optional (delete `Rockband_Replugged_HD.pack` before building to play with the original textures).

The pack replaces the game's textures with high-resolution versions. It is in PPSSPP's texture pack format, so most of it also works in the PPSSPP emulator (see [Using the pack in PPSSPP](#using-the-pack-in-ppsspp)).

### How it was made

| How | Textures | What it means |
| --- | ---: | --- |
| Machine-learning upscale | 653 | The original enlarged by Real-ESRGAN (its x4plus and x4plus-anime models), which sharpens what is there without drawing anything new. |
| Drawn with code by Claude | 49 | Drawn again from scratch with drawing code written by Claude (Anthropic's AI assistant), at the original's exact place and size. |
| Drawn by hand by ØMEN | 26 | Redrawn by hand over the original. |
| Image generator, then adjusted by hand | 7 | Upscaled with an image generator held strictly to the original, then corrected by hand. |
| Retyped fonts | 8 | The game's letters drawn again in a clean typeface, in the original letters' exact boxes. |

The pack also brings Steam artwork (covers, banner, logo, icon) for your own library, beside the finished game.

The pack also has a few files of its own: the title screen's neon animation, the button prompts for Xbox, Switch and keyboard, and the keyboard keys.

### Using the pack in PPSSPP

Copy the pack's folder to PPSSPP's `TEXTURES/ULUS10418` folder and turn on texture replacement. The textures work the same. What only Rock Band Replugged does: the neon title animation and its sound, the Xbox, Switch and keyboard button prompts, and preloading the title logos. PPSSPP shows the PSP buttons, which are part of the pack too. The CRT credits screen is part of the port, not of the pack, so PPSSPP shows the game's own credits.

## Credits

- **ØMEN**: the port, the HD texture pack's hand-drawn art, the Replugged logo.
- **Claude Opus 5.6** (Anthropic): code written with ØMEN, and the textures drawn with code.
- **[PortableKit](https://github.com/TeamGDB/PortableKit)** by the PSPRecomp and PortableKit contributors (MIT): the recompiler and runtime this port is built on, with changes for this game. It is in the folder `PortableKit`, with its own licence.
- **My Songs** uses [Pocket Encore](https://github.com/omar-guuu/pocket-encore) by omar-guuu (MIT) to build songs, with this port's own chart converter (its file format learned from the game's charts and from what [mid2rbu](https://github.com/maodus/mid2rbu) by maodus writes), Demucs (MIT) to separate the instruments, atracdenc (LGPL) for the game's audio format, and Node.js (MIT) to run it. They come in `song-tools` and keep their own licences.
- Third-party components, each under its own licence: [THIRD_PARTY.md](THIRD_PARTY.md).

## Licence

The port's own code is under the MIT licence ([LICENSE](LICENSE)). The licence covers this project's code only, not the texture pack, the game, its names or its art.

## Legal

Rock Band Replugged is not affiliated with, endorsed by or sponsored by Harmonix, MTV Games, Backbone Entertainment, Electronic Arts or Sony Interactive Entertainment. *Rock Band* and *Rock Band Unplugged* are trademarks of their owners and are named only to say which game this port is for. PlayStation and PSP are trademarks of Sony Interactive Entertainment.

Use it only with a copy of the game you own.
