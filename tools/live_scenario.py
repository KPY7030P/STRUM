"""Сценарии тестового проекта Live: одно место, откуда их берут make_live_test.py (строит клипы и ленты)
и check_live_recording.py (считает, что должно было прозвучать).

Время — в долях (1.0 = четверть) от начала таймлайна; такт 4/4. Значения параметров — в настоящих
единицах STRUM (как в src/params.c). Каждый этап кладёт сюда свои такты (диапазоны — docs/ROADMAP.md).
"""
from fractions import Fraction as F

BAR = 4


def bar(n, beat=1):
    """Начало такта n (от 1), доля beat (от 1): bar(19, 3) — 19.3."""
    return F((n - 1) * BAR) + F(beat) - 1


# Параметры STRUM: id → (имя, min, max, default, тип). Копия таблицы src/params.c.
PARAMS = {
    1: ('Strum Division', 0, 6, 2, 'enum'),
    2: ('Strum Curve Dn', -100, 100, 80, 'float'),
    3: ('Strum Curve Up', -100, 100, 80, 'float'),
    4: ('Vel Dn Start', 0, 127, 100, 'int'),
    5: ('Vel Dn End', 0, 127, 81, 'int'),
    6: ('Vel Up Start', 0, 127, 108, 'int'),
    7: ('Vel Up End', 0, 127, 96, 'int'),
    8: ('Vel Curve Dn', -100, 100, 0, 'float'),
    9: ('Vel Curve Up', -100, 100, 0, 'float'),
    10: ('Release Stops', 0, 1, 1, 'bool'),
    11: ('Chord Window', 0, 50, 0, 'float'),
    12: ('Gate', 0.05, 4, 1.0, 'float'),
}
DIVISION_NAMES = ['1/1', '1/2', '1/4', '1/8', '1/16', '1/4T', '1/8T']
DIVISION_LOOP = [F(4), F(2), F(1), F(1, 2), F(1, 4), F(2, 3), F(1, 3)]   # период удара вниз, доли


def normalized(pid, value):
    """Значение → 0..1, как его хранит Live для VST3 (после патча stepCount: шаг = 1/(max−min))."""
    _, lo, hi, _, _ = PARAMS[pid]
    return (float(value) - lo) / (hi - lo)


TEMPO = 70           # такты 1-24 (тест 1 спецификации); дальше — карта темпа TEMPO_POINTS

C = [48, 52, 55, 60, 64]
Fm = [53, 57, 60, 65, 69]
G = [55, 59, 62, 67, 71]
C3 = [48, 55, 60]

# Клипы дорожки 1: (такт начала, длина клипа в долях, подпись, ноты (высота, начало от клипа, длина, велосити))
CLIPS = []


def clip(start_bar, bars, name, notes):
    CLIPS.append((start_bar, bars * BAR, name, notes))


def chord(keys, start, length, vel=100):
    return [(k, F(start), F(length), vel) for k in keys]


clip(1, 2, '1-2 тест 1: 5 нот на такт, 1/2', chord(C, 0, 4))
clip(3, 2, '3-4 тест 2: 5 нот, 1 нота, 5 нот легато, 1/4', chord(C, 0, 2) + chord([55], 2, 2) + chord(C, 4, 4))
clip(5, 1, '5 тест 3: аккорд 1/16, Release Stops вкл', chord(C, 0, F(1, 4)))
clip(6, 1, '6 аккорд 1/16, Release Stops выкл', chord(C, 0, F(1, 4)))
for i, name in enumerate(DIVISION_NAMES):
    clip(7 + i, 1, f'{7 + i} Division {name}', chord(C, 0, 4))
# такт 14 — пауза
clip(15, 2, '15-16 3 ноты, 1/8, Gate 4', chord(C3, 0, 8))
clip(17, 2, '17-18 смены легато C-F-G-C, 1/8', chord(C, 0, 2) + chord(Fm, 2, 2) + chord(G, 4, 2) + chord(C, 6, 2))
clip(19, 2, '19-20 3 ноты, верхняя отпущена на 19.3, 1/4', chord([48, 55], 0, 8) + chord([60], 0, 2))
clip(21, 2, '21-22 5 нот, 1/2, Curve Dn ступенями', chord(C, 0, 8))
clip(23, 2, '23-24 5 нот, 1/4 -> 1/8 на 23.3', chord(C, 0, 8))

# ---------- этап 2: такты 25-48 (темп, луп) ----------
# 25 — тишина, темп 120 с 25.1
clip(26, 4, '26-29 5 нот, 1/4; темп 120 -> 60 на 28.2.75', chord(C, 0, 16))
# 30 — тишина
clip(31, 6, '31-36 5 нот, 1/8; рампа 60 -> 140 с 31.1 до 35.1', chord(C, 0, 24))
# 37 — тишина
clip(38, 4, '38-41 5 нот, 1/8T, Gate 0.5; темп 140, 100, 75, 133', chord(G, 0, 16))
# 42-44 — тишина, темп 120 с 43.1
clip(45, 2, '45-47.1.5 5 нот, 1/4, Gate 4 в такте 45 (луп 45-48)', chord(C, 0, F(9, 2)))
clip(47, 2, '47-48 5 нот легато, 1/4, держится через стык лупа 49.1 -> 45.1', chord(G, 0, 8))

# Ленты автоматизации STRUM: id → [(момент, значение)], значение действует с момента (ступенька).
# До первой точки — дефолт. После такта 24 — назад к дефолту.
LANES = {
    1: [(bar(1), 1), (bar(3), 2), (bar(5), 1)] + [(bar(7 + i), i) for i in range(7)] +
       [(bar(15), 3), (bar(19), 2), (bar(21), 1), (bar(23), 2), (bar(23, 3), 3), (bar(25), 2)] +
       [(bar(31), 3), (bar(37), 2), (bar(38), 6), (bar(42), 2)],
    10: [(bar(6), 0), (bar(7), 1)],
    12: [(bar(15), 4), (bar(17), 1), (bar(38), F(1, 2)), (bar(42), 1), (bar(45), 4), (bar(46), 1)],
    2: [(bar(21), -100), (bar(21, 3), 0), (bar(22), 50), (bar(22, 3), 100), (bar(23), 80)],
}

# Карта темпа: точки (момент, BPM); между точками — линейно (рампа), две точки в одном моменте — ступень.
TEMPO_POINTS = [
    (bar(1), 70), (bar(25), 70), (bar(25), 120),
    (bar(28, F(11, 4)), 120), (bar(28, F(11, 4)), 60),     # ступень посреди цикла: между ударом вверх и вниз
    (bar(31), 60), (bar(35), 140),                         # рампа под длинным аккордом
    (bar(39, F(7, 5)), 140), (bar(39, F(7, 5)), 100),      # ступени не на сетке 1/8T
    (bar(40, F(7, 5)), 100), (bar(40, F(7, 5)), 75),
    (bar(41, F(7, 5)), 75), (bar(41, F(7, 5)), 133),
    (bar(43), 133), (bar(43), 120),
]
# Луп-скобка Live: такты 45-48. Play с такта 1 доходит до 49.1 и прыгает на 45.1.
LOOP = (bar(45), bar(49))

LAST_BAR = 48        # проверка записи — до конца такта 48


def tempo_at(t):
    """Темп в момент t (после ступени в t — новый)."""
    pts = TEMPO_POINTS
    if t < pts[0][0]: return F(pts[0][1])
    for i in range(len(pts) - 1, -1, -1):
        if pts[i][0] <= t:
            if i + 1 < len(pts) and pts[i + 1][0] > pts[i][0]:
                (a, va), (b, vb) = pts[i], pts[i + 1]
                return F(va) + (F(vb) - F(va)) * (t - a) / (b - a)
            return F(pts[i][1])


def tempo_steps():
    """Моменты ступеней темпа."""
    return [a for (a, va), (b, vb) in zip(TEMPO_POINTS, TEMPO_POINTS[1:]) if a == b and va != vb]


def seconds_at(t):
    """Время от начала таймлайна до доли t, по карте темпа (рампа — интеграл 60/темп)."""
    import math
    pts, s, prev = TEMPO_POINTS, 0.0, F(0)
    segs = [(F(0), pts[0][0], pts[0][1], pts[0][1])] +            [(a, b, va, vb) for (a, va), (b, vb) in zip(pts, pts[1:]) if b > a] + [(pts[-1][0], None, pts[-1][1], pts[-1][1])]
    for a, b, va, vb in segs:
        if t <= a: break
        e = t if b is None or t < b else b
        if va == vb or b is None:
            s += float(e - a) * 60.0 / float(va)
        else:                                   # темп линейный по долям: v(x) = va + k(x − a)
            k = (vb - va) / float(b - a); v0 = float(va); v1 = v0 + k * float(e - a)
            s += 60.0 / k * math.log(v1 / v0)
    return s


def beat_at_seconds(sec):
    """Обратная к seconds_at (бисекция)."""
    lo, hi = 0.0, 1.0
    while seconds_at(F(hi)) < sec: hi *= 2
    for _ in range(80):
        mid = (lo + hi) / 2
        if seconds_at(F(mid)) < sec: lo = mid
        else: hi = mid
    return (lo + hi) / 2


def lane_value(pid, t):
    """Значение ленты в момент t (ступенька действует с момента)."""
    v = PARAMS[pid][3]
    for pt, pv in LANES.get(pid, []):
        if pt <= t: v = pv
    return v


def input_events():
    """Ноты дорожки 1 на таймлайне: (момент, 'on'/'off', высота, велосити)."""
    ev = []
    for start_bar, _, _, notes in CLIPS:
        t0 = bar(start_bar)
        for k, s, d, v in notes:
            ev.append((t0 + s, 'on', k, v))
            ev.append((t0 + s + d, 'off', k, 0))
    return sorted(ev, key=lambda e: e[0])
