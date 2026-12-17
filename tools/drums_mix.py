"""Uso: python3 tools/drums_mix.py assets/drums/drum_kit.flac src/drum_kit_index.h pasta/Samples

Mixa as amostras multi-microfone do MuldjordKit (DrumGizmo, CC BY 4.0) em
golpes estéreo prontos, e gera um FLAC único + o índice em C."""
import numpy as np, soundfile as sf, os, sys

BASE = sys.argv[3] if len(sys.argv) > 3 else 'DrumGizmo/MuldjordKit/Samples'  # do repositório sfzinstruments/DrumGizmo.MuldjordKit
OUT_FLAC = sys.argv[1]
OUT_H = sys.argv[2]
SR = 44100

# peça: (pasta, índices do mais fraco ao mais forte, microfones próximos, pan, duração s, pico alvo)
PIECES = [
    ('kick',      'KdrumR',      [4, 6, 12, 15, 22, 25], ['KdrumR'],                  0.00, 0.55, 0.95),
    ('snare',     'Snare',       [6, 9, 28, 32, 46, 53], ['Snare_top', 'Snare_bottom'], 0.00, 0.70, 0.85),
    ('hh_closed', 'HihatClosed', [3, 5, 12, 14, 18, 21], ['Hihat'],                  -0.45, 0.35, 0.40),
    ('hh_open',   'HihatOpen',   [5, 7, 11, 13, 16, 18], ['Hihat'],                  -0.45, 1.00, 0.45),
    ('ride',      'RideR',       [2, 3, 5, 6, 8, 9],     ['RideR'],                   0.45, 1.40, 0.42),
    ('ride_bell', 'RideRBell',   [2, 5, 8],              ['RideR'],                   0.45, 1.40, 0.45),
    ('crash',     'CrashR',      [2, 6, 10],             [],                          0.35, 2.20, 0.60),
    ('tom_high',  'Tom1',        [1, 2, 5, 6, 8, 9],     ['Tom1'],                   -0.20, 0.90, 0.70),
    ('tom_mid',   'Tom2',        [2, 3, 5, 6, 8, 10],    ['Tom2'],                    0.05, 0.90, 0.70),
    ('tom_low',   'Tom4',        [2, 3, 6, 7, 10, 11],   ['Tom4'],                    0.40, 0.90, 0.75),
]

def load(p, i, m):
    x, sr = sf.read(f'{BASE}/{p}/{i}-{p}-{m}.flac', dtype='float64')
    assert sr == SR
    return x

def hit(p, i, close, pan, dur):
    mics = {m: load(p, i, m) for m in close + ['OHL', 'OHR', 'AmbL', 'AmbR']}
    n = max(len(v) for v in mics.values())
    L = np.zeros(n); R = np.zeros(n)
    def add(v, gl, gr):
        L[:len(v)] += v * gl; R[:len(v)] += v * gr
    th = (pan + 1) * np.pi / 4  # pan de potência constante
    for m in close:
        add(mics[m] * (0.6 if m == 'Snare_bottom' else 1.0), np.cos(th), np.sin(th))
    oh = 0.55 if close else 1.0
    add(mics['OHL'], oh, 0); add(mics['OHR'], 0, oh)
    add(mics['AmbL'], 0.3, 0); add(mics['AmbR'], 0, 0.3)
    s = np.abs(L) + np.abs(R)
    on = int(np.argmax(s > 0.02 * s.max()))
    start = max(0, on - int(0.001 * SR))
    ln = int(dur * SR)
    L = L[start:start + ln]; R = R[start:start + ln]
    if len(L) < ln:
        L = np.pad(L, (0, ln - len(L))); R = np.pad(R, (0, ln - len(R)))
    f = int(ln * 0.35)
    fade = 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, f))
    L[-f:] *= fade; R[-f:] *= fade
    return np.stack([L, R], axis=1)

chunks, index = [], []
pos = 0
for name, p, idx, close, pan, dur, peak in PIECES:
    hits = [hit(p, i, close, pan, dur) for i in idx]
    k = peak / max(np.abs(h).max() for h in hits)  # mesma escala na peça: mantém a dinâmica
    layers = 3
    rr = len(idx) // layers
    for j, h in enumerate(hits):
        h = h * k
        index.append((name, j // rr, j % rr, pos, len(h), float(np.sqrt(np.mean(h ** 2)))))
        chunks.append(h)
        pos += len(h)
    print(f'{name}: escala {k:.2f}, {len(hits)} golpes', file=sys.stderr)

audio = np.concatenate(chunks)
sf.write(OUT_FLAC, audio, SR, subtype='PCM_16', format='FLAC')
names = [p[0] for p in PIECES]
with open(OUT_H, 'w') as fh:
    fh.write('/* Gerado por tools/drums_mix.py a partir do MuldjordKit (DrumGizmo,\n'
             '   CC BY 4.0): onde cada golpe começa no drum_kit.flac. */\n')
    fh.write(f'#define DRUM_KIT_RATE {SR}\n#define DRUM_PIECES {len(names)}\n#define DRUM_HITS {len(index)}\n')
    fh.write('enum { ' + ', '.join('DK_' + n.upper() for n in names) + ' };\n')
    fh.write('static const struct { int piece, layer, rr, start, len; } DRUM_HIT_TABLE[DRUM_HITS] = {\n')
    for (n, l, r, s, ln, rms) in index:
        fh.write(f'    {{DK_{n.upper()}, {l}, {r}, {s}, {ln}}},\n')
    fh.write('};\n')
print(f'{len(audio)/SR:.1f} s, {os.path.getsize(OUT_FLAC)/1e6:.2f} MB', file=sys.stderr)
