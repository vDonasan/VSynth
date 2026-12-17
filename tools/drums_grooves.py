"""Uso: python3 tools/drums_grooves.py src/drum_grooves.c src/drum_groove_names.h pasta/groove/

Escolhe grooves e viradas do Groove MIDI Dataset (Google Magenta, CC BY 4.0)
e gera src/drum_grooves.c: cada groove é um trecho de 2 ou 4 compassos que
repete bem, com o tempo de cada golpe em tempos (beats), como o baterista
tocou (sem quantizar)."""
import csv, sys, mido, numpy as np, collections

ROOT = sys.argv[3] if len(sys.argv) > 3 else 'groove/'  # pasta do groove-v1.0.0-midionly.zip aberto
rows = list(csv.DictReader(open(ROOT + 'info.csv')))

# nota MIDI (Roland TD-11, como no GMD) -> peça do kit
PIECE = {36: 'KICK', 38: 'SNARE', 40: 'SNARE', 37: 'SNARE_X',
         48: 'TOM_HIGH', 50: 'TOM_HIGH', 45: 'TOM_MID', 47: 'TOM_MID', 43: 'TOM_LOW', 58: 'TOM_LOW',
         46: 'HH_OPEN', 26: 'HH_OPEN', 42: 'HH_CLOSED', 22: 'HH_CLOSED', 44: 'HH_PEDAL',
         49: 'CRASH', 55: 'CRASH', 57: 'CRASH', 52: 'CRASH',
         51: 'RIDE', 59: 'RIDE', 53: 'RIDE_BELL'}

def events(fn, bpm):
    m = mido.MidiFile(ROOT + fn)
    t = 0.0
    out = []
    for msg in m:  # tempo do arquivo já convertido em segundos
        t += msg.time
        if msg.type == 'note_on' and msg.velocity > 0 and msg.note in PIECE:
            out.append((t * bpm / 60.0, PIECE[msg.note], msg.velocity))
    # o TD-11 às vezes dispara pele e aro juntos: junta golpes da mesma peça
    # a menos de 30 ms, ficando com o mais forte
    out.sort()
    merged = []
    win = 0.03 * bpm / 60.0
    for b, p, v in out:
        q = {'SNARE_X': 'SNARE', 'HH_PEDAL': 'HH_CLOSED'}.get(p, p)
        dup = next((i for i in range(len(merged) - 1, -1, -1) if b - merged[i][0] < win and
                    {'SNARE_X': 'SNARE', 'HH_PEDAL': 'HH_CLOSED'}.get(merged[i][1], merged[i][1]) == q), None)
        if dup is not None:
            if v > merged[dup][2]: merged[dup] = (merged[dup][0], p, v)
        else:
            merged.append((b, p, v))
    return merged

def grid_pattern(ev, start, bars):
    """matriz (peça, 16º de nota) com as batidas do trecho, para comparar"""
    pat = collections.defaultdict(int)
    for b, p, v in ev:
        x = b - start
        if -0.12 <= x < bars * 4 - 0.12:
            pat[(p.replace('SNARE_X', 'SNARE').replace('HH_PEDAL', 'HH_CLOSED'), int(round(x * 4)) % (bars * 16))] += 1
    return pat

def sim(a, b):
    k = set(a) | set(b)
    if not k: return 0
    return sum(min(a.get(x, 0), b.get(x, 0)) for x in k) / sum(max(a.get(x, 0), b.get(x, 0)) for x in k)

def best_loop(ev, bars):
    if not ev: return None
    end = max(b for b, _, _ in ev)
    best = None
    for start in range(0, int(end) - bars * 8, 4):
        a, b = grid_pattern(ev, start, bars), grid_pattern(ev, start + bars * 4, bars)
        seg = [e for e in ev if start - 0.12 <= e[0] < start + bars * 4 - 0.12]
        if len(seg) < bars * 6: continue
        keep = sum(1 for e in seg if e[1] in ('HH_CLOSED', 'HH_OPEN', 'HH_PEDAL', 'RIDE', 'RIDE_BELL'))
        if keep < bars * 4: continue  # precisa de chimbal ou condução marcando o tempo
        toms = sum(1 for e in seg if e[1].startswith('TOM'))
        crash = sum(1 for e in seg if e[1] == 'CRASH' and e[0] - start > 0.2)
        down = any(abs(e[0] - start) < 0.12 and e[1] in ('KICK', 'CRASH') for e in seg)
        s = sim(a, b) - 0.04 * toms - 0.1 * crash + (0.15 if down else 0)
        if best is None or s > best[0]:
            best = (s, start, seg)
    return best

def fill_events(ev):
    """virada: o último compasso inteiro do arquivo de fill"""
    if not ev: return None
    end = max(b for b, _, _ in ev)
    start = max(0, int(np.floor((end - 3.6) / 4.0)) * 4)
    seg = [e for e in ev if start - 0.12 <= e[0] < start + 4 - 0.12]
    return start, seg

# (nome na tela, estilos do GMD aceitos, compassos, estilos de virada)
WANT = [
    ('Rock', ['rock'], 2, ['rock']),
    ('Rock 2', ['rock'], 2, ['rock']),
    ('Rock shuffle', ['rock/shuffle'], 2, ['rock', 'blues']),
    ('Rock indie', ['rock/indie'], 2, ['rock']),
    ('Pop', ['pop', 'pop/groove7'], 2, ['pop', 'rock']),
    ('Pop suave', ['pop/soft'], 2, ['pop', 'rock']),
    ('Punk', ['punk'], 2, ['punk', 'rock']),
    ('Blues shuffle', ['blues/shuffle'], 2, ['blues', 'rock']),
    ('Funk', ['funk', 'funk/groove1', 'funk/groove2', 'funk/groove5'], 2, ['funk']),
    ('Soul / Motown', ['soul/motown', 'soul'], 2, ['soul', 'funk']),
    ('Disco', ['dance/disco'], 2, ['dance', 'funk']),
    ('Hip-hop', ['hiphop', 'hiphop/groove6'], 2, ['hiphop']),
    ('Reggae', ['reggae'], 2, ['reggae']),
    ('Country', ['country'], 2, ['country', 'rock']),
    ('Jazz swing', ['jazz/swing', 'jazz'], 2, ['jazz']),
    ('Bossa nova', ['latin/brazilian-bossa'], 2, ['latin']),
    ('Samba', ['latin/brazilian-samba', 'latin/samba'], 2, ['latin']),
    ('Baião', ['latin/brazilian-baiao'], 2, ['latin']),
    ('Ijexá', ['latin/brazilian-ijexa'], 2, ['latin']),
    ('Afrobeat', ['afrobeat'], 2, ['afrobeat', 'funk']),
    ('Afro-cubano', ['afrocuban', 'latin/brazilian-songo'], 2, ['latin', 'afrocuban']),
    ('New Orleans', ['neworleans/funk', 'neworleans/secondline'], 2, ['neworleans', 'funk']),
]

used = set()
grooves = []
for name, styles, bars, fstyles in WANT:
    cands = [r for r in rows if r['beat_type'] == 'beat' and r['time_signature'] == '4-4' and r['style'] in styles
             and r['midi_filename'] not in used]
    scored = []
    for r in cands:
        bpm = float(r['bpm'])
        ev = events(r['midi_filename'], bpm)
        bl = best_loop(ev, bars)
        if bl: scored.append((bl[0], r, bl, bpm))
    if not scored:
        print('sem groove para', name, file=sys.stderr); continue
    scored.sort(key=lambda x: -x[0])
    s, r, (_, start, seg), bpm = scored[0]
    used.add(r['midi_filename'])
    fills = []
    for fr in rows:
        if fr['beat_type'] == 'fill' and fr['time_signature'] == '4-4' and fr['style'].split('/')[0] in fstyles \
           and fr['midi_filename'] not in used and abs(float(fr['bpm']) - bpm) < 40:
            fe = fill_events(events(fr['midi_filename'], float(fr['bpm'])))
            if fe and len(fe[1]) >= 6:
                fills.append((abs(float(fr['bpm']) - bpm), fr, fe))
    fills.sort(key=lambda x: x[0])
    fills = fills[:3]
    for f in fills: used.add(f[1]['midi_filename'])
    grooves.append((name, r, bpm, bars, start, seg, fills, s))
    print(f'{name:14s} {r["midi_filename"]:60s} bpm {bpm:.0f} sim {s:.2f} golpes {len(seg)} viradas {len(fills)}', file=sys.stderr)

PIECES = ['KICK', 'SNARE', 'HH_CLOSED', 'HH_OPEN', 'RIDE', 'RIDE_BELL', 'CRASH', 'TOM_HIGH', 'TOM_MID', 'TOM_LOW']
def piece_code(p):
    # sem baqueta no aro (cross-stick) e pedal de chimbal: usa caixa fraca e chimbal fechado
    return {'SNARE_X': 'SNARE', 'HH_PEDAL': 'HH_CLOSED'}.get(p, p)

out = open(sys.argv[1], 'w')
out.write('''/*
 * Grooves e viradas de bateria tocados por bateristas de verdade.
 *
 * Origem: Groove MIDI Dataset (GMD), Google Magenta:
 *   Jon Gillick, Adam Roberts, Jesse Engel, Douglas Eck e David Bamman,
 *   "Learning to Groove with Inverse Sequence Transformations", ICML 2019.
 *   https://magenta.tensorflow.org/datasets/groove
 * Licença Creative Commons Attribution 4.0 (CC BY 4.0).
 *
 * Mudanças feitas aqui: de cada gravação foi recortado um trecho de 2
 * compassos que repete bem (e o último compasso de algumas viradas), e as
 * notas foram passadas para as peças do kit. Os tempos continuam os que o
 * baterista tocou, sem quantizar. Gerado por um script a partir dos MIDIs.
 */
#include "drums.h"

''')
def emit_events(var, seg, start):
    out.write(f'static const DrumEv {var}[] = {{\n')
    for b, p, v in sorted(seg):
        out.write(f'    {{{b - start:.4f}f, DK_{piece_code(p)}, {v}}},\n')
    out.write('};\n')
for gi, (name, r, bpm, bars, start, seg, fills, s) in enumerate(grooves):
    emit_events(f'G{gi}', seg, start)
    for fi, (_, fr, (fs, fseg)) in enumerate(fills):
        emit_events(f'G{gi}F{fi}', fseg, fs)
out.write('\nconst DrumGroove DRUM_GROOVES[] = {\n')
for gi, (name, r, bpm, bars, start, seg, fills, s) in enumerate(grooves):
    fl = ', '.join(f'{{G{gi}F{i}, {len(f[2][1])}}}' for i, f in enumerate(fills))
    while fl.count('{G') < 3: fl += (', ' if fl else '') + '{0, 0}'
    out.write(f'    {{"{name}", {bpm:.0f}, {bars}, G{gi}, {len(seg)}, {{{fl}}}, "{r["midi_filename"]}"}},\n')
out.write('};\nconst int DRUM_GROOVE_COUNT = (int)(sizeof DRUM_GROOVES / sizeof DRUM_GROOVES[0]);\n')
out.close()
# nomes para a lista de escolha do parâmetro (params.c precisa deles prontos)
with open(sys.argv[2], 'w') as h:
    h.write('/* Gerado por tools/drums_grooves.py: nomes dos grooves, na ordem. */\n')
    h.write('#define DRUM_GROOVE_NAMES "' + ';'.join(g[0] for g in grooves) + '"\n')
    h.write(f'#define DRUM_GROOVE_N {len(grooves)}\n')
