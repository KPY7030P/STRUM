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


TEMPO = 70           # такты 1-24 (тест 1 спецификации)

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

# Ленты автоматизации STRUM: id → [(момент, значение)], значение действует с момента (ступенька).
# До первой точки — дефолт. После такта 24 — назад к дефолту.
LANES = {
    1: [(bar(1), 1), (bar(3), 2), (bar(5), 1)] + [(bar(7 + i), i) for i in range(7)] +
       [(bar(15), 3), (bar(19), 2), (bar(21), 1), (bar(23), 2), (bar(23, 3), 3), (bar(25), 2)],
    10: [(bar(6), 0), (bar(7), 1)],
    12: [(bar(15), 4), (bar(17), 1)],
    2: [(bar(21), -100), (bar(21, 3), 0), (bar(22), 50), (bar(22, 3), 100), (bar(23), 80)],
}

LAST_BAR = 24        # проверка записи — до конца такта 24 плюс хвост Gate


def input_events():
    """Ноты дорожки 1 на таймлайне: (момент, 'on'/'off', высота, велосити)."""
    ev = []
    for start_bar, _, _, notes in CLIPS:
        t0 = bar(start_bar)
        for k, s, d, v in notes:
            ev.append((t0 + s, 'on', k, v))
            ev.append((t0 + s + d, 'off', k, 0))
    return sorted(ev, key=lambda e: e[0])
