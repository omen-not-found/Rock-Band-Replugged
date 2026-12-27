"""Bigger, sharper upscales of chosen textures, in several strengths, for the
player to choose from in the Texture Picker.

    upscale_variants.py KEYS_FILE OUT_DIR

KEYS_FILE: one pack key per line. For each key, OUT_DIR/<key>/ gets:
  a.png  8x, photo model, soft (like the pack today, twice the size)
  b.png  8x, illustration model twice, clean lines
  c.png  b with light sharpening
  d.png  b with strong sharpening
Originals come from the texture dumps; nothing is written into the pack.
"""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT.parent / 'tools' / 'realesrgan' / 'app' / 'realesrgan-ncnn-vulkan.exe'
DUMPS = [ROOT / d for d in ('texture_dump_play', 'texture_dump', 'texture_dump3', 'texture_extras')]
PAD = 8


def original(key):
    for d in DUMPS:
        p = d / f'{key}.png'
        if p.exists():
            return Image.open(p).convert('RGBA')
    return None


def padded(img):
    """The image with PAD pixels of its own edges around it, so the model
    does not invent a border."""
    w, h = img.size
    out = Image.new('RGBA', (w + 2 * PAD, h + 2 * PAD))
    out.paste(img, (PAD, PAD))
    out.paste(img.crop((0, 0, w, 1)).resize((w, PAD)), (PAD, 0))
    out.paste(img.crop((0, h - 1, w, h)).resize((w, PAD)), (PAD, h + PAD))
    out.paste(out.crop((PAD, 0, PAD + 1, h + 2 * PAD)).resize((PAD, h + 2 * PAD)), (0, 0))
    out.paste(out.crop((w + PAD - 1, 0, w + PAD, h + 2 * PAD)).resize((PAD, h + 2 * PAD)), (w + PAD, 0))
    return out


def run(model, src_dir, dst_dir):
    dst_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(EXE), '-i', str(src_dir), '-o', str(dst_dir), '-n', model, '-s', '4', '-f', 'png'],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=EXE.parent)


def ai(images, model, passes):
    """images: name -> RGBA. Runs the model `passes` times (4x each), on the
    colour and, separately, on the alpha as a grey image."""
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        cur = {}
        for name, img in images.items():
            cur[name] = img
        for p in range(passes):
            src, dst = t / f's{p}', t / f'd{p}'
            src.mkdir()
            for name, img in cur.items():
                img.convert('RGB').save(src / f'{name}_rgb.png')
                img.getchannel('A').convert('RGB').save(src / f'{name}_a.png')
            run(model, src, dst)
            nxt = {}
            for name in cur:
                rgb = Image.open(dst / f'{name}_rgb.png').convert('RGB')
                a = Image.open(dst / f'{name}_a.png').convert('L')
                img = rgb.copy()
                img.putalpha(a)
                nxt[name] = img
            cur = nxt
        return cur


def main():
    keys = [k.strip() for k in Path(sys.argv[1]).read_text().split() if k.strip()]
    out = Path(sys.argv[2])
    src = {}
    for k in keys:
        o = original(k)
        if o is not None:
            src[k] = padded(o)
    photo = ai(src, 'realesrgan-x4plus', 1)
    illus = ai(src, 'realesrgan-x4plus-anime', 2)
    for k, p in src.items():
        w, h = original(k).size
        W, H = w * 8, h * 8
        d = out / k
        d.mkdir(parents=True, exist_ok=True)
        a = photo[k].crop((PAD * 4, PAD * 4, PAD * 4 + w * 4, PAD * 4 + h * 4)).resize((W, H), Image.LANCZOS)
        b = illus[k].crop((PAD * 16, PAD * 16, PAD * 16 + w * 16, PAD * 16 + h * 16)).resize((W, H), Image.LANCZOS)
        a.save(d / 'a.png')
        b.save(d / 'b.png')
        b.filter(ImageFilter.UnsharpMask(radius=2, percent=60, threshold=2)).save(d / 'c.png')
        b.filter(ImageFilter.UnsharpMask(radius=2.5, percent=140, threshold=1)).save(d / 'd.png')
        print(k, f'{w}x{h} -> {W}x{H}')


if __name__ == '__main__':
    main()
