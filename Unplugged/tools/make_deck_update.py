"""A Deck update zip from the release folder: the game, its DLLs, fonts, UI
art, the texture pack, the custom songs and the Steam artwork. Never saves
(game/ms0/PSP/SAVEDATA) or settings (userdata/settings.ini).

    make_deck_update.py RELEASE_DIR OUT.zip GUIDE.txt
"""
import sys, os, zipfile, glob
rel, out, guide = sys.argv[1], os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
os.chdir(rel)
root = 'Rockband_Replugged'
files = ['Rockband_Replugged.exe', 'README.txt', 'FFmpeg-LICENSE.txt', 'FFmpeg-SOURCE.txt'] + glob.glob('*.dll')
dirs = ['fonts', 'ui', 'steam artwork', 'userdata/textures'] + [d for d in glob.glob('game/ms0/PSP/GAME/ULUS10418/MUSIC/Z*') if os.path.isdir(d)]
n = size = 0
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=5) as z:
    def add(p):
        global n, size
        if 'SAVEDATA' in p or p.endswith('settings.ini') or p.endswith('.log'): return
        comp = zipfile.ZIP_STORED if p.lower().endswith(('.png', '.flac', '.at3', '.atm', '.edat', '.wav')) else zipfile.ZIP_DEFLATED
        z.write(p, root + '/' + p.replace('\\', '/'), compress_type=comp); n += 1; size += os.path.getsize(p)
    for f in files: add(f)
    for d in dirs:
        for dp, _, fn in os.walk(d):
            for f in fn: add(os.path.join(dp, f))
    z.write(guide, root + '/INSTALL ON STEAM DECK.txt'); z.write(guide, 'INSTALL ON STEAM DECK.txt')
print(n, 'files', round(size / 2**20), 'MB')
