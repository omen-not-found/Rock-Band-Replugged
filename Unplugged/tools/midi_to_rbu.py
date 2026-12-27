"""Turns a Rock Band style MIDI chart into the .rbu chart Pocket Encore's
beatmatch.js reads. It takes mid2rbu's arguments and config file, so Pocket
Encore can use it in mid2rbu's place ("mid2rbu" in its settings.json).

    midi_to_rbu.py -c config.ini [-np] SONG.mid      writes Z<SONG>.rbu here

Written for this port from the format as beatmatch.js reads it (readRbu) and
from charts; it holds nothing of mid2rbu, which carries no licence.

Notes per difficulty (60, 72, 84, 96): the four lanes start at the red drum
(+1) or at the first fret (+0). 116 is overdrive, 103 a solo.
"""
import argparse
import configparser
import os
import re
import struct

import mido

PARTS = (('PART DRUMS',), ('PART BASS',), ('PART GUITAR',), ('PART VOCALS',))
COLOURS = {'red': 0, 'yellow': 1, 'green': 2, 'blue': 3}
TAP, HELD = 0x0a, 0x08
OVERDRIVE, OVERDRIVE_END, SOLO, SOLO_START, SOLO_END = (1 << n for n in (25, 26, 27, 28, 29))
# Two lanes under one thumb become one lane for each.
SPARSE = {0b0011: 0b1010, 0b1100: 0b0101}


class Clock:
    """Ticks (480 to a beat) to milliseconds."""

    def __init__(self, changes):
        self.steps = []   # ms, tick, microseconds per beat
        for tick, tempo in changes:
            if self.steps and self.steps[-1][1] == tick:
                self.steps[-1] = (self.steps[-1][0], tick, tempo)
            else:
                self.steps.append((self.ms(tick) if self.steps else 0.0, tick, tempo))

    def ms(self, tick):
        at = self.steps[0]
        for step in self.steps:
            if step[1] > tick:
                break
            at = step
        return at[0] + (tick - at[1]) * at[2] / 480000.0


def notes_of(track, scale):
    """(start, end, note) of every note, by start."""
    tick, held, notes = 0, {}, []
    for message in track:
        tick += message.time
        if message.type == 'note_on' and message.velocity:
            held.setdefault(message.note, tick)
        elif message.type in ('note_on', 'note_off') and message.note in held:
            notes.append((scale(held.pop(message.note)), scale(tick), message.note))
    return sorted(notes)


def phrases(notes, number):
    return [(start, end) for start, end, note in notes if note == number]


def sung(notes):
    """Pitched vocals (36 to 84) as lanes: higher notes further right."""
    pitches = [n for n in notes if 36 <= n[2] <= 84]
    if not pitches:
        return []
    low, high = min(n[2] for n in pitches), max(n[2] for n in pitches)
    span = max(high - low, 1)
    return [(s, e, min(3, (n - low) * 4 // (span + 1))) for s, e, n in pitches]


def gems_of(notes, part, difficulty, clock, options):
    if part == 3 and options['pitched']:
        lanes = sung(notes)
    else:
        first = 60 + 12 * difficulty + (1 if part == 0 else 0)
        # A fifth lane (orange) joins the fourth; the kick drum is left out.
        lanes = [(s, e, min(n - first, 3)) for s, e, n in notes if first <= n < first + (4 if part == 0 else 5)]
    by_tick = {}
    for start, end, lane in lanes:
        mask, length = by_tick.get(start, (0, 0))
        by_tick[start] = (mask | 1 << options['lanes'][part][lane], max(length, end - start))
    gems = []
    for tick in sorted(by_tick):
        mask, length = by_tick[tick]
        if options['sparse']:
            mask = SPARSE.get(mask, mask)
        gems.append([clock.ms(tick), tick, length, mask, 0])
    if not options['prune']:
        return gems
    # Gems too close to hit: of two, the later one stays.
    kept = []
    for gem in reversed(gems):
        if not kept or kept[-1][0] - gem[0] >= options['prune_ms']:
            kept.append(gem)
    return kept[::-1]


def mark(gems, spans, inside, first, last, to_end=0):
    """Flags the gems of each phrase; its (first, last) indexes. `to_end` 1
    takes a gem on the phrase's end too."""
    runs = []
    for start, end in spans:
        run = [i for i, gem in enumerate(gems) if start <= gem[1] < end + to_end]
        if not run:
            continue
        for i in run:
            gems[i][4] |= inside
        gems[run[0]][4] |= first
        gems[run[-1]][4] |= last
        runs.append((run[0], run[-1]))
    return runs


def vector(records, layout):
    return struct.pack('<I', len(records)) + b''.join(struct.pack(layout, *r) for r in records)


def convert(path, options):
    midi = mido.MidiFile(path)
    scale = lambda tick: round(tick * 480 / midi.ticks_per_beat)
    tempo, meter, named, end = [], [], {}, 0
    for track in midi.tracks:
        tick = 0
        for message in track:
            tick += message.time
            if message.type == 'set_tempo':
                tempo.append((scale(tick), message.tempo))
            elif message.type == 'time_signature':
                meter.append((scale(tick), message.numerator, message.denominator))
        named.setdefault(track.name.strip().upper(), track)
        end = max(end, scale(tick))
    tempo = sorted(tempo, key=lambda c: c[0])
    if not tempo or tempo[0][0] > 0:
        tempo.insert(0, (0, 500000))
    meter = sorted(meter)
    if not meter or meter[0][0] > 0:
        meter.insert(0, (0, 4, 4))
    clock = Clock(tempo)

    # Beats: the BEAT track (12 a downbeat, 13 another beat), else the meter's.
    beats = []
    if 'BEAT' in named:
        beats = [(s, 1 if n == 12 else 0) for s, _, n in notes_of(named['BEAT'], scale) if n in (12, 13)]
    if not beats:
        for i, (start, over, under) in enumerate(meter):
            stop = meter[i + 1][0] if i + 1 < len(meter) else end + 1
            length = 1920 // under
            beats += [(t, 1 if (t - start) // length % over == 0 else 0) for t in range(start, stop, length)]

    # Measures: number, beats, beat unit, tick, at each change of meter.
    measures, number = [], 0
    for i, (tick, over, under) in enumerate(meter):
        if i:
            before = meter[i - 1]
            number += (tick - before[0]) // (before[1] * 1920 // before[2])
        measures.append((number, over, under, tick))

    # Where each bar starts, over the beats' length.
    lines, last = [], beats[-1][0] if beats else end
    for i, (_, over, under, tick) in enumerate(measures):
        stop = measures[i + 1][3] if i + 1 < len(measures) else last + 1
        lines += list(range(tick, stop, over * 1920 // under))
    lines.append(lines[-1] + measures[-1][1] * 1920 // measures[-1][2])

    # The bar after the last full one counts only when something is played in it.
    parts = [notes_of(next((named[n] for n in names if n in named), []), scale) for names in PARTS]
    # The bar after the last full one counts only when something is played in it.
    while len(lines) > 2 and all(note[0] <= lines[-2] for notes in parts for note in notes):
        lines.pop()
    sections = []
    for difficulty in range(4):
        gems, bars, solos = [], [], []
        for part, notes in enumerate(parts):
            line = gems_of(notes, part, difficulty, clock, options)
            mark(line, phrases(notes, 116), OVERDRIVE, 0, OVERDRIVE_END)
            runs = mark(line, phrases(notes, 103), SOLO, SOLO_START, SOLO_END, 1)
            for first, final in runs:
                line[first][4] |= final - first + 1
            solos.append([(line[a][0], line[b][0] - line[a][0], line[a][1], line[b][1] - line[a][1], b - a + 1)
                          for a, b in runs])
            records = []
            for ms, tick, length, mask, flags in line:
                duration = int(clock.ms(tick + length) - ms + 1e-4)
                records.append((ms, tick, min(duration, 0xffff), min(length, 0xffff), 0x7fff, mask,
                                TAP if length <= options['tap'] else HELD, flags))
            gems.append(records)
            # A gem on a bar line belongs to the bar before it.
            spans, first = [], 0
            for i in range(len(lines) - 1):
                last_gem = first
                while last_gem < len(line) and line[last_gem][1] <= lines[i + 1]:
                    last_gem += 1
                spans.append((first, last_gem, clock.ms(lines[i]), clock.ms(lines[i + 1])))
                first = last_gem
            bars.append(spans)
        body = b''.join([vector(g, '<fIHHHBBI') for g in gems] + [vector(b, '<IIff') for b in bars] +
                        [vector(s, '<ffIII') for s in solos])
        sections.append(struct.pack('<I', len(body)) + body)
    return (vector([(ms, tick, us) for ms, tick, us in clock.steps], '<fII') + vector(beats, '<II') +
            vector(measures, '<IIII') + b''.join(sections))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('midi')
    parser.add_argument('-c', '--config', default='config.ini')
    parser.add_argument('-np', action='store_true', help='accepted for mid2rbu; nothing is asked either way')
    arguments = parser.parse_args()
    config = configparser.ConfigParser()
    config.read(arguments.config, encoding='utf-8')
    song = config['Song'] if 'Song' in config else {}
    reader = config['Parser'] if 'Parser' in config else {}
    after = config['PostProcess'] if 'PostProcess' in config else {}
    yes = lambda table, key, default: str(table.get(key, default)).strip().lower() in ('true', 'yes', '1', 'on')
    lanes = []
    for name in ('Drum', 'Bass', 'Guitar', 'Vocal'):
        order = [0, 1, 2, 3]
        for pair in re.findall(r'(\w+)\s*=\s*(\w+)', str(reader.get(name + 'LaneMap', '')).lower()):
            if pair[0] in COLOURS and pair[1] in COLOURS:
                order[COLOURS[pair[0]]] = COLOURS[pair[1]]
        lanes.append(order)
    body = convert(arguments.midi, {
        'pitched': yes(reader, 'PitchedVocals', False), 'lanes': lanes, 'sparse': yes(after, 'SparseMultiGems', False),
        'prune': yes(after, 'EnablePruning', False), 'prune_ms': float(after.get('PruneDelta', 120)), 'tap': 160})
    text = lambda key: str(song.get(key, '')).encode('ascii', 'replace')[:47]
    number = lambda key: int(song.get(key, 0))
    tiers = 0
    for i, key in enumerate(('DrumDifficulty', 'GuitarDifficulty', 'BassDifficulty', 'VocalDifficulty', 'BandDifficulty')):
        tiers |= (number(key) & 15) << 4 * i
    header = struct.pack('<I48s48sIIIII124x', 2, text('Name'), text('Artist'), number('DifficultyOffset'),
                         number('GenreOffset'), number('EraOffset'), number('InitialTrack'), tiers)
    stem = os.path.splitext(os.path.basename(arguments.midi))[0]
    out = 'Z' + re.sub('[^A-Za-z0-9]', '', stem).upper() + '.rbu'
    with open(out, 'wb') as file:
        file.write(header + body)
    print('wrote', out)


if __name__ == '__main__':
    main()
