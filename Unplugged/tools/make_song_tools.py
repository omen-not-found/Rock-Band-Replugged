"""Everything My Songs needs to turn music into songs, in one folder that goes
beside the game (and beside the recompiler, which puts it there):

    make_song_tools.py THIRDPARTY PYTHON312 HF_MODEL NEW_FOLDER

THIRDPARTY holds pocket-encore, atracdenc (built), node-v* and demucs-venv;
PYTHON312 is a Python 3.12 with mido and miniaudio; HF_MODEL the folder of the
Hugging Face cache for adefossez/HTDemucs-6s. Nothing is downloaded, and none
of the player's songs, settings or caches are copied.

    pocket-encore/  the song maker (MIT)
    node/           Node.js, which runs it (MIT)
    python/         Python with NumPy, PyTorch and Demucs (PSF, BSD, MIT...)
    encoders/       atracdenc (LGPL 2.1, its source included) and this port's own
                    at3tool_compat.py, flac_copy.py and midi_to_rbu.py
    model/          Demucs' six-instrument model
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# What Demucs and Pocket Encore load; the rest of the venv stays behind.
PACKAGES = ('demucs', 'torch', 'torchgen', 'numpy', 'numpy.libs', 'einops', 'julius', 'lameenc', 'sphn', 'safetensors',
            'yaml', '_yaml', 'pyyaml', 'tqdm', 'colorama', 'huggingface_hub', 'httpx2', 'httpcore2', 'idna', 'filelock',
            'truststore', 'anyio', 'h11', 'sympy', 'mpmath', 'networkx', 'jinja2', 'markupsafe', 'fsspec', 'packaging',
            'typing_extensions', 'click', 'soundfile', '_soundfile', '_soundfile_data', 'cffi', '_cffi_backend',
            'pycparser', 'functorch')
OWN = ('mido', 'miniaudio', '_miniaudio')
SKIP_PYTHON = {'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', 'lib2to3', 'site-packages', '__pycache__',
               'pydoc_data', 'venv'}


def tree(source, target, skip=lambda folder, name: False):
    for folder, names, files in os.walk(source):
        names[:] = [n for n in names if n != '__pycache__' and not skip(folder, n)]
        to = os.path.join(target, os.path.relpath(folder, source))
        os.makedirs(to, exist_ok=True)
        for name in files:
            if not name.endswith(('.pyc', '.pdb')) and not skip(folder, name):
                shutil.copyfile(os.path.join(folder, name), os.path.join(to, name))


def packages(source, target, wanted):
    wanted = {w.lower().replace('-', '_') for w in wanted}

    def skip(folder, name):
        inside = os.path.relpath(os.path.join(folder, name), source).replace('\\', '/').lower()
        # Only for building C++ against them, and their own tests.
        return name.endswith(('.lib', '.pyi')) or inside in ('torch/include', 'torch/share', 'torch/bin', 'torch/test') \
            or (name == 'tests' and inside.split('/')[0] in ('numpy', 'sympy', 'mpmath', 'networkx'))

    for name in os.listdir(source):
        base = name.lower().replace('-', '_')
        root = base if base.endswith('.libs') else base.split('.')[0]
        if base.endswith('.dist_info'):  # soundfile_0.14.0.dist_info: the part before the version
            root = base.split('.dist_info')[0].rsplit('_', 1)[0]
        if root not in wanted or name == '__pycache__':
            continue
        path = os.path.join(source, name)
        if os.path.isdir(path):
            tree(path, os.path.join(target, name), skip)
        else:
            shutil.copyfile(path, os.path.join(target, name))


def main():
    third, python, model, out = sys.argv[1:5]
    if os.path.exists(out):
        sys.exit(f'{out} exists: name a new folder')
    encore = os.path.join(third, 'pocket-encore')
    for part in ('scripts', 'pocketencore', 'docs'):
        tree(os.path.join(encore, part), os.path.join(out, 'pocket-encore', part))
    for name in ('LICENSE', 'README.md', 'CHANGELOG.md', 'pocketencore.cmd'):
        shutil.copyfile(os.path.join(encore, name), os.path.join(out, 'pocket-encore', name))

    node = next(os.path.join(third, n) for n in sorted(os.listdir(third)) if n.startswith('node-v'))
    os.makedirs(os.path.join(out, 'node'))
    for name in ('node.exe', 'LICENSE'):
        shutil.copyfile(os.path.join(node, name), os.path.join(out, 'node', name))

    home = os.path.join(out, 'python')
    os.makedirs(home)
    for name in ('python.exe', 'python3.dll', 'python312.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'LICENSE.txt'):
        shutil.copyfile(os.path.join(python, name), os.path.join(home, name))
    tree(os.path.join(python, 'DLLs'), os.path.join(home, 'DLLs'),
         lambda folder, name: name.startswith(('_test', 'tcl', 'tk', '_tkinter', 'py.ico', 'pyc.ico', 'pyd.ico')))
    tree(os.path.join(python, 'Lib'), os.path.join(home, 'Lib'), lambda folder, name: name in SKIP_PYTHON)
    site = os.path.join(home, 'Lib', 'site-packages')
    os.makedirs(site)
    packages(os.path.join(third, 'demucs-venv', 'Lib', 'site-packages'), site, PACKAGES)
    packages(os.path.join(python, 'Lib', 'site-packages'), site, OWN)

    tools = os.path.join(out, 'encoders')
    os.makedirs(tools)
    atrac = os.path.join(third, 'atracdenc')
    shutil.copyfile(os.path.join(atrac, 'build-msvc', 'src', 'Release', 'atracdenc.exe'), os.path.join(tools, 'atracdenc.exe'))
    # The C++ runtime atracdenc needs, beside it: a bare Windows has none.
    msvc = os.path.join(third, 'demucs-venv', 'Lib', 'site-packages', 'numpy.libs')
    for name in os.listdir(msvc):
        if name.lower().startswith('msvcp140'):
            shutil.copyfile(os.path.join(msvc, name), os.path.join(tools, 'msvcp140.dll'))
    for name in ('vcruntime140.dll', 'vcruntime140_1.dll'):
        shutil.copyfile(os.path.join(python, name), os.path.join(tools, name))
    shutil.copyfile(os.path.join(atrac, 'LICENSE'), os.path.join(tools, 'atracdenc-LICENSE.txt'))
    tree(os.path.join(atrac, 'src'), os.path.join(tools, 'atracdenc-source', 'src'))
    for name in ('CMakeLists.txt', 'README.md', 'LICENSE'):
        shutil.copyfile(os.path.join(atrac, name), os.path.join(tools, 'atracdenc-source', name))
    for name in ('at3tool_compat.py', 'flac_copy.py', 'midi_to_rbu.py'):
        shutil.copyfile(os.path.join(HERE, name), os.path.join(tools, name))

    # As the Hugging Face cache lays it out, so Demucs finds it offline.
    tree(model, os.path.join(out, 'model', 'hub', os.path.basename(os.path.normpath(model))))
    total = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(out) for f in fs)
    print(f'{out}: {total / 1e6:.0f} MB')


if __name__ == '__main__':
    main()
