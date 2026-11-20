"""Разбор записи из тестового проекта: что плагин реально выдал в Live.

    python tools/check_live_recording.py [путь к .als]

Читает клипы-сценарии с дорожки плагина и записанное на дорожке «Запись выхода», печатает ноты
по тактам и (для STRUM Probe) сверяет: на каждую исходную ноту — она сама и эхо +12 через 1/8.
Время в долях (1 доля = 1/4); 1 сэмпл при 120 BPM / 48 кГц ≈ 0.00004 доли.
"""
import gzip, os, sys
import xml.etree.ElementTree as ET

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO, 'live', 'STRUM Test Project', 'STRUM Test.als')
root = ET.fromstring(gzip.open(path).read())
tracks = {t.find('Name/EffectiveName').get('Value'): t for t in root.find('LiveSet/Tracks')}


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


plug_name = next(n for n in tracks if n not in ('Звук (Drift)', 'Запись выхода') and tracks[n].tag == 'MidiTrack')
src = notes_of(tracks[plug_name])
rec = notes_of(tracks['Запись выхода'])
print(f'файл: {path}\nисходных нот: {len(src)}, записано: {len(rec)}')
if not rec:
    print('на «Запись выхода» ничего не записано'); sys.exit(1)

used = [False] * len(rec)


def take(t, key, tol=0.02):
    best = None
    for i, (rt, rk, _, _) in enumerate(rec):
        if not used[i] and rk == key and abs(rt - t) <= tol and (best is None or abs(rt - t) < abs(rec[best][0] - t)):
            best = i
    if best is not None:
        used[best] = True
        return rec[best]
    return None


bad = 0
r0 = min(r[0] for r in rec)
for t, key, dur, vel in src:
    if t + 1e-9 < r0 - 0.01:
        continue                      # запись началась позже
    thru = take(t, key)
    echo = take(t + 0.5, key + 12) if key + 12 <= 127 else None
    bar = int(t // 4) + 1
    line = f'такт {bar:2d} доля {t % 4 + 1:6.3f} key {key:3d}: '
    line += f'насквозь {"ok %+.4f дл %.3f" % (thru[0] - t, thru[2]) if thru else "НЕТ"}; '
    line += f'эхо {"ok %+.4f дл %.3f" % (echo[0] - t - 0.5, echo[2]) if echo else "НЕТ"}'
    if not thru or not echo or abs(echo[0] - t - 0.5) > 0.002 or abs(echo[2] - 0.25) > 0.01 or abs(thru[2] - dur) > 0.01:
        line += '   <<<'; bad += 1
    print(line)
extra = [rec[i] for i in range(len(rec)) if not used[i]]
print(f'лишних нот: {len(extra)}', extra[:10])
print('ИТОГ:', 'всё совпало' if bad == 0 and not extra else f'расхождений {bad}, лишних {len(extra)}')
