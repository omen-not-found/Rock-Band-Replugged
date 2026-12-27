#!/usr/bin/env python3
"""Makes the desktop app's Android kit from a finished Android build of a port.

    make_android_kit.py <build folder> <NDK folder> <kit folder>
                        --base APK --sdl libSDL3.so --apk-pack EXE
                        --program NAME [--pack FILE]

The build must hold no game code and no keys: configure it with
-DPORTABLEKIT_GENERATED_DIR=<an empty folder> -DPORTABLEKIT_NO_KEYS=ON (and
-DPORTABLEKIT_RELEASE=ON, so it carries no checkout paths). --base is the
unsigned.apk packaging/android/build_apk.sh leaves in <build>/apk; its
libmain.so is left out, being what the player's computer makes. The kit is
then kits/android beside the app (docs/DESKTOP_APP.md, "Kits"). It holds no
compiler: the app's own toolchain/ compiles, with the NDK's headers and
libraries from here.

--program   the app file's name: NAME.apk
--apk-pack  tools/apk_pack.cpp, built
--pack      a locked pack (app: "pack lock") unlocked into the app's data
"""
import argparse
import hashlib
import pathlib
import shutil
import subprocess
import zipfile

API = 29
TRIPLE = "aarch64-linux-android"
COMPILE = (f"--target={TRIPLE}{API} --sysroot={{kit}}/sysroot -nostdinc++ -isystem {{kit}}/sysroot/usr/include/c++/v1 "
           "-std=gnu++20 -DANDROID -DNDEBUG -ffunction-sections -fdata-sections -funwind-tables -fstack-protector-strong "
           "-D_FORTIFY_SOURCE=2 -Wno-macro-redefined -fPIC -O{level} -g0 -w -I{kit}/include -I{generated}")


def link_inputs(build):
    lines = (build / "build.ninja").read_text().splitlines()
    line = next(line for line in lines if line.startswith("build bin/libmain.so: CXX_SHARED_LIBRARY_LINKER"))
    return [name.replace("$:", ":") for name in line.split(": ", 1)[1].split(" | ")[0].split()[1:]]


def without_path(data, root):
    """The libraries name the sources they were built from: the folder that
    holds the build becomes as many underscores, so nothing else moves."""
    for path in {str(root).replace("\\", "/"), str(root)}:
        data = data.replace(path.encode(), b"_" * len(path.encode()))
    return data


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=pathlib.Path)
    parser.add_argument("ndk", type=pathlib.Path)
    parser.add_argument("kit", type=pathlib.Path)
    parser.add_argument("--base", type=pathlib.Path, required=True)
    parser.add_argument("--sdl", type=pathlib.Path, required=True)
    parser.add_argument("--apk-pack", type=pathlib.Path, required=True)
    parser.add_argument("--program", required=True)
    parser.add_argument("--pack", type=pathlib.Path)
    args = parser.parse_args()
    kit = args.kit.resolve()
    if kit.exists():
        raise SystemExit(f"{kit} is there already: give a new folder")

    inputs = link_inputs(args.build)
    if any("_generated.dir" in name and not name.endswith("generated_stub.cpp.o") for name in inputs):
        raise SystemExit("this build holds game code: configure it with an empty PORTABLEKIT_GENERATED_DIR")
    if any("crypto_keys_builtin" in name for name in inputs):
        raise SystemExit("this build holds keys: configure it with PORTABLEKIT_NO_KEYS=ON")
    objects = [name for name in inputs if "generated_stub" not in name]
    if len(objects) == len(inputs):
        raise SystemExit("this build has no generated_stub; is it a port's Android build?")
    if not all(name.endswith(".o") for name in objects):
        raise SystemExit("the link takes something other than objects: " + " ".join(n for n in objects if n[-2:] != ".o"))
    llvm = next((args.ndk / "toolchains" / "llvm" / "prebuilt").iterdir())
    kit.mkdir(parents=True)
    listing = kit / "objects.rsp"
    listing.write_text("\n".join(name.replace("\\", "/") for name in objects))
    # 'q' appends without looking: two files of one name both stay.
    subprocess.run([str(llvm / "bin" / "llvm-ar"), "qcs", str(kit / "port.a"), f"@{listing}"],
                   cwd=args.build, check=True)
    listing.unlink()
    subprocess.run([str(llvm / "bin" / "llvm-strip"), "--strip-debug", str(kit / "port.a")], check=True)

    # The device's system: headers, what the linker resolves against, and the
    # parts of the C++ runtime that go into the program.
    system, out = llvm / "sysroot" / "usr", kit / "sysroot" / "usr"
    for folder in ("c++", "asm-generic", "linux", "bits", "sys", "android", "arpa", "net", "netinet", "netpacket", "misc",
                   f"{TRIPLE}"):
        if (system / "include" / folder).is_dir():
            shutil.copytree(system / "include" / folder, out / "include" / folder)
    for header in (system / "include").iterdir():
        if header.is_file():
            copy(header, out / "include" / header.name)
    libraries = system / "lib" / TRIPLE
    for name in ("crtbegin_so.o", "crtend_so.o", "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libvulkan.so"):
        copy(libraries / str(API) / name, kit / "lib" / name)
    for name in ("libc++_static.a", "libc++abi.a"):
        copy(libraries / name, kit / "lib" / name)
    runtime = next((llvm / "lib" / "clang").iterdir()) / "lib" / "linux"
    copy(runtime / f"libclang_rt.builtins-aarch64-android.a", kit / "lib" / "libbuiltins.a")
    for name in ("libunwind.a", "libatomic.a"):
        copy(runtime / "aarch64" / name, kit / "lib" / name)
    copy(args.sdl, kit / "lib" / "libSDL3.so")
    subprocess.run([str(llvm / "bin" / "llvm-strip"), "--strip-debug", str(kit / "lib" / "libSDL3.so")], check=True)
    for name in ("libavcodec.so", "libavutil.so"):
        copy(args.build / "bin" / "lib" / name, kit / "lib" / name)
    root = args.build.resolve().parent
    for name in ("libSDL3.so", "libavcodec.so", "libavutil.so"):
        (kit / "lib" / name).write_bytes(without_path((kit / "lib" / name).read_bytes(), root))

    # The app without its game.
    with zipfile.ZipFile(args.base) as base, zipfile.ZipFile(kit / "base.apk", "w") as made:
        if "lib/arm64-v8a/libmain.so" not in base.namelist():
            raise SystemExit(f"{args.base} is not build_apk.sh's")
        for entry in base.infolist():
            if entry.filename == "lib/arm64-v8a/libmain.so":
                continue
            if entry.filename.startswith("assets/data/"):
                raise SystemExit(f"{args.base} holds {entry.filename}: make it without the game's data")
            clean = zipfile.ZipInfo(entry.filename)
            clean.compress_type = entry.compress_type
            data = base.read(entry)
            made.writestr(clean, without_path(data, root) if entry.filename.endswith(".so") else data)
    copy(args.apk_pack, kit / "tools" / "apk_pack.exe")
    for name in ("NOTICE", "NOTICE.toolchain"):
        copy(args.ndk / name, kit / "licenses" / f"NDK-{name}.txt")
    shutil.copytree(pathlib.Path(__file__).resolve().parent.parent / "include" / "psprecomp", kit / "include" / "psprecomp")

    lib = "{kit}/lib/"
    link = [f"--target={TRIPLE}{API}", "--sysroot={kit}/sysroot", "-fuse-ld=lld", "-shared", "-nostdlib",
            "-Wl,-soname,libmain.so", "-Wl,-z,max-page-size=16384", "-Wl,-z,relro,-z,now", "-Wl,--no-undefined", "-Wl,--gc-sections",
            "-Wl,--build-id=sha1", "-Wl,--no-rosegment", "-Wl,--hash-style=gnu", lib + "crtbegin_so.o", "{objects}",
            "-Wl,--whole-archive", "{kit}/port.a", "-Wl,--no-whole-archive"]
    link += [lib + name for name in ("libSDL3.so", "libvulkan.so", "libavcodec.so", "libavutil.so", "libc++_static.a",
                                     "libc++abi.a", "libunwind.a", "libatomic.a", "libandroid.so", "liblog.so", "libm.so", "libdl.so", "libc.so",
                                     "libbuiltins.a", "crtend_so.o")]
    build = hashlib.sha256((kit / "port.a").read_bytes())
    build.update((kit / "base.apk").read_bytes())
    entries = {
        "name": "Android",
        "short": "Android",
        "build": build.hexdigest()[:12],
        "compiler": "../../toolchain/bin/clang++.exe",
        "compiler_name": "clang for Android",
        "compile": COMPILE,
        "link": " ".join(link + ["-Wl,-s", "-o", "{out}"]),
        "convert": "{kit}/tools/apk_pack.exe {kit}/base.apk {out} --key {home}/android_key.bin --lib main={linked} "
                   "--assets {folder}/app --disc {iso}",
        "staging": "app",
        "program": f"{args.program}.apk",
        "game": ".",
        "executable": "app/data/prepared",
        "textures": "app/data/textures",
        "pack_to": "app/data",
        "next": f"Copy {args.program}.apk to your phone (Android 10 or later) and open it there to install it. The whole game is inside.",
    }
    if args.pack:
        copy(args.pack, kit / args.pack.name)
        entries["pack"] = args.pack.name
    (kit / "kit.txt").write_text("# How the app builds for this device (docs/DESKTOP_APP.md, \"Kits\").\n" +
                                 "".join(f"{key} = {value}\n" for key, value in entries.items()), encoding="utf-8")
    size = sum(f.stat().st_size for f in kit.rglob("*") if f.is_file())
    print(f"{len(objects)} objects, {size / 1e6:.0f} MB in {kit}")


if __name__ == "__main__":
    main()
