"""Разбор записи из тестового проекта: что STRUM реально выдал в Live.

    python tools/check_live_recording.py [путь к .als] [--sr 44100] [-v]
    python tools/check_live_recording.py --plugin build/tests/clap_host.exe build/out/STRUM.clap [блок]
    --bars A-B: сверять только ноты, что начинаются в тактах A..B (после прогона ableton-probe)

Второй вид — без Live: тот же сценарий прогоняется через настоящий STRUM.clap в мини-хосте, и его выход
сверяется так же, как запись (проверяет и плагин, и саму сверку до похода в Live).

Читает записанное на дорожке «Запись выхода» и сверяет с тем, что должно было прозвучать по сценарию
(tools/live_scenario.py). Ожидаемое считает своя короткая копия поведения STRUM на Python (независимо от
кода плагина): рисунки слотов (вниз, вверх, глушение, пауза, часть струн), кривая TIME + SHAPE, сила
START → END, Gate, повтор высоты, Release Stops, смена аккорда (и Chord Change «конец в начало»).
Допуск по времени — 2 сэмпла (как Live округляет при записи, неизвестно); число нот и порядок — точно.
Темп по карте tools/live_scenario.py (TEMPO_POINTS): сэмплы считаются по темпу в момент ноты; у ступени темпа
допуск — один блок Live (--block, сэмплов), если ступень была за блок до ноты или раньше её на этом блоке.
"""
import gzip, math, os, subprocess, sys, tempfile
import xml.etree.ElementTree as ET
from fractions import Fraction as F

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import live_scenario as S

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
args = [a for a in sys.argv[1:]]
PLUGIN = None
if '--plugin' in args:
    i = args.index('--plugin'); PLUGIN = args[i + 1:]; args = args[:i]
VERBOSE = '-v' in args
SR = 48000.0 if PLUGIN else 44100.0                    # мини-хост — 48000; Live у владельца — 44100 (журнал этапа 2)
if '--sr' in args:
    SR = float(args[args.index('--sr') + 1]); del args[args.index('--sr'):args.index('--sr') + 2]
BLOCK = 512
if '--block' in args:
    BLOCK = int(args[args.index('--block') + 1]); del args[args.index('--block'):args.index('--block') + 2]
BARS = None
if '--bars' in args:
    i = args.index('--bars'); BARS = tuple(int(x) for x in args[i + 1].split('-')); del args[i:i + 2]
    if len(BARS) != 2 or not 1 <= BARS[0] <= BARS[1]:
        sys.exit('--bars A-B: A и B — номера тактов, A <= B')
args = [a for a in args if a != '-v']
path = args[0] if args else os.path.join(REPO, 'live', 'STRUM Test Project', 'STRUM Test.als')
TOL_SAMPLES = 2


# ---------- своя копия поведения STRUM ----------

def mute_layout(st, n, tempo, lim):
    """Глушение из n струн: через 1.5 мс, одна сила START; не дальше 0.95 · lim."""
    return [(min(k * S.MUTE_SPREAD_MS / 1000.0 * float(tempo) / 60.0, 0.95 * float(lim)), math.floor(st[2] + 0.5))
            for k in range(n)]


def stroke_layout(st, n, tempo, lim):
    """Удар из n струн: [(смещение в долях, сила)]. TIME · x^(2^(SHAPE/100)), x = k/(N−1); не дальше 0.95 · lim."""
    time_ms, shape, vs, ve = st
    out = []
    for k in range(n):
        x = k / (n - 1) if n > 1 else 0.0
        off = min(time_ms / 1000.0 * float(tempo) / 60.0 * x ** (2 ** (shape / 100.0)), 0.95 * float(lim))
        out.append((off, math.floor(vs + (ve - vs) * x + 0.5)))
    return out


def simulate(quant=None):
    """Ожидаемые ноты: список (момент note-on, высота, велосити 1..127, момент note-off).
    quant — сэмплов на долю: вход квантуется в сэмпл, как это делает хост (режим --plugin)."""
    q = (lambda t: F(round(t * quant)) / quant) if quant else (lambda t: t)
    # темп на старте удара: мини-хост играет весь сценарий в S.TEMPO, Live — по карте темпа кусками по 1/4 доли
    tempo = (lambda t: F(S.TEMPO)) if quant else S.live_tempo_at
    params = {pid: p[3] for pid, p in S.PARAMS.items()}
    changes = sorted(((q(t), pid, v) for pid, pts in S.LANES.items() for t, v in pts), key=lambda c: c[0])
    inputs = [(q(t),) + tuple(e) for t, *e in S.input_events()]
    times = sorted({t for t, *_ in inputs} | {t for t, *_ in changes})

    held = []                   # [(key, order)] по порядку нажатия
    order = [0]
    sounding = {}               # key → индекс в notes
    notes = []                  # [on, key, vel, off]
    st = dict(running=False, next=None, no=0, win=None, g0=None, pend=[])

    def step():
        return S.DIVISION_LOOP[int(params[1])] / 2

    def note_on(t, key, vel, off):
        if key in sounding:
            notes[sounding[key]][3] = t
        sounding[key] = len(notes)
        notes.append([t, key, vel, off])

    def start(t, grid, no):     # шаг no рисунка текущего слота
        chord = sorted(k for k, _ in held[-6:])
        if not chord:
            st['running'] = False; return
        pat, strs = S.FACTORY[int(params[14])]
        typ = pat[no % len(pat)]; sel = strs[no % len(pat)] if strs else 'A'
        s = step(); n = len(chord)
        nxt = grid + s; adv = 1
        while nxt <= t: nxt += s; adv += 1
        st['running'] = True; st['no'] = no + adv
        st['next'] = nxt
        if typ == '-': return                       # пауза: удара нет, сетка идёт
        lo, hi = 0, n
        if sel == 'L' and n > 3: hi = 3
        if sel == 'H' and n > 3: lo = n - 3
        part = chord[lo:hi]; m = len(part)
        if typ == 'X':
            lay = mute_layout(S.STROKE['X'], m, tempo(t), nxt - t); gate = S.MUTE_LEN_MS / 1000.0 * float(tempo(t)) / 60.0
        else:
            lay = stroke_layout(S.STROKE[typ], m, tempo(t), nxt - t); gate = params[12] * float(s)
        st['pend'] = []
        for k, (off, vel) in enumerate(lay):
            key = part[m - 1 - k] if typ == 'U' else part[k]
            if vel <= 0: continue
            on = float(t) + off
            st['pend'].append((on, key, vel, on + gate))

    def stop_all():
        st['win'] = None; st['running'] = False
        if params[10] >= 0.5: st['pend'] = []

    def advance(to):            # всё строго раньше to
        while True:
            cand = []
            for key, i in sounding.items():
                cand.append((float(notes[i][3]), 0, key))
            if st['win'] is not None: cand.append((float(st['win']), 1, None))
            if st['running']: cand.append((float(st['next']), 2, None))
            if st['pend']: cand.append((st['pend'][0][0], 3, None))
            if not cand: return
            t, kind, key = min(cand)
            if quant:     # как плагин: запланированное — ceil в сэмпл, раньше входа сэмпла X только то, что < X
                if not math.ceil(t * float(quant)) < round(to * quant): return
            elif not t < float(to) - 1e-12: return
            if kind == 0:
                del sounding[key]
            elif kind == 1:
                w = st['win']; st['win'] = None
                if held: start(w, st['g0'], 0)
            elif kind == 2:
                start(st['next'], st['next'], st['no'])
            else:
                on, key, vel, off = st['pend'].pop(0)
                note_on(on, key, vel, off)

    for t in times + [S.bar(S.LAST_BAR + 3)]:
        advance(t)
        for ct, pid, v in changes:
            if ct == t: params[pid] = v
        evs = [e for e in inputs if e[0] == t]
        held_before = {k for k, _ in held}
        offs1 = [e for e in evs if e[1] == 'off' and e[2] in held_before]
        ons = [e for e in evs if e[1] == 'on']
        offs2 = [e for e in evs if e[1] == 'off' and e[2] not in held_before]
        released = False        # Chord Change Continue: «всё отпущено» решается после всех событий момента
        for group in (offs1, ons, offs2):
            for _, typ, key, vel in group:
                if typ == 'on':
                    held[:] = [h for h in held if h[0] != key]; held.append((key, order[0])); order[0] += 1
                    if not st['running'] and st['win'] is None:
                        st['g0'] = t
                        st['win'] = t + F(params[11]) / 1000 * tempo(t) / 60
                else:
                    held[:] = [h for h in held if h[0] != key]
                    if not held:
                        if params[13] >= 0.5: released = True
                        else: stop_all()
        if released and not held:
            stop_all()
    return [(float(a), k, v, float(b)) for a, k, v, b in notes]


# ---------- запись из .als ----------

def notes_of(track):
    out = []
    # только основная дорожка: Live 12 при записи кладёт копию ещё и в take lane
    for clip in track.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events').iter('MidiClip'):
        start = float(clip.find('CurrentStart').get('Value'))
        end = float(clip.find('CurrentEnd').get('Value'))
        lstart = float(clip.find('Loop/LoopStart').get('Value'))
        for kt in clip.iter('KeyTrack'):
            key = int(kt.find('MidiKey').get('Value'))
            for n in kt.iter('MidiNoteEvent'):
                if n.get('IsEnabled') == 'false':
                    continue
                t = start + float(n.get('Time')) - lstart
                if start - 1e-9 <= t < end:
                    out.append((t, key, float(n.get('Duration')), float(n.get('Velocity'))))
    return sorted(out)


def plugin_output(host, clap, block='256'):
    """Сценарий → мини-хост с настоящим STRUM.clap → ноты (доля, высота, длина, велосити)."""
    lines = [f'tempo {S.TEMPO}']
    ev = [(t, 0, f'param {float(t)!r} {pid} {float(v)!r}') for pid, pts in S.LANES.items() for t, v in pts]
    ev += [(t, 1, f'{typ} {float(t)!r} {k} {v}') for t, typ, k, v in S.input_events()]
    lines += [l for _, _, l in sorted(ev, key=lambda e: (e[0], e[1]))]
    lines.append(f'end {float(S.bar(S.LAST_BAR + 3))!r}')
    with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
        f.write(''.join(l + chr(10) for l in lines)); name = f.name
    out = subprocess.run([os.path.abspath(host), os.path.abspath(clap), '--script', name, block], capture_output=True, text=True).stdout
    os.unlink(name)
    spb = SR * 60 / S.TEMPO
    rec, open_ = [], {}
    for line in out.splitlines():
        w = line.split()
        if len(w) != 4 or w[0] not in ('ON', 'OFF'): continue
        key, vel, t = int(w[1]), int(w[2]), int(w[3]) / spb
        if w[0] == 'ON':
            open_[key] = (t, vel)
        elif key in open_:
            t0, v0 = open_.pop(key); rec.append((t0, key, t - t0, v0))
    for key, (t0, v0) in open_.items():
        rec.append((t0, key, 1e9, v0))                  # висит
    return sorted(rec)


def main():
    if PLUGIN:
        rec = plugin_output(*PLUGIN)
        print(f'мини-хост: {" ".join(PLUGIN)}')
    else:
        root = ET.fromstring(gzip.open(path).read())
        tracks = {t.find('Name/EffectiveName').get('Value'): t for t in root.find('LiveSet/Tracks')}
        rec = notes_of(tracks['Запись выхода'])
        print(f'файл: {path}')
    spb = SR * 60 / S.TEMPO
    if PLUGIN:
        # против той же формулы с тем же округлением, что в плагине: вход квантован, выход — ceil; допуск 1 сэмпл
        spb_q = F(int(SR) * 60, S.TEMPO)
        ce = lambda t: math.ceil(t * spb) / spb
        exp = [(ce(a), k, v, ce(b)) for a, k, v, b in simulate(spb_q)]
        tol_samples = 1
    else:
        exp = simulate()                                  # против идеальных долей клипа
        tol_samples = TOL_SAMPLES
    steps = [float(t) for t in S.tempo_steps()]

    def spb_at(t):
        return spb if PLUGIN else SR * 60 / float(S.tempo_at(F(t)))

    def tol_at(t):
        s_ = spb_at(t)
        if not PLUGIN and any(t - BLOCK / s_ - 1e-9 <= st <= t + 1e-9 for st in steps):
            return (BLOCK + tol_samples + 1e-6) / s_
        return (tol_samples + 1e-6) / s_
    tol = tol_at(0)
    print(f'ожидается нот: {len(exp)}, записано: {len(rec)}  (частота {SR:.0f}, допуск {tol_samples} сэмпла, '
          f'у ступени темпа — блок {BLOCK})')
    if BARS:
        inb = lambda t: S.bar(BARS[0]) - tol <= t < S.bar(BARS[1] + 1) - tol
        exp = [e for e in exp if inb(e[0])]; rec = [r for r in rec if inb(r[0])]
        print(f'только такты {BARS[0]}-{BARS[1]}: ждём {len(exp)}, записано {len(rec)}')
    if not rec:
        print('на «Запись выхода» ничего не записано'); return 2
    if not BARS:                                        # руками запись могла начаться позже такта 1
        r0 = rec[0][0]
        exp = [e for e in exp if e[0] >= r0 - tol]
    used = [False] * len(rec)
    bad_by_bar = {}
    worst = 0.0
    for on, key, vel, off in exp:
        best = None
        for i, (t, k, d, v) in enumerate(rec):
            if not used[i] and k == key and abs(t - on) <= tol_at(on) and (best is None or abs(t - on) < abs(rec[best][0] - on)):
                best = i
        b = int(on // 4) + 1
        if best is None:
            bad_by_bar.setdefault(b, []).append(f'нет ноты {key} на {on % 4 + 1:.4f}')
            continue
        used[best] = True
        t, k, d, v = rec[best]
        err_on, err_off = abs(t - on), abs(t + d - off)
        worst = max(worst, err_on * spb_at(on), err_off * spb_at(off))
        probs = []
        if err_off > tol_at(off): probs.append(f'длина {d:.4f}, ждали {off - on:.4f}')
        if int(round(v)) != vel: probs.append(f'велосити {v:.0f}, ждали {vel}')
        if probs:
            bad_by_bar.setdefault(b, []).append(f'нота {key} на {on % 4 + 1:.4f}: ' + ', '.join(probs))
        if VERBOSE:
            print(f'  такт {b:2d} доля {on % 4 + 1:7.4f} key {key:3d} vel {vel:3d}: '
                  f'{(t - on) * spb_at(on):+.2f} / {(t + d - off) * spb_at(off):+.2f} сэмпла')
    extra = [rec[i] for i in range(len(rec)) if not used[i]]
    for t, k, d, v in extra:
        bad_by_bar.setdefault(int(t // 4) + 1, []).append(f'лишняя нота {k} на {t % 4 + 1:.4f} (длина {d:.4f})')
    zero = [r for r in rec if r[2] <= 1e-9]
    for t, k, d, v in zero:
        bad_by_bar.setdefault(int(t // 4) + 1, []).append(f'нота {k} нулевой длины на {t % 4 + 1:.4f}')
    bars = range(BARS[0], BARS[1] + 1) if BARS else range(1, S.LAST_BAR + 3)
    for b in sorted(set(bars) | set(bad_by_bar)):
        n = sum(1 for e in exp if int(e[0] // 4) + 1 == b)
        if b in bad_by_bar:
            print(f'такт {b:2d}: {n:3d} нот — РАСХОЖДЕНИЯ:')
            for line in bad_by_bar[b][:12]: print('    ' + line)
        elif n:
            print(f'такт {b:2d}: {n:3d} нот — ok')
    print(f'худшее отклонение: {worst:.2f} сэмпла')
    total = sum(len(v) for v in bad_by_bar.values())
    print('ИТОГ:', 'всё совпало' if total == 0 else f'расхождений {total}')
    return 0 if total == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
