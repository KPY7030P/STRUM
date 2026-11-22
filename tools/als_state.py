"""Что STRUM хранит в наборе Live (.als): состояние плагина против значений Live и автоматизации.

    python tools/als_state.py A.als [B.als ...]

Для каждого параметра: значение в состоянии плагина (ProcessorState, блок PARAMS), значение Live без автоматизации
(Manual, переведено в настоящие единицы) и значение огибающей в позиции курсора набора (CurrentTime), если параметр
автоматизирован. Ниже — шаги рисунков, отличающиеся между файлами. Несколько файлов — столбцы рядом: так видно, что
поменялось между сохранениями. Live кладёт прежнюю версию набора в Backup/ рядом при каждом сохранении.

Как читать (опыт расследования, ROADMAP «Парковка»): после открытия набора не автоматизированный параметр берёт
значение из состояния; автоматизированный при игре — из огибающей, ни состояние, ни Manual его не держат.
"""
import gzip
import re
import struct
import sys

sys.stdout.reconfigure(encoding='utf-8')

# Диапазоны параметров (src/params.c): Live хранит Manual и огибающие нормированными 0..1.
RANGES = {1: (0, 6), 10: (0, 1), 11: (0, 50), 12: (0.05, 4), 13: (0, 1), 14: (0, 7), 15: (0, 100), 17: (0, 40),
          18: (0, 100), 19: (0, 4), 20: (0, 2), 21: (0, 10), 22: (0, 11), 23: (0, 1), 24: (0, 1), 25: (0, 1),
          26: (0, 20), 16: (0, 30)}  # 16 — Hum T в мс до этапа 14
TYPES = 'DUXR'


def real(pid, n):
    lo, hi = RANGES.get(pid, (0, 1))
    return lo + n * (hi - lo)


def blocks(blob):
    at = 8
    while at + 8 <= len(blob):
        t, ln = struct.unpack_from('<II', blob, at)
        yield t, blob[at + 8:at + 8 + ln]
        at += 8 + ln


def read(path):
    x = gzip.open(path).read().decode('utf8', 'replace')
    dev = next((m.start() for m in re.finditer(r'<PluginDevice Id="\d+">', x)
                if 'STRUM' in x[m.start():x.find('</PluginDevice>', m.start())]), -1)
    if dev < 0:
        sys.exit(f'{path}: нет устройства STRUM')
    seg = x[dev:x.find('</PluginDevice>', dev)]
    names, manual, target = {}, {}, {}
    for m in re.finditer(r'<ParameterName Value="([^"]*)" />\s*<ParameterId Value="(-?\d+)" />.*?'
                         r'<Manual Value="([^"]*)" />.*?<AutomationTarget Id="(\d+)"', seg, re.S):
        pid = int(m.group(2))
        names[pid], manual[pid], target[m.group(4)] = m.group(1), float(m.group(3)), pid
    ps = re.search(r'<ProcessorState>(.*?)</ProcessorState>', seg, re.S)
    blob = bytes.fromhex(re.sub(r'\s', '', ps.group(1))) if ps else b''
    state, bank = {}, {}
    if blob[:4] == b'STRM':
        for t, d in blocks(blob):
            if t == 1:
                for k in range(struct.unpack_from('<I', d)[0]):
                    pid, v = struct.unpack_from('<Id', d, 4 + 12 * k)
                    state[pid] = v
            elif t == 3:
                o = 4
                for s in range(struct.unpack_from('<I', d)[0]):
                    ln, nk = struct.unpack_from('<II', d, o)
                    o += 8
                    steps = []
                    for _ in range(nk):
                        np_ = struct.unpack_from('<I', d, o)[0]
                        o += 4
                        steps.append({f: round(v, 2) for f, v in (struct.unpack_from('<Id', d, o + 12 * i)
                                                                  for i in range(np_))})
                        o += 12 * np_
                    bank[s] = (ln, steps)
    now = float(re.search(r'<CurrentTime Value="([^"]*)"', x).group(1))
    env = {}
    for m in re.finditer(r'<AutomationEnvelope Id="\d+">(.*?)</AutomationEnvelope>', x, re.S):
        pid = target.get(re.search(r'<PointeeId Value="(\d+)"', m.group(1)).group(1))
        if pid is None:
            continue
        val = None
        for t, v in re.findall(r'<FloatEvent Id="\d+" Time="([^"]*)" Value="([^"]*)"', m.group(1)):
            if float(t) <= now:
                val = float(v)
        env[pid] = val
    return dict(path=path, names=names, manual=manual, state=state, bank=bank, env=env, now=now, size=len(blob))


def main(paths):
    fs = [read(p) for p in paths]
    for i, f in enumerate(fs):
        print(f'[{i + 1}] {f["path"]}: состояние {f["size"]} байт, курсор {f["now"]:.2f} доли')
    print('\nid  параметр         ' + ' | '.join(f'[{i + 1}] state   Live  огиб.' for i in range(len(fs))))
    ids = sorted(set().union(*(set(f['state']) | {k for k in f['manual'] if k >= 0} for f in fs)))
    for pid in ids:
        nm = next((f['names'][pid] for f in fs if pid in f['names']), '')
        cells = []
        for f in fs:
            st = f['state'].get(pid)
            mn = real(pid, f['manual'][pid]) if pid in f['manual'] else None
            ev = f['env'].get(pid)
            ev = real(pid, ev) if ev is not None else None
            cells.append(' '.join('     -' if v is None else f'{v:6.2f}' for v in (st, mn, ev)))
        flag = '' if len({c for c in cells}) == 1 else '  *'
        print(f'{pid:3} {nm[:16]:16} ' + ' | '.join(cells) + flag)
    print('\nрисунки (шаг: тип, поля 2.. как в state.h):')
    same = True
    for s in range(8):
        rows = [f['bank'].get(s) for f in fs]
        if all(r == rows[0] for r in rows):
            continue
        same = False
        print(f' слот {s + 1}: длина {[r[0] if r else None for r in rows]}')
        for k in range(16):
            st = [r[1][k] if r and k < len(r[1]) else None for r in rows]
            if any(x != st[0] for x in st):
                print(f'   шаг {k + 1:2}: ' + ' | '.join(
                    '-' if x is None else TYPES[int(x.get(1, 3))] + str({f: v for f, v in x.items() if f != 1})
                    for x in st))
    if same:
        print(' одинаковые' if len(fs) > 1 else ' (сравнивать с другим файлом)')


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])
