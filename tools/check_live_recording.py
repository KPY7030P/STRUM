"""Разбор записи из тестового проекта: что STRUM реально выдал в Live.

    python tools/check_live_recording.py [путь к .als] [--sr 44100] [-v]
    python tools/check_live_recording.py --plugin build/tests/clap_host.exe build/out/STRUM.clap [блок]
    --bars A-B: сверять только ноты, что начинаются в исходных тактах A..B (после прогона ableton-probe)

Этап 25: набор — пары «STRUM …» / «Запись …» (раскладка LAYOUT в live_scenario.py). Каждая «Запись …» сверяется со
своей моделью пары, ноты переводятся в исходные такты — номера в отчёте те же, что в сценарии и чек-листах. Перед
сверкой — проверка раскладки (layout_check: пары по модели == весь сценарий подряд).

Второй вид — без Live: тот же сценарий прогоняется через настоящий STRUM.clap в мини-хосте, и его выход
сверяется так же, как запись (проверяет и плагин, и саму сверку до похода в Live).

Читает записанное на дорожке «Запись выхода» и сверяет с тем, что должно было прозвучать по сценарию
(tools/live_scenario.py). Ожидаемое считает своя короткая копия поведения STRUM на Python (независимо от
кода плагина): рисунки слотов (вниз, вверх, глушение, пауза, часть струн), кривая TIME + SHAPE (доли окна удара), сила
START → END, Gate, повтор высоты, Release Stops, смена аккорда (и Chord Change «конец в начало»), swing, follow,
Start (первый удар по сетке транспорта; этап 21 — и следующие: точки — кратные полупериода), генератор аккордов (Mode TYPE / SCALE, Voice GTR / PIANO / PWR / PWR2, Low String,
Voice Input), Thru (этап 15: ноты насквозь; вход и выход гасят звучащее, держимый аккорд — заново),
12 струн (этап 19: копия +12 к струне, решается на старте удара; нет копии выше 127 и совпадающей с нотой аккорда),
Legato (этап 23: нота — до ближайшей ноты другой группы удара; группа — номер порядка, без номеров — своя у струны;
хвост открыт и гаснет на первой ноте следующего удара, в начале паузы или там, где начался бы шаг после отпускания;
удар Legato гасит всё звучащее на своей первой ноте, обычный — только открытый хвост; глушение — свои 35 мс),
ладонь (этап 27: шаг D / U — сила × 0.8, нота не длиннее 70 мс и Gate, Legato у шага не действует).
Допуск по времени — 2 сэмпла (как Live округляет при записи, неизвестно); число нот и порядок — точно.
Темп по карте tools/live_scenario.py (TEMPO_POINTS): сэмплы считаются по темпу в момент ноты; у ступени темпа
допуск — один блок Live (--block, сэмплов) на шестнадцатой со ступенью и на рампе.
Луп (live_scenario.LOOP): если Live записал дубли (take lanes) — каждый проход лупа сверяется по своему дублю, а
основная дорожка — только до начала лупа (в ней лежит последний проход, оборванный Stop). Дубль, оборванный Stop,
допустим, если до обрыва всё совпало; полных проходов нужно не меньше двух (первый и один после возврата).
Live обрезает дубль по концу лупа: нота, звучащая через стык, в дубле кончается на конце лупа — это не ошибка.
Humanize случаен: при Hum T / Hum V нота должна лечь в ±Hum T % окна удара от своего места и ±Hum V по силе (1..127), длина —
Gate от её настоящего начала; точных моментов humanize разбор не проверяет.
CC и колесо (этап 12, live_scenario.CC_ENVS): огибающие клипа записи (ControllerTargets.0 — колесо, .1 — aftertouch, .2+n — CC n).
Ступень — запись должна сменить значение на то же в тот же момент (допуск как у нот); рампа — каждое записанное
значение внутри неё лежит на линии с допуском в блок по времени и ±1 по значению; чужих контроллеров нет.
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

def vel_of(raw, fol):
    """Сила струны: raw × follow, целое 0..127."""
    return max(0, min(127, math.floor(raw * fol + 0.5)))


def mute_layout(st, n, tempo, lim, fol, pos=None):
    """Глушение из n струн: через 1.5 мс, одна сила START; не дальше окна 0.95 · lim. fol[k] — множитель Follow.
    pos — место струны в шагах по 1.5 мс (этап 20, номера порядка), иначе k."""
    return [(min((pos[k] if pos else k) * S.MUTE_SPREAD_MS / 1000.0 * float(tempo) / 60.0, S.WINDOW * float(lim)),
             vel_of(st[2], fol[k])) for k in range(n)]


def stroke_layout(st, n, tempo, lim, fol, xs=None):
    """Удар из n струн: [(смещение в долях, сила)]. TIME/100 · W · x^(2^(SHAPE/100)), x = k/(N−1), окно W = 0.95 · lim
    (этап 14: от темпа не зависит, tempo не нужен). Сила (START + (END − START) · x) · fol[k]. xs — свои x (этап 20)."""
    time_pct, shape, vs, ve = st
    out = []
    for k in range(n):
        x = xs[k] if xs else k / (n - 1) if n > 1 else 0.0
        w = S.WINDOW * float(lim)
        off = min(time_pct / 100.0 * w * x ** (2 ** (shape / 100.0)), w)
        out.append((off, vel_of(vs + (ve - vs) * x, fol[k])))
    return out


def gen_voice(voice, root, ivs, drop=0):
    """Раскладка: тоника (0..11), интервалы → высоты без повторов. PIANO — от 48 + тоника, с октавой, до 6 нот.
    GTR — 6 струн: бас-тоника на одной из трёх нижних струн ладом 0..3 (иначе — самым низким), выше по струне
    нота аккорда в окне ладов около баса: сначала новый звук, затем ниже лад."""
    out = []
    def push(n):
        if n not in out: out.append(n)
    if voice in (2, 3):         # этап 27: PWR / PWR2 — тоника на нижней (E или D в Drop D) или A, где лад меньше
        low = S.DROP_LO if drop else S.GTR_TUNING[0]
        fe, fa = (root - low) % 12, (root - S.GTR_TUNING[1]) % 12
        base = low + fe if fe <= fa else S.GTR_TUNING[1] + fa
        return [base, base + 7, base + 12][:3 if voice == 2 else 2]
    if voice == 1:
        for i in ivs + [12]:
            if len(out) < 6: push(48 + root + i)
        return out
    pcs = {(root + i) % 12 for i in ivs}
    frets = [(s, (root - S.GTR_TUNING[s]) % 12) for s in range(3)]
    low = [x for x in frets if x[1] <= 3]
    bs, fb = low[0] if low else min(frets, key=lambda x: (x[1], x[0]))
    lo, hi = max(0, fb - 1), max(fb, 1) + 3
    push(S.GTR_TUNING[bs] + fb); have = {root}
    for s in range(bs + 1, 6):
        cand = [((10 if (S.GTR_TUNING[s] + f) % 12 in have else 0) + f, S.GTR_TUNING[s] + f)
                for f in range(lo, hi + 1) if (S.GTR_TUNING[s] + f) % 12 in pcs]
        if cand:
            n = min(cand)[1]; push(n); have.add(n % 12)
    return out


def gen_octave(voice, key, keys, drop=0):
    """Октава клавиши (этап 17): 48-59 — как есть, каждая октава — ±12; аккорд целиком в GTR 40-86 / PIANO 0-127,
    иначе — ближайшая к нужной октава, где помещается."""
    lo, hi = (S.GTR_RANGE if voice != 1 else (0, 127))
    if drop and voice in (2, 3): lo = S.DROP_LO
    want = key // 12 - 4
    fit = [d for d in range(-11, 12) if min(keys) + 12 * d >= lo and max(keys) + 12 * d <= hi]
    if not fit: return keys
    d = min(fit, key=lambda d: abs(d - want))
    return [k + 12 * d for k in keys]


def gen_chord(params, notes):
    """Аккорд удара: notes — [(высота, велосити)] нажатых (6 последних). → [(высота, велосити)] по высоте.
    Mode TYPE / SCALE — от нижней нажатой, её велосити; Mode OFF + VOICED — звуки сыгранного от нижней, велосити
    нажатой ноты того же звука; иначе — как нажато."""
    notes = sorted(notes)
    mode, voiced = int(params[20]), params[25] >= 0.5
    if not notes or (mode == 0 and not voiced): return notes
    low, lvel = notes[0]
    if mode == 1:
        root, ivs = low % 12, list(S.CHORD_TYPES[int(params[21])][1])
    elif mode == 2:
        sc, key = S.SCALES[int(params[23])][1], int(params[22])
        deg = max(j for j in range(7) if sc[j] <= (low - key) % 12)
        ivs = [sc[(deg + o) % 7] + 12 * ((deg + o) // 7) - sc[deg] for o in (0, 2, 4)]
        root = (key + sc[deg]) % 12
    else:
        root, ivs = low % 12, sorted({(k - low) % 12 for k, _ in notes})
    keys = gen_voice(int(params[24]), root, ivs, int(params[30]))
    if mode: keys = gen_octave(int(params[24]), low, keys, int(params[30]))
    vel_of_pc = {}
    for k, v in notes: vel_of_pc.setdefault(k % 12, v)
    return sorted((k, lvel if mode else vel_of_pc[k % 12]) for k in keys)


def self_check():
    """Копия генератора против таблицы, снятой с макета v4 (tools/test/mockup_chords.h): список расхождений."""
    import re
    rows = re.findall(r'\{ (\d+), (\d+), (\d+), (\d+), (\d+), (\d+), \d+, \{ ([\d, ]+) \} \}',
                      open(os.path.join(REPO, 'tools', 'test', 'mockup_chords.h'), encoding='utf-8').read())
    bad = []
    for *head, notes in rows:
        mode, typ, key, scale, voice, note = map(int, head)
        p = {20: mode, 21: typ, 22: key, 23: scale, 24: voice, 25: 0, 30: 0}
        note = 48 + note % 12                     # у макета октава клавиши не важна; опорная октава — 48-59
        if [k for k, _ in gen_chord(p, [(note, 100)])] != sorted(set(map(int, notes.split(',')))): bad.append(head)
    return bad if rows else ['таблица не прочитана']


def simulate(quant=None, lane=None):
    """Ожидаемые ноты: список (момент note-on, высота, велосити 1..127, момент note-off, ±доли humanize, ±сила).
    quant — сэмплов на долю: вход квантуется в сэмпл, как это делает хост (режим --plugin).
    lane — пара дорожек набора (S.Lane, время дорожки); по умолчанию весь сценарий подряд (S.sequential())."""
    lane = lane or S.sequential()
    q = (lambda t: F(round(t * quant)) / quant) if quant else (lambda t: t)
    # темп на старте удара: мини-хост играет весь сценарий в S.TEMPO, Live — по карте темпа кусками по 1/4 доли
    tempo = (lambda t: F(S.TEMPO)) if quant else (lambda t: S.live_tempo_at(t, lane.tempo_points))
    params = {pid: p[3] for pid, p in S.PARAMS.items()}
    changes = sorted(((q(t), pid, v) for pid, pts in lane.lanes.items() for t, v in pts), key=lambda c: c[0])
    inputs = [(q(t),) + tuple(e) for t, *e in lane.inputs]
    times = sorted({t for t, *_ in inputs} | {t for t, *_ in changes})

    held = []                   # [(key, order, vel)] по порядку нажатия
    order = [0]
    sounding = {}               # key → индекс в notes
    notes = []                  # [on, key, vel, off]
    st = dict(running=False, next=None, grid=None, no=0, win=None, g0=None, pend=[], thru=False)
    INF = float('inf')          # сквозная нота (Thru) гаснет своим note-off

    def step():
        return S.DIVISION_LOOP[int(params[1])] / 2

    def note_on(t, key, vel, off, ht, hv):
        if key in sounding:
            notes[sounding[key]][3] = t
        sounding[key] = len(notes)
        notes.append([t, key, vel, off, ht, hv])

    def start(t, grid, no):     # шаг no рисунка текущего слота; t = grid + оттяжка swing
        gen = gen_chord(params, [(k, v) for k, _, v in held[-6:]])   # генератор: на старте удара, как параметры
        chord = [k for k, _ in gen]
        in_vel = dict(gen)
        if not chord:
            st['running'] = False; cap(t, False); return
        steps = S.slot_steps(int(params[14]))
        typ, sel, stk, od, palm = steps[no % len(steps)]
        palm = palm and typ in 'DU'                 # этап 27: ладонь — тише и короче, Legato не действует
        if palm: stk = (stk[0], stk[1], stk[2] * S.PALM_VEL, stk[3] * S.PALM_VEL)
        s = step(); n = len(chord)
        # этап 21: точки сетки — кратные полупериода в позиции транспорта; следующая — ближайшая к grid + s (ничья —
        # поздняя), дальше пропущенные, как раньше. Время сценария и есть позиция транспорта (играется подряд).
        k = math.floor(F(grid + s) / F(s) + F(1, 2)); adv = 1
        while k * s <= t: k += 1; adv += 1
        nxt = k * s
        st['running'] = True; st['no'] = no + adv
        st['grid'] = nxt
        # swing: нечётная точка сетки транспорта позже себя на Swing · полупериод / 3
        st['next'] = nxt + (F(params[15]) / 100 * s / 3 if k % 2 else 0)
        nxt = st['next']                            # предел разноса — от настоящего старта следующего удара
        if typ == '-':                              # пауза: удара нет, сетка идёт; хвост Legato — до её начала
            cap(t, False); return
        xs = None
        if od is None:
            lo, hi = 0, n
            if sel == 'L' and n > 3: hi = 3
            if sel == 'H' and n > 3: lo = n - 3
            part = chord[lo:hi]
            play = part[::-1] if typ == 'U' else part
            grp = list(range(len(play)))
        else:                   # этап 20: номера порядка — играют струны с номером > 0, по номеру; равные — вместе
            way = range(n - 1, -1, -1) if typ == 'U' else range(n)
            no = S.ord_map(od, n)               # этап 24: аккорд меньше 6 нот
            idx = [i for r in range(1, 7) for i in way if no[i] == r]
            play = [chord[i] for i in idx]
            rs = [no[i] for i in idx]
            grp = rs
            mn, mx = (rs[0], rs[-1]) if rs else (1, 1)
            xs = [r - mn for r in rs] if typ == 'X' else [(r - mn) / (mx - mn) if mx > mn else 0.0 for r in rs]
        m = len(play)
        f = params[18] / 100.0
        fol = [1 - f + f * in_vel[k] / 127.0 for k in play]
        if typ == 'X':
            lay = mute_layout(stk, m, tempo(t), nxt - t, fol, xs); gate = S.MUTE_LEN_MS / 1000.0 * float(tempo(t)) / 60.0
        else:
            lay = stroke_layout(stk, m, tempo(t), nxt - t, fol, xs); gate = params[12] * float(s)
            if palm: gate = min(gate, S.PALM_LEN_MS * (float(tempo(t)) / 60000.0))
        ht = params[26] / 100.0 * S.WINDOW * float(nxt - t)    # ±Hum T в долях: % окна удара
        st['pend'] = []
        twelve = params[28] >= 0.5          # 12 струн: копия +12, если не выше 127 и такой ноты нет в аккорде
        leg = params[29] >= 0.5 and typ != 'X' and not palm
        played = [(g, off) for g, (off, vel) in zip(grp, lay) if vel > 0]
        for g, key, (off, vel) in zip(grp, play, lay):
            if vel <= 0: continue
            on = float(t) + off
            oct = key + 12 if twelve and key + 12 <= 127 and key + 12 not in chord else None
            if leg:                         # Legato: до ближайшей ноты другой группы позже; нет — хвост открыт
                eps = 2 * float(tempo(t)) / 60 / SR     # ноты ближе 2 сэмплов — один момент (как в плагине)
                later = [o for q, o in played if q != g and o > off and o - off >= eps]
                end = float(t) + min(later) if later else INF
            else:
                end = on + gate
            st['pend'].append((on, key, vel, end, ht, params[17], oct))
        st['pend'].sort(key=lambda p: p[0])
        cap(st['pend'][0][0] if st['pend'] else float(t), params[29] >= 0.5)

    def start_point(t):         # Start: ближайшая точка сетки от начала такта, опоздание прощается до 1/32
        g = S.START_GRID[int(params[19])]
        if g is None: return t
        late = t % g
        return t - late if late <= S.LATE_FORGIVE and late <= g - late else t - late + g

    def cap(t, all_):           # Legato: note-off звучащих позже t — на t; all_ = False — только открытых хвостов
        for key, i in sounding.items():
            if (notes[i][3] > t) if all_ else (notes[i][3] == INF): notes[i][3] = t

    def stop_all():
        st['win'] = None; st['running'] = False
        if params[10] >= 0.5: st['pend'] = []
        if st['next'] is not None:      # Legato: хвост гаснет там, где начался бы следующий шаг
            nx = float(st['next'])
            cap(nx, False)
            st['pend'] = [p[:3] + ((max(nx, p[0]) if p[3] == INF else p[3]),) + p[4:] for p in st['pend']]

    def open_window(t):         # окно сбора аккорда от нажатия в t
        st['g0'] = start_point(t)
        st['win'] = max(st['g0'], t + F(params[11]) / 1000 * tempo(t) / 60)

    def sync_thru(t):           # Thru вкл/выкл в t: звучащее гаснет; держимый аккорд — насквозь или бой с t
        want = params[27] >= 0.5
        if want == st['thru']: return
        st['thru'] = want
        for key, i in list(sounding.items()):
            notes[i][3] = t
        sounding.clear()
        st['pend'] = []; st['running'] = False; st['win'] = None
        if not held: return
        if want:
            for key, _, vel in held: note_on(t, key, vel, INF, 0, 0)
        else:
            open_window(t)

    def advance(to):            # всё строго раньше to
        while True:
            cand = []
            for key, i in sounding.items():
                if notes[i][3] != INF: cand.append((float(notes[i][3]), 0, key))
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
                start(st['next'], st['grid'], st['no'])
            else:
                on, key, vel, off, ht, hv, oct = st['pend'].pop(0)
                note_on(on, key, vel, off, ht, hv)
                if oct is not None: note_on(on, oct, vel, off, ht, hv)   # копия: тот же момент, сила и длина

    for t in times + [lane.end]:
        advance(t)
        for ct, pid, v in changes:
            if ct == t: params[pid] = v
        evs = [e for e in inputs if e[0] == t]
        held_before = {k for k, _, _ in held}
        offs1 = [e for e in evs if e[1] == 'off' and e[2] in held_before]
        ons = [e for e in evs if e[1] == 'on']
        offs2 = [e for e in evs if e[1] == 'off' and e[2] not in held_before]
        released = False        # Chord Change Continue: «всё отпущено» решается после всех событий момента
        for gi, group in enumerate((offs1, ons, offs2)):
            if gi == 1: sync_thru(t)    # после note-off нот, нажатых раньше, до note-on
            for _, typ, key, vel in group:
                if typ == 'on':
                    held[:] = [h for h in held if h[0] != key]; held.append((key, order[0], vel)); order[0] += 1
                    if st['thru']:
                        note_on(t, key, vel, INF, 0, 0)
                    elif not st['running'] and st['win'] is None:
                        open_window(t)
                else:
                    held[:] = [h for h in held if h[0] != key]
                    if st['thru']:
                        if key in sounding: notes[sounding.pop(key)][3] = t
                        continue
                    if not held:
                        if params[13] >= 0.5: released = True
                        else: stop_all()
        if released and not held:
            stop_all()
    return [(float(a), k, v, float(b), ht, hv) for a, k, v, b, ht, hv in notes]


def lane_notes(lane, quant=None):
    """Модель пары, ноты переведены в исходное время (по куску, к которому относится note-on)."""
    out = []
    for a, k, v, b, ht, hv in simulate(quant, lane):
        d = float(lane.offset_at(F(a)))
        out.append((a - d, k, v, b - d, ht, hv))
    return out


def layout_check():
    """Раскладка этапа 25: ошибки S.layout_errors() и по модели — пары, переведённые в исходные такты, звучат ровно
    как весь сценарий подряд (иначе кусок тянет состояние из прошлых тактов или темп не тот), а хвост куска гаснет
    раньше чем за долю до следующего куска своей пары. Список ошибок."""
    err = list(S.layout_errors())
    if err: return err
    seq = sorted(simulate())
    got = []
    for lane in S.lanes():
        notes = simulate(None, lane)
        for (a, b, lb), nxt in zip(lane.pieces, lane.pieces[1:] + [None]):
            t0, t1 = float(S.bar(lb)), float(S.bar(lb + b - a + 1))
            mine = [n for n in notes if t0 <= n[0] < t1]
            if any(n[3] == float('inf') for n in mine): err.append(f'кусок {a}-{b}: висит нота')
            elif mine and max(n[3] for n in mine) > t1 + 1:
                err.append(f'кусок {a}-{b}: хвост дольше доли за концом куска (темп там не проверен)')
            if nxt and mine and max(n[3] for n in mine) > float(S.bar(nxt[2])) - 1:
                err.append(f'кусок {a}-{b}: хвост ближе доли к куску {nxt[0]}-{nxt[1]} своей пары')
        got += lane_notes(lane)
    have = {}                        # высота → ноты пар; сдвиг на сотни долей даёт разницу в младших битах float
    for g in got: have.setdefault(g[1], []).append(g)
    for n in seq:
        cand = [g for g in have.get(n[1], []) if abs(g[0] - n[0]) < 1e-6]
        g = cand[0] if cand else None
        if g: have[n[1]].remove(g)
        b_ = int(n[0] // 4) + 1
        if g is None: err.append(f'такт {b_}: подряд есть нота {n[1]} на {n[0] % 4 + 1:.4f}, в парах нет')
        elif abs(g[3] - n[3]) > 1e-7 or g[2] != n[2] or g[4:] != n[4:]:
            err.append(f'такт {b_}: нота {n[1]} на {n[0] % 4 + 1:.4f} в парах другая: {g[2:4]} против {n[2:4]}')
    for g in [g for gs in have.values() for g in gs]:
        err.append(f'такт {int(g[0] // 4) + 1}: в парах лишняя нота {g[1]} на {g[0] % 4 + 1:.4f}')
    return err


# ---------- запись из .als ----------

def notes_of(track):
    """Основная дорожка (Live 12 при записи кладёт копию ещё и в take lane)."""
    return notes_in(track.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events'))


def takes_of(track):
    """Дубли по порядку (при записи в луп — по одному на проход)."""
    tl = track.find('TakeLanes/TakeLanes')
    out = []
    for lane in tl if tl is not None else []:
        ev = lane.find('ClipAutomation/Events')
        if ev is not None: out.append(notes_in(ev))
    return out


def notes_in(events):
    out = []
    for clip in events.iter('MidiClip'):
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


def cc_of(track):
    """Огибающие CC клипов дорожки: контроллер ('pb' или номер CC) → [(момент, значение)] — смены значения."""
    mc = track.find('DeviceChain/MainSequencer/MidiControllers')
    ctrl = {}
    for c in mc:
        i = int(c.tag.split('.')[1])
        ctrl[c.get('Id')] = 'pb' if i == 0 else 'at' if i == 1 else i - 2
    out = {}
    ev = track.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events')
    for clip in ev.iter('MidiClip'):
        start = float(clip.find('CurrentStart').get('Value'))
        lstart = float(clip.find('Loop/LoopStart').get('Value'))
        for ce in clip.iter('ClipEnvelope'):
            k = ctrl.get(ce.find('EnvelopeTarget/PointeeId').get('Value'))
            if k is None: continue
            # точки в порядке файла; ступень Live хранит парой в один момент (старое, новое) — в момент остаётся
            # последнее значение; в списке — только смены значения
            evs = [(float(e.get('Time')), float(e.get('Value'))) for e in ce.iter('FloatEvent')]
            last = {}
            for t, v in evs: last[t] = v
            prev, seq = None, []
            for t in sorted(last):
                if last[t] != prev:
                    if t > -1e6: seq.append((start + t - lstart, last[t]))
                    prev = last[t]
            out.setdefault(k, []).extend(seq)
    return {k: sorted(v) for k, v in out.items()}


def check_cc(rec, tol_at, spb_at, bars, exp):
    """Сверка CC и колеса: exp — огибающие пары (контроллер → точки), rec — записанное, оба в исходном времени.
    Возвращает число расхождений."""
    lo, hi = (S.bar(bars[0]), S.bar(bars[1] + 1)) if bars else (0, S.bar(S.LAST_BAR + 3))
    bad, worst, nstep = 0, 0.0, 0
    for k in sorted(set(rec) - set(exp), key=str):
        if any(lo <= t < hi for t, _ in rec[k]):
            bad += 1; print(f'CC {k}: записан, а в сценарии его нет')
    for k, pts in exp.items():
        if not any(lo <= t < hi for t, _ in pts): continue
        name = 'колесо' if k == 'pb' else f'CC{k}'
        got = [(float(t), v) for t, v in rec.get(k, []) if lo - 1 <= t < hi + 1]
        lines = []
        for (ta, va), (tb, vb) in zip(pts, pts[1:]):
            ta, tb = float(ta), float(tb)
            if not lo <= tb < hi: continue
            if ta == tb and va != vb:                       # ступень: смена на vb в момент tb
                nstep += 1
                tol = tol_at(tb)
                hit = [t for t, v in got if abs(t - tb) <= tol and v == vb]
                if hit: worst = max(worst, min(abs(t - tb) for t in hit) * spb_at(tb))
                else:
                    near = [(round(t, 4), v) for t, v in got if abs(t - tb) <= 0.25]
                    lines.append(f'ступень на {tb:.3f} (такт {int(tb // 4) + 1}.{tb % 4 + 1:g}) → {vb:g}: нет; рядом {near[:4]}')
            elif tb > ta and va == vb:                      # держится: внутри других значений нет
                tol = tol_at(ta)
                other = [(round(t, 4), v) for t, v in got if ta - tol <= t < tb - tol and v != va]
                if other: lines.append(f'{ta:.3f}-{tb:.3f} ждали {va:g}, записано {other[:4]}')
            elif tb > ta:                                   # рампа: значения на линии (± блок по времени, ±1)
                d = BLOCK / spb_at(ta)
                inside = [(t, v) for t, v in got if ta + 1e-6 < t < tb - 1e-6]
                if not inside: lines.append(f'рампа {ta:.3f}-{tb:.3f}: ни одного значения')
                end = [v for t, v in got if t <= tb + tol_at(tb)]     # к концу рампы значение дошло до vb
                if not end or abs(end[-1] - vb) > 1:
                    lines.append(f'рампа {ta:.3f}-{tb:.3f}: к концу {end[-1] if end else "—"}, ждали {vb:g}')
                for t, v in inside:
                    a, b = float(S.cc_value(pts, F(max(ta, t - d)))), float(S.cc_value(pts, F(min(tb, t + d))))
                    if not min(a, b) - 1 <= v <= max(a, b) + 1:
                        lines.append(f'рампа {ta:.3f}-{tb:.3f}: на {t:.4f} значение {v:g}, ждали {a:.0f}…{b:.0f}'); break
        # после последней точки значение держится
        tl, vl = float(pts[-1][0]), pts[-1][1]
        after = [v for t, v in got if t > tl + tol_at(tl)]
        if after and any(v != vl for v in after): lines.append(f'после {tl:.3f} ждали {vl}, записано {after[:4]}')
        if lines:
            bad += len(lines); print(f'{name}: РАСХОЖДЕНИЯ'); [print('    ' + l) for l in lines[:12]]
        else:
            print(f'{name}: {len(got)} значений — ok')
    if nstep: print(f'CC: ступеней {nstep}, худшее отклонение {worst:.2f} сэмпла')
    return bad


def plugin_output(host, clap, lane, block='256'):
    """Пара (S.Lane) → мини-хост с настоящим STRUM.clap → ноты (доля дорожки, высота, длина, велосити)."""
    with tempfile.NamedTemporaryFile('wb', suffix='.strm', delete=False) as f:
        f.write(S.bank_blob()); state = f.name            # банк тестового проекта (этап 20): как ProcessorState набора
    lines = [f'tempo {S.TEMPO}', f'state {state}']
    ev = [(t, 0, f'param {float(t)!r} {pid} {float(v)!r}') for pid, pts in lane.lanes.items() for t, v in pts]
    ev += [(t, 1, f'{typ} {float(t)!r} {k} {v}') for t, typ, k, v in lane.inputs]
    lines += [l for _, _, l in sorted(ev, key=lambda e: (e[0], e[1]))]
    lines.append(f'end {float(lane.end)!r}')
    with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
        f.write(''.join(l + chr(10) for l in lines)); name = f.name
    out = subprocess.run([os.path.abspath(host), os.path.abspath(clap), '--script', name, block], capture_output=True, text=True).stdout
    os.unlink(name); os.unlink(state)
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


def bar_of(t):
    """Такт момента t; нота на сэмпл раньше тактовой черты — ещё его такт (мини-хост: в такте 70 BPM при 48000
    нецелое число сэмплов, сдвиг куска на дорожке переносит округление)."""
    return int((t + 1e-4) // 4) + 1


def match(exp, rec, tol_at, spb_at, cut=None):
    """Сверка списка нот; cut — момент обрыва записи: ноты, звучавшие в нём, могут быть короче."""
    used = [False] * len(rec)
    bad_by_bar = {}
    hum_bar = {}                                        # такт → [нот с Hum T, сдвинуто, нот с Hum V, другая сила]
    worst = 0.0
    for on, key, vel, off, ht, hv in exp:
        if cut is not None and on > cut: continue            # после обрыва записи
        best = None
        for i, (t, k, d, v) in enumerate(rec):
            if not used[i] and k == key and abs(t - on) <= tol_at(on) + ht and (best is None or abs(t - on) < abs(rec[best][0] - on)):
                best = i
        b = bar_of(on)
        if best is None:
            bad_by_bar.setdefault(b, []).append(f'нет ноты {key} на {on % 4 + 1:.4f}')
            continue
        used[best] = True
        t, k, d, v = rec[best]
        if ht or hv:
            # humanize: границы, не точные моменты. Длина — Gate от настоящего начала, но не дальше следующей
            # записанной ноты той же высоты (повтор высоты обрывает прошлую, а humanize двигает обе)
            gate = off - on
            nxt = min((r[0] for r in rec if r[1] == key and r[0] > t + 1e-9), default=None)
            if nxt is not None and nxt - t < gate: gate = nxt - t
            err_off = abs(d - gate)
            cut_here = False
            h = hum_bar.setdefault(b, [0, 0, 0, 0])
            if ht: h[0] += 1; h[1] += abs(t - on) > tol_at(on)
            if hv: h[2] += 1; h[3] += int(round(v)) != vel
        else:
            err_on, err_off = abs(t - on), abs(t + d - off)
            cut_here = cut is not None and abs(t + d - cut) <= tol_at(cut) and off > cut   # нота оборвана Stop
            worst = max(worst, err_on * spb_at(on), 0 if cut_here else err_off * spb_at(off))
        probs = []
        if err_off > tol_at(off) and not cut_here:
            probs.append(f'длина {d:.4f}, ждали {off - on:.4f}')
        got = int(round(v))
        if (abs(got - vel) > hv or not 1 <= got <= 127) if hv else got != vel:
            probs.append(f'велосити {got}, ждали {vel}' + (f' ±{hv:g}' if hv else ''))
        if probs:
            bad_by_bar.setdefault(b, []).append(f'нота {key} на {on % 4 + 1:.4f}: ' + ', '.join(probs))
        if VERBOSE:
            print(f'  такт {b:2d} доля {on % 4 + 1:7.4f} key {key:3d} vel {vel:3d} (got {v:3.0f}): '
                  f'{(t - on) * spb_at(on):+.2f} / {(t + d - off) * spb_at(off):+.2f} сэмпла')
    # humanize должен действовать: больше половины нот такта сдвинуто (и с другой силой), как в core_test сц. 25 —
    # иначе плагин без разброса прошёл бы разбор границами
    for b, (nt, mt, nv, mv) in hum_bar.items():
        if nt and mt * 2 <= nt: bad_by_bar.setdefault(b, []).append(f'Hum T не действует: сдвинуто {mt} нот из {nt}')
        if nv and mv * 2 <= nv: bad_by_bar.setdefault(b, []).append(f'Hum V не действует: другая сила у {mv} нот из {nv}')
    extra = [rec[i] for i in range(len(rec)) if not used[i]]
    for t, k, d, v in extra:
        bad_by_bar.setdefault(bar_of(t), []).append(f'лишняя нота {k} на {t % 4 + 1:.4f} (длина {d:.4f})')
    zero = [r for r in rec if r[2] <= 1e-9]
    for t, k, d, v in zero:
        bad_by_bar.setdefault(bar_of(t), []).append(f'нота {k} нулевой длины на {t % 4 + 1:.4f}')
    return bad_by_bar, worst


def main():
    bad = self_check()
    if bad:
        print(f'копия генератора аккордов расходится с макетом v4: {bad[:5]}'); return 1
    bad = layout_check()
    if bad:
        print('раскладка этапа 25 (LAYOUT в tools/live_scenario.py) не сходится с полным сценарием:')
        for line in bad[:20]: print('    ' + line)
        return 1
    lanes = S.lanes()
    if PLUGIN:
        print(f'мини-хост: {" ".join(PLUGIN)}, пар {len(lanes)}')
    else:
        root = ET.fromstring(gzip.open(path).read())
        tracks = {t.find('Name/EffectiveName').get('Value'): t for t in root.find('LiveSet/Tracks')}
        missing = [f'Запись {lane.name}' for lane in lanes if f'Запись {lane.name}' not in tracks]
        if missing:
            print(f'в наборе нет дорожек {missing}: набор старый? python tools/make_live_test.py'); return 2
        print(f'файл: {path}, пар {len(lanes)}')
    spb = SR * 60 / S.TEMPO
    tol_samples = 1 if PLUGIN else TOL_SAMPLES
    # всё ниже — в исходном времени сценария (номера тактов — имена): пара переводится туда своим сдвигом куска
    steps = [float(t) for t in S.tempo_steps()]
    ramps = [(float(a), float(b)) for (a, va), (b, vb) in zip(S.TEMPO_POINTS, S.TEMPO_POINTS[1:]) if b > a and va != vb]

    def spb_at(t):
        return spb if PLUGIN else SR * 60 / float(S.tempo_at(F(t)))

    # Live меняет темп автоматизации только на границах шестнадцатых (журнал этапа 2, docs/DECISIONS.md): на
    # шестнадцатой со ступенью — средний темп, рампа — ступеньками. Темп сменился внутри блока — плагин узнаёт
    # об этом в следующем блоке, отсюда допуск в блок от границы шестнадцатой до ступени. Рампа — блок целиком
    # (точность лучше блока в этап 2 не входит).
    zones = [(math.floor(st * 4) / 4, math.ceil(st * 4) / 4) for st in steps]

    def tol_at(t):
        s_ = spb_at(t)
        if not PLUGIN and (any(a - BLOCK / s_ - 1e-9 <= t <= b + BLOCK / s_ + 1e-9 for a, b in zones)
                           or any(a <= t <= b for a, b in ramps)):
            return (BLOCK + tol_samples + 1e-6) / s_
        return (tol_samples + 1e-6) / s_
    tol = tol_at(0)
    inb = (lambda t: S.bar(BARS[0]) - tol <= t < S.bar(BARS[1] + 1) - tol) if BARS else (lambda t: True)
    print(f'частота {SR:.0f}, допуск {tol_samples} сэмпла, у ступени и на рампе — блок {BLOCK}'
          + (f'; только такты {BARS[0]}-{BARS[1]}' if BARS else ''))
    L0, L1 = float(S.LOOP[0]), float(S.LOOP[1])
    bad_by_bar, worst, all_exp, n_rec, total, loop_ok = {}, 0.0, [], 0, 0, True
    for lane in lanes:
        if PLUGIN:
            rec = plugin_output(PLUGIN[0], PLUGIN[1], lane, *PLUGIN[2:]); takes = []
            # против той же формулы с тем же округлением, что в плагине: вход квантован, выход — ceil; допуск 1 сэмпл
            spb_q = F(int(SR) * 60, S.TEMPO)
            ce = lambda t: math.ceil(t * spb) / spb
            exp = [(ce(a), k, v, ce(b), ht, hv) for a, k, v, b, ht, hv in simulate(spb_q, lane)]
        else:
            tr = tracks[f'Запись {lane.name}']
            rec, takes, rec_cc = notes_of(tr), takes_of(tr), cc_of(tr)
            exp = simulate(None, lane)                        # против идеальных долей клипа
        if not BARS and rec:                                  # руками запись могла начаться позже такта 1
            exp = [e for e in exp if e[0] >= rec[0][0] - tol]
        sh = lambda t: float(lane.offset_at(F(t)))
        exp = [e for e in ((a - sh(a), k, v, b - sh(a), ht, hv) for a, k, v, b, ht, hv in exp) if inb(e[0])]
        rec = [r for r in ((t - sh(t), k, d, v) for t, k, d, v in rec) if inb(r[0])]
        takes = [[(t - sh(t), k, d, v) for t, k, d, v in take] for take in takes]
        n_rec += len(rec)
        if not exp and not rec: continue
        print(f'пара «{lane.name}»: ждём {len(exp)}, записано {len(rec)}')
        has_loop = any(a <= S.LOOP[0] // 4 + 1 <= b for a, b, _ in lane.pieces)
        loop_in = has_loop and (not BARS or (S.bar(BARS[0]) < L1 and L0 < S.bar(BARS[1] + 1)))
        loop_takes = [] if PLUGIN or not loop_in else [t for t in takes if any(L0 - 1e-9 <= n[0] < L1 for n in t)]
        if len(loop_takes) >= 2:                            # луп прокручивался: основная дорожка — до лупа
            exp_main = [e for e in exp if e[0] < L0 - tol]
            rec = [r for r in rec if r[0] < L0 - tol]
        else:
            exp_main = exp
        bad, w = match(exp_main, rec, tol_at, spb_at)
        worst = max(worst, w)
        for b_, lines in bad.items(): bad_by_bar.setdefault(b_, []).extend(lines)
        if len(loop_takes) >= 2:
            exp_loop = [e for e in exp if L0 - tol <= e[0] < L1]
            full = 0
            for i, take in enumerate(loop_takes, 1):
                tk = [r for r in take if L0 - tol <= r[0] < L1]
                stop = max(r[0] + r[2] for r in tk)          # конец дубля: конец лупа (Live режет дубль по скобке) или Stop
                bad, w = match(exp_loop, tk, tol_at, spb_at, cut=stop)
                n = sum(len(v) for v in bad.values())
                cut = [e for e in exp_loop if e[0] > stop + tol]
                if n == 0 and not cut:
                    full += 1; worst = max(worst, w); print(f'луп, дубль {i}: {len(tk)} нот из {len(exp_loop)} — ok')
                elif n == 0 and i == len(loop_takes):
                    print(f'луп, дубль {i}: оборван Stop на {stop % 4 + 1:.3f} доле такта {int(stop // 4) + 1}, '
                          f'до обрыва всё совпало')
                else:
                    loop_ok = False
                    print(f'луп, дубль {i}: РАСХОЖДЕНИЯ')
                    for b_, lines in sorted(bad.items()):
                        for line in lines[:12]: print(f'    такт {b_}: {line}')
            if full < 2:
                loop_ok = False; print(f'луп: полных проходов {full}, нужно не меньше 2')
        all_exp += exp_main
        envs = {ctrl: pts for cb, ctrl, pts in S.CC_ENVS if any(a <= cb <= b for a, b, _ in lane.pieces)}
        if not PLUGIN and (envs or rec_cc):                 # мини-хост сценария CC не играет (их проверяет clap_host)
            got_cc = {k: [(t - sh(t), v) for t, v in pts] for k, pts in rec_cc.items()}
            exp_cc = {k: v for k, v in S.cc_events().items() if k in envs}
            total += check_cc(got_cc, tol_at, spb_at, BARS, exp_cc)
    if not n_rec:
        print('на дорожках «Запись …» ничего не записано'); return 2
    bars = range(BARS[0], BARS[1] + 1) if BARS else range(1, S.LAST_BAR + 3)
    for b in sorted(set(bars) | set(bad_by_bar)):
        n = sum(1 for e in all_exp if bar_of(e[0]) == b)
        if b in bad_by_bar:
            print(f'такт {b:2d}: {n:3d} нот — РАСХОЖДЕНИЯ:')
            for line in bad_by_bar[b][:12]: print('    ' + line)
        elif n:
            print(f'такт {b:2d}: {n:3d} нот — ok')
    print(f'худшее отклонение: {worst:.2f} сэмпла')
    total += sum(len(v) for v in bad_by_bar.values())
    if not loop_ok: total += 1
    print('ИТОГ:', 'всё совпало' if total == 0 else f'расхождений {total}')
    return 0 if total == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
