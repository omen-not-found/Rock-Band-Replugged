#!/usr/bin/env python3
"""Makes the desktop app's Switch kit from a finished Switch build of a port.

    make_switch_kit.py <build folder> <devkitPro folder> <kit folder>
                       --program NAME [--files FOLDER]
                       [--pack FILE] [--icon FILE]

The build must hold no game code and no keys: configure it with
-DPORTABLEKIT_GENERATED_DIR=<an empty folder> -DPORTABLEKIT_NO_KEYS=ON (and
-DPORTABLEKIT_RELEASE=ON, so it carries no checkout paths). The kit is then
kits/switch beside the app (docs/DESKTOP_APP.md, "Kits"): the port's code as
one library, the parts of devkitA64, libnx and the portlibs the player's
computer needs, and kit.txt.

The finished game is one file, NAME.nro: the disc image, the executable, the
textures and --files are inside it (romfs:/). Saves stay on the SD card.

--program  the program's name
--files    a folder whose app/ goes inside the program: environment.txt (it
           must be there), fonts/, ui/
--pack     a locked pack (app: "pack lock") unlocked into the program's data/
"""
import argparse
import hashlib
import pathlib
import re
import shutil
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
TRIPLE = "aarch64-none-elf"
COMPILE = ("-std=gnu++20 -mcpu=cortex-a57+crypto -mtp=soft -ftls-model=local-exec -ffunction-sections "
           "-fdata-sections -D__SWITCH__ -DNDEBUG -fPIC -O{level} -g0 -w -I{kit}/include -I{generated}")


SOURCES = """The tools and libraries in this folder that others wrote, and their sources
========================================================================

This kit holds programs under the GNU General Public License, version 3 or
later: the C++ compiler, assembler and linker of devkitA64 (GCC, with its
Runtime Library Exception, and binutils). It also holds FFmpeg as devkitPro
configures it (--enable-gpl): GNU GPL version 2 or later. Both licences are
beside this file. Their complete sources, with devkitPro's patches and build
scripts, are offered in the same place as this kit, beside it.

A finished game links FFmpeg, so the program as a whole is under the GPL too:
its other parts have licences that allow it, and their source is the port's.

  Package                     Version             Upstream
"""
PACKAGES = {
    "devkita64-gcc": "https://gcc.gnu.org/ (GPL 3 or later)",
    "devkita64-binutils": "https://sourceware.org/binutils/ (GPL 3 or later)",
    "devkita64-newlib": "https://sourceware.org/newlib/ (BSD and similar)",
    "switch-ffmpeg": "https://ffmpeg.org/ (GPL 2 or later, as configured)",
    "switch-dav1d": "https://code.videolan.org/videolan/dav1d (BSD 2-Clause)",
    "switch-zlib": "https://zlib.net/ (zlib)",
    "libnx": "https://github.com/switchbrew/libnx (ISC)",
    "deko3d": "https://github.com/devkitPro/deko3d (zlib)",
    "switch-tools": "https://github.com/switchbrew/switch-tools (ISC)",
}


def notices(dkp, target):
    """The licences of the GPL parts and where their sources are."""
    system = dkp.parent.parent / "usr" / "share" / "licenses" / "gcc-libs"
    for name in ("COPYING3", "COPYING.RUNTIME", "RUNTIME.LIBRARY.EXCEPTION"):
        if (system / name).exists():
            copy(system / name, target / f"GCC-{name}.txt")
    copy(dkp / "licenses" / "devkitA64-gdb" / "COPYING", target / "GPL-2.txt")
    copy(dkp / "licenses" / "general-tools" / "COPYING", target / "GPL-3.txt")
    installed = {}
    for entry in (dkp.parent.parent / "var" / "lib" / "pacman" / "local").iterdir():
        name, version, release = (entry.name.rsplit("-", 2) + ["", ""])[:3]
        installed[name] = f"{version}-{release}"
    lines = [f"  {name:<28}{installed.get(name, 'unknown'):<20}{origin}" for name, origin in PACKAGES.items()]
    (target / "SOURCES.txt").write_text(SOURCES + "\n".join(lines) +
                                        "\n\nBuilt into the compiler: GMP, MPFR, MPC (LGPL 3 or later), isl (MIT), zstd (BSD); "
                                        "`cc1plus -version` names their versions."
                                        "\ndevkitPro's patches and scripts: https://github.com/devkitPro/buildscripts "
                                        "and https://github.com/devkitPro/pacman-packages\n", encoding="utf-8")


def link_statement(build):
    lines = (build / "build.ninja").read_text().splitlines()
    at = next(i for i, line in enumerate(lines) if re.match(r"build bin/\S+\.elf: CXX_EXECUTABLE_LINKER", line))
    inputs = lines[at].split(": ", 1)[1].split(" | ")[0].split()[1:]
    values = {}
    for line in lines[at + 1:]:
        if not line.startswith("  "):
            break
        key, _, value = line.strip().partition(" = ")
        values[key] = value
    return inputs, values


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=pathlib.Path)
    parser.add_argument("devkitpro", type=pathlib.Path)
    parser.add_argument("kit", type=pathlib.Path)
    parser.add_argument("--program", required=True)
    parser.add_argument("--files", type=pathlib.Path)
    parser.add_argument("--pack", type=pathlib.Path)
    parser.add_argument("--icon", type=pathlib.Path)
    args = parser.parse_args()
    kit, dkp = args.kit.resolve(), args.devkitpro.resolve()
    if kit.exists():
        raise SystemExit(f"{kit} is there already: give a new folder")

    # The port's own code.
    inputs, values = link_statement(args.build)
    if any("_generated.dir" in name and not name.endswith("generated_stub.o") for name in inputs):
        raise SystemExit("this build holds game code: configure it with an empty PORTABLEKIT_GENERATED_DIR")
    if any("crypto_keys_builtin" in name for name in inputs):
        raise SystemExit("this build holds keys: configure it with PORTABLEKIT_NO_KEYS=ON")
    objects = [name for name in inputs if not name.endswith("generated_stub.o")]
    if len(objects) == len(inputs):
        raise SystemExit("this build has no generated_stub.o; is it a port's Switch build?")
    tools = dkp / "devkitA64" / "bin"
    kit.mkdir(parents=True)
    # 'q' appends without looking: two files of one name both stay.
    listing = kit / "objects.rsp"
    listing.write_text("\n".join(objects))
    subprocess.run([tools / f"{TRIPLE}-ar.exe", "qcs", str(kit / "port.a"), "@" + str(listing).replace("\\", "/")],
                   cwd=args.build, check=True)
    listing.unlink()
    subprocess.run([tools / f"{TRIPLE}-strip.exe", "--strip-debug", str(kit / "port.a")], check=True)

    # The compiler: C++ for one kind of processor, and nothing else.
    a64, out = dkp / "devkitA64", kit / "dkp" / "devkitA64"
    for name in ("g++",):
        copy(a64 / "bin" / f"{TRIPLE}-{name}.exe", out / "bin" / f"{TRIPLE}-{name}.exe")
    for name in ("as.exe", "ld.exe", "ld.bfd.exe"):
        if (a64 / TRIPLE / "bin" / name).exists():
            copy(a64 / TRIPLE / "bin" / name, out / TRIPLE / "bin" / name)
    version = next((a64 / "lib" / "gcc" / TRIPLE).iterdir()).name
    exe = pathlib.Path("libexec") / "gcc" / TRIPLE / version
    for name in ("cc1plus.exe", "collect2.exe", "lto-wrapper.exe", "liblto_plugin.dll"):
        if (a64 / exe / name).exists():
            copy(a64 / exe / name, out / exe / name)
    for folder in (pathlib.Path("lib") / "gcc" / TRIPLE / version, pathlib.Path(TRIPLE) / "lib",
                   pathlib.Path(TRIPLE) / "include"):
        for source in (a64 / folder).rglob("*"):
            inside = source.relative_to(a64 / folder)
            if source.is_file() and not {"large", "install-tools", "plugin"} & set(inside.parts):
                copy(source, out / folder / inside)

    # What the link names from devkitPro, and libnx's own files.
    def moved(word):
        for start in ("/opt/devkitpro", dkp.as_posix(), str(dkp)):
            word = word.replace(start, "{kit}/dkp")
        return word

    link = [moved(word) for word in (values["LINK_FLAGS"] + " " + values["LINK_LIBRARIES"]).split()]
    for word in link:
        found = re.search(r"\{kit\}/dkp/(\S+\.(?:a|specs))$", word)
        if found:
            copy(dkp / found.group(1), kit / "dkp" / found.group(1))
    for name in ("switch.ld", "switch.specs", "lib/libnx.a", "lib/libdeko3d.a"):
        copy(dkp / "libnx" / name, kit / "dkp" / "libnx" / name)
    copy(dkp / "tools" / "bin" / "elf2nro.exe", kit / "tools" / "elf2nro.exe")
    for folder in ("licenses", "portlibs/switch/licenses", "devkitA64/share/licenses"):
        if (dkp / folder).is_dir():
            shutil.copytree(dkp / folder, kit / "licenses" / folder.replace("/", "-"), dirs_exist_ok=True)

    notices(dkp, kit / "licenses")
    nacp = next(args.build.glob("*.nacp"))
    copy(nacp, kit / "app.nacp")
    copy(args.icon or dkp / "libnx" / "default_icon.jpg", kit / "icon.jpg")
    shutil.copytree(ROOT / "include" / "psprecomp", kit / "include" / "psprecomp")
    if args.files:
        shutil.copytree(args.files, kit / "files")
    entries = {
        "name": "Nintendo Switch",
        "short": "Switch",
        "build": hashlib.sha256((kit / "port.a").read_bytes()).hexdigest()[:12],
        "compiler": f"dkp/devkitA64/bin/{TRIPLE}-g++.exe",
        "compiler_name": "devkitA64",
        "env.DEVKITPRO": "{kit}/dkp",
        "compile": COMPILE,
        "link": " ".join(["-mcpu=cortex-a57+crypto -mtp=soft -ftls-model=local-exec", "{objects}",
                          "-Wl,--whole-archive {kit}/port.a -Wl,--no-whole-archive", *link, "-Wl,-s -o {out}"]),
        "convert": "{kit}/tools/elf2nro.exe {linked} {out} --icon={icon} --nacp={kit}/app.nacp "
                   "--romfsdir={folder}/app",
        "staging": "app",
        "program": f"{args.program}.nro",
        "game": "app/game",
        "textures": "app/data/textures",
        "next": f"Copy {args.program}.nro into the folder \"switch\" of the SD card, then start the game from the Homebrew Menu, "
                "opened by holding R while starting any game.",
    }
    if args.pack:
        copy(args.pack, kit / args.pack.name)
        entries |= {"pack": args.pack.name, "pack_to": "app/data"}
    (kit / "kit.txt").write_text("# How the app builds for this device (docs/DESKTOP_APP.md, \"Kits\").\n" +
                                 "".join(f"{key} = {value}\n" for key, value in entries.items()), encoding="utf-8")
    size = sum(f.stat().st_size for f in kit.rglob("*") if f.is_file())
    print(f"{len(objects)} objects, {size / 1e6:.0f} MB in {kit}")


if __name__ == "__main__":
    main()
