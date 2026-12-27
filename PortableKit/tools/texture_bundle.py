#!/usr/bin/env python3
"""Packs an HD texture pack's PNG files into one file of BC7 images.

    texture_bundle.py <pack folder> [--astc] [--processes N]

Writes <pack folder>/textures.bc7: every PNG with its smaller sizes (mips),
compressed to a quarter of its size in memory. A device that samples BC7 reads
it in one go at start-up instead of decoding PNG files while the game runs.
The PNG files stay the pack: run this again after changing one. Needs numpy
and Pillow.

The file: "PKBC7\\0\\0\\1", uint32 image count, uint32 bytes of the index, then
per image uint16 name length, name (UTF-8, as in the pack, with /), uint16
width, uint16 height, uint16 levels, uint16 kind, uint64 offset, uint32 bytes.
--astc writes <pack folder>/textures.astc instead, for phones, whose GPUs read
ASTC: the same file with the magic "PKASTC\\0\\1" and 4x4 ASTC blocks, also 16
bytes each. It needs the astc-encoder-py package.

Each image is its levels one after another, largest first: kind 0 in 16-byte
blocks of 4x4, kind 1 as plain RGBA bytes, for the few images whose colours
BC7 would visibly change.
"""
import argparse
import io
import multiprocessing
import pathlib
import struct
import sys

import numpy as np
from PIL import Image

MAGIC = b"PKBC7\0\0\1"
MOST_ERROR = 25.0  # mean squared, of 255 squared; above it an image is stored plain
MOST_WRONG = 0.01  # so is one with more than this share of its pixels visibly off
VISIBLY_OFF = 40.0  # of 255, in what covers or in the colour seen
WEIGHTS = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], np.int32)


def quantise(ends):
    """Endpoints (n, 4) floats -> the nearest 7 bits + shared low bit: (values 0..255)."""
    best = None
    best_error = None
    for low in (0, 1):
        value = np.clip(np.rint((ends - low) / 2.0), 0, 127) * 2 + low
        error = ((value - ends) ** 2).sum(1)
        if best is None:
            best, best_error = value, error
        else:
            use = error < best_error
            best = np.where(use[:, None], value, best)
            best_error = np.minimum(error, best_error)
    return best.astype(np.int32)


def fit(pixels, e0, e1):
    """Each pixel's best of the 16 steps between two endpoints, and the error."""
    steps = ((64 - WEIGHTS)[None, :, None] * e0[:, None, :] + WEIGHTS[None, :, None] * e1[:, None, :] + 32) >> 6
    steps = steps.astype(np.float32)
    # |p - s|^2 = p.p - 2 p.s + s.s
    distance = (steps ** 2).sum(2)[:, None, :] - 2.0 * np.matmul(pixels, steps.transpose(0, 2, 1))
    index = distance.argmin(2)
    error = np.take_along_axis(distance, index[:, :, None], 2)[:, :, 0].sum(1) + (pixels ** 2).sum((1, 2))
    return index, error


def encode_blocks(pixels):
    """(n, 16, 4) float32 RGBA -> (n, 16) bytes, BC7 mode 6."""
    mean = pixels.mean(1, keepdims=True)
    centred = pixels - mean
    covariance = np.matmul(centred.transpose(0, 2, 1), centred)
    axis = covariance[np.arange(len(pixels)), np.argmax(np.einsum("nii->ni", covariance), 1)] + 1e-6
    for _ in range(6):
        axis = np.einsum("nij,nj->ni", covariance, axis)
        axis /= np.linalg.norm(axis, axis=1, keepdims=True) + 1e-9
    along = np.einsum("npc,nc->np", centred, axis)
    e0 = quantise(np.clip(mean[:, 0] + axis * along.min(1)[:, None], 0, 255))
    e1 = quantise(np.clip(mean[:, 0] + axis * along.max(1)[:, None], 0, 255))
    index, error = fit(pixels, e0, e1)
    # Endpoints fitted to the steps chosen, kept where they are better.
    for _ in range(2):
        t = WEIGHTS[index].astype(np.float32) / 64.0
        aa, ab, bb = ((1 - t) ** 2).sum(1), (t * (1 - t)).sum(1), (t * t).sum(1)
        ap = np.einsum("np,npc->nc", 1 - t, pixels)
        bp = np.einsum("np,npc->nc", t, pixels)
        determinant = aa * bb - ab * ab
        good = determinant > 1e-3
        scale = np.where(good, 1.0 / np.where(good, determinant, 1.0), 0.0)[:, None]
        n0 = quantise(np.clip((ap * bb[:, None] - bp * ab[:, None]) * scale, 0, 255))
        n1 = quantise(np.clip((bp * aa[:, None] - ap * ab[:, None]) * scale, 0, 255))
        new_index, new_error = fit(pixels, n0, n1)
        use = good & (new_error < error)
        e0, e1 = np.where(use[:, None], n0, e0), np.where(use[:, None], n1, e1)
        index, error = np.where(use[:, None], new_index, index), np.where(use, new_error, error)
    # The first index is stored without its top bit: swap ends when it is set.
    swap = index[:, 0] >= 8
    e0, e1 = np.where(swap[:, None], e1, e0), np.where(swap[:, None], e0, e1)
    index = np.where(swap[:, None], 15 - index, index).astype(np.uint64)
    low = np.full(len(pixels), 1 << 6, np.uint64)
    at = 7
    for channel in range(4):
        for end in (e0, e1):
            low |= (end[:, channel] >> 1).astype(np.uint64) << np.uint64(at)
            at += 7
    low |= (e0[:, 0] & 1).astype(np.uint64) << np.uint64(63)
    high = (e1[:, 0] & 1).astype(np.uint64) | index[:, 0] << np.uint64(1)
    for i in range(1, 16):
        high |= index[:, i] << np.uint64(4 * i)
    return np.stack([low, high], 1).astype("<u8").tobytes()


def compress(image):
    """(h, w, 4) float32 -> BC7 bytes, its edges repeated to whole blocks."""
    height, width = image.shape[:2]
    image = np.pad(image, ((0, -height % 4), (0, -width % 4), (0, 0)), mode="edge")
    rows, columns = image.shape[0] // 4, image.shape[1] // 4
    blocks = image.reshape(rows, 4, columns, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4)
    return b"".join(encode_blocks(blocks[i:i + 16384]) for i in range(0, len(blocks), 16384))


_astc = None


def astc():
    """The ASTC encoder, made once in each process."""
    global _astc
    if _astc is None:
        import astc_encoder as a
        config = a.ASTCConfig(a.ASTCProfile.LDR, 4, 4, 1, 60.0, a.ASTCConfigFlags.USE_DECODE_UNORM8)
        _astc = a, a.ASTCContext(config, 1), a.ASTCSwizzle.from_str("RGBA")
    return _astc


def compress_astc(image):
    a, context, swizzle = astc()
    height, width = image.shape[:2]
    return context.compress(a.ASTCImage(a.ASTCType.U8, width, height, 1, image.astype(np.uint8).tobytes()), swizzle)


def decode_astc(width, height, data):
    a, context, swizzle = astc()
    image = a.ASTCImage(a.ASTCType.U8, width, height, 1)
    context.decompress(data, image, swizzle)
    return np.frombuffer(image.data, np.uint8).reshape(height, width, 4).astype(np.float32)


def decode_bc7(width, height, data):
    return np.asarray(Image.open(io.BytesIO(dds(width, height, data))).convert("RGBA"), np.float32)


def halve(image):
    height, width = image.shape[:2]
    if height > 1:
        image = (image[0:height // 2 * 2:2] + image[1:height // 2 * 2:2]) * 0.5
    if width > 1:
        image = (image[:, 0:width // 2 * 2:2] + image[:, 1:width // 2 * 2:2]) * 0.5
    return image


def encode_file(job):
    path, name, use_astc = job
    with Image.open(path) as source:
        image = np.asarray(source.convert("RGBA"), np.float32)
    height, width = image.shape[:2]
    # Sizes that are no whole blocks, and small ones: on the Switch the small
    # levels of a compressed image 32 pixels high land on its first level.
    if width % 4 or height % 4 or max(width, height) > 8192 or min(width, height) <= 32:
        return name, 0, 0, 0, 0, b"", 0.0  # stays a PNG
    sizes = [image]
    for _ in range(max(width, height).bit_length() - 1):
        sizes.append(halve(sizes[-1]))
    kind, data = 0, [(compress_astc if use_astc else compress)(np.rint(size)) for size in sizes]
    # The full size and the half size, which a screen between the two sizes
    # shows more of. A sheet of letters is mostly empty: its mean error is low
    # even with grey lines beside the letters, so the wrong pixels count too.
    decoded = [(decode_astc if use_astc else decode_bc7)(size.shape[1], size.shape[0], level)
               for size, level in zip(sizes[:2], data)]
    error = seen_error(decoded[0], image)
    if error > MOST_ERROR or max(map(wrong_share, decoded, sizes)) > MOST_WRONG:
        kind, data = 1, [np.rint(size).astype(np.uint8).tobytes() for size in sizes]
    return name, width, height, len(sizes), kind, b"".join(data), error


def seen_error(a, b):
    """Mean squared error of what is seen: colours weigh as much as they cover."""
    return float(((a[..., :3] * a[..., 3:] - b[..., :3] * b[..., 3:]) ** 2).mean()) / 65025.0


def wrong_share(a, b):
    """The share of pixels visibly different in coverage or in colour seen."""
    seen = np.abs(a[..., :3] * a[..., 3:] - b[..., :3] * b[..., 3:]).max(2) / 255.0
    return float((np.maximum(seen, np.abs(a[..., 3] - b[..., 3])) > VISIBLY_OFF).mean())


def dds(width, height, data):
    """One level as a DDS file, which Pillow can open."""
    header = struct.pack("<4s7I44x", b"DDS ", 124, 0x81007, height, width, len(data), 0, 1)
    header += struct.pack("<2I4s5I", 32, 4, b"DX10", 0, 0, 0, 0, 0) + struct.pack("<5I", 0x1000, 0, 0, 0, 0)
    return header + struct.pack("<5I", 98, 3, 0, 1, 0) + data


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("pack", type=pathlib.Path)
    parser.add_argument("--astc", action="store_true", help="write textures.astc, for phones")
    parser.add_argument("--processes", type=int, default=max(1, (multiprocessing.cpu_count() or 2) // 2))
    arguments = parser.parse_args()
    if not (arguments.pack / "textures.ini").is_file():
        sys.exit("no textures.ini in " + str(arguments.pack))
    files = sorted(arguments.pack.rglob("*.png"))
    jobs = [(str(file), file.relative_to(arguments.pack).as_posix(), arguments.astc) for file in files]
    with multiprocessing.Pool(arguments.processes) as pool:
        images = [image for image in pool.imap(encode_file, jobs, chunksize=4) if image[1]]
    index_bytes = sum(2 + len(name.encode()) + 20 for name, *_ in images)
    magic = b"PKASTC\0\1" if arguments.astc else MAGIC
    offset = len(MAGIC) + 8 + index_bytes
    index = b""
    for name, width, height, levels, kind, data, _ in images:
        encoded = name.encode()
        index += struct.pack("<H", len(encoded)) + encoded + struct.pack("<4HQI", width, height, levels, kind, offset, len(data))
        offset += len(data)
    target = arguments.pack / ("textures.astc" if arguments.astc else "textures.bc7")
    with open(target, "wb") as out:
        out.write(magic + struct.pack("<2I", len(images), index_bytes) + index)
        for image in images:
            out.write(image[5])
    errors = sorted(image[6] for image in images)
    print(f"{len(images)} of {len(jobs)} images, {sum(image[4] for image in images)} of them plain, {offset / 1e6:.0f} MB, "
          f"median error {errors[len(errors) // 2] if errors else 0.0:.2f}")


if __name__ == "__main__":
    main()
