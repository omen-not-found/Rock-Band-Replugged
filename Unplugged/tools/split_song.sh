#!/bin/sh
# Splits a music file with Demucs (htdemucs_6s) and writes the stems Pocket
# Encore takes: drums, bass, vocals, guitar (Demucs' guitar + other, where
# rhythm guitars often land) and fill (piano: everything no player plays).
#   split_song.sh "<music file>" <OUT_DIR>
set -e
SRC="$1"; OUT="$2"
VENV="${DEMUCS_VENV:-demucs-venv}"
FF="${FFMPEG:-ffmpeg}"
TMP="$OUT/demucs"
mkdir -p "$OUT"
"$VENV/Scripts/python.exe" -m demucs -n htdemucs_6s -o "$TMP" --filename "{stem}.{ext}" "$SRC" >/dev/null 2>&1
D="$TMP/htdemucs_6s"
cp "$D/drums.wav" "$D/bass.wav" "$D/vocals.wav" "$OUT/"
"$FF" -hide_banner -loglevel error -y -i "$D/guitar.wav" -i "$D/other.wav" -filter_complex "amix=inputs=2:normalize=0" -c:a pcm_s16le "$OUT/guitar.wav"
cp "$D/piano.wav" "$OUT/fill.wav"
rm -rf "$TMP"
