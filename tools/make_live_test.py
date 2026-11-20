"""Единственный тестовый проект Live для проверки STRUM.

    python tools/make_live_test.py                       # (пере)создать проект
    python tools/make_live_test.py --template-from X.als # один раз: взять шаблон VST3-устройства из набора X

Пишет live/STRUM Test Project/STRUM Test.als и «КАК ПОЛЬЗОВАТЬСЯ.txt». Проект ОДИН: новые сценарии
проверки добавляются сюда (раздел СЦЕНАРИИ + строки в GUIDE_RU), файл перезаписывается.
Перед запуском закрыть проект в Live: ручные правки в нём будут потеряны.

Откуда что берётся:
  * основа набора, MIDI-дорожка и Drift — демо-проект Live 12 Suite (только чтение);
  * VST3-устройство — live/templates/vst3_plugin_device.xml (вынут из набора с плагином на clap-wrapper,
    параметры и состояние вычищены); Uid считается из CLAP id так же, как это делает clap-wrapper.
"""
import copy, gzip, os, re, struct, sys, uuid
import xml.etree.ElementTree as ET

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEMO = (r'C:\ProgramData\Ableton\.Live 12 Suite_updated\Resources\Core Library\Lessons\Demo Songs'
        r'\Chuck Sutton - Patience (Live 12 Suite Demo).als')
TEMPLATE = os.path.join(REPO, 'live', 'templates', 'vst3_plugin_device.xml')
OUT_DIR = os.path.join(REPO, 'live', 'STRUM Test Project')
OUT = os.path.join(OUT_DIR, 'STRUM Test.als')

# Плагин, который проверяем (сейчас пробник; потом сюда встанет сам STRUM)
PLUGIN_NAME = 'STRUM Probe'
PLUGIN_CLAP_ID = 'com.trojan247.strum.probe'
PLUGIN_AUDIO_OUTS = 1

BAR = 4.0  # долей в такте 4/4


def vst3_uid_fields(clap_id):
    """clap-wrapper: TUID = UUIDv5(DNS, clap id); Live хранит 16 байт как 4 int32 big-endian."""
    return struct.unpack('>4i', uuid.uuid5(uuid.NAMESPACE_DNS, clap_id).bytes)


def extract_template(src):
    root = ET.fromstring(gzip.open(src).read())
    pd = next(d for d in root.iter('PluginDevice') if d.find('PluginDesc/Vst3PluginInfo') is not None)
    pl = pd.find('ParameterList')
    for c in list(pl): pl.remove(c)
    info = pd.find('PluginDesc/Vst3PluginInfo')
    preset = info.find('Preset/Vst3Preset')
    preset.find('ProcessorState').text = None
    preset.find('ControllerState').text = None
    ps = preset.find('ParameterSettings')
    for c in list(ps): ps.remove(c)
    lpr = pd.find('LastPresetRef/Value')
    for c in list(lpr): lpr.remove(c)
    os.makedirs(os.path.dirname(TEMPLATE), exist_ok=True)
    ET.ElementTree(pd).write(TEMPLATE, encoding='UTF-8', xml_declaration=True)
    print('template:', TEMPLATE)


if len(sys.argv) == 3 and sys.argv[1] == '--template-from':
    extract_template(sys.argv[2])
    sys.exit(0)

root = ET.fromstring(gzip.open(DEMO).read())
ls = root.find('LiveSet')
tracks = ls.find('Tracks')
all_tracks = list(tracks)
by_name = {t.find('Name/EffectiveName').get('Value'): t for t in all_tracks}
returns = [t for t in all_tracks if t.tag == 'ReturnTrack']
drift_src = by_name['Coffee Leaf']            # MIDI-дорожка с Drift

next_ptr = int(ls.find('NextPointeeId').get('Value'))
GLOBAL = re.compile(r'.*(Target|Pointee)$|ControllerTargets\.\d+$')


def renumber(el):
    global next_ptr
    for e in el.iter():
        if e.get('Id') is not None and GLOBAL.match(e.tag):
            e.set('Id', str(next_ptr)); next_ptr += 1
        if e.tag == 'LomId' and e.get('Value'):
            e.set('Value', '0')


def clear(t):
    ev = t.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events')
    for c in list(ev): ev.remove(c)
    envs = t.find('AutomationEnvelopes/Envelopes')
    for c in list(envs): envs.remove(c)
    for slot in t.findall('DeviceChain/MainSequencer/ClipSlotList/ClipSlot'):
        v = slot.find('ClipSlot/Value')
        for c in list(v): v.remove(c)
    tl = t.find('TakeLanes/TakeLanes')
    if tl is not None:
        for c in list(tl): tl.remove(c)


def set_name(t, name):
    t.find('Name/EffectiveName').set('Value', name)
    t.find('Name/UserName').set('Value', name)


def set_routing(t, which, target, upper, lower=''):
    r = t.find(f'DeviceChain/{which}')
    r.find('Target').set('Value', target)
    r.find('UpperDisplayString').set('Value', upper)
    r.find('LowerDisplayString').set('Value', lower)


def set_arm_monitor(t, armed, monitor):  # monitor: 0 In, 1 Auto, 2 Off
    t.find('DeviceChain/MainSequencer/Recorder/IsArmed').set('Value', 'true' if armed else 'false')
    t.find('DeviceChain/MainSequencer/MonitoringEnum').set('Value', str(monitor))


tmpl_clip = copy.deepcopy(drift_src.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events/MidiClip'))


def add_clip(t, name, start, length, notes, color):
    """notes: (pitch, time from clip start, duration, velocity)."""
    c = copy.deepcopy(tmpl_clip)
    events = t.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events')
    c.set('Id', str(len(events))); c.set('Time', str(start))
    c.find('CurrentStart').set('Value', str(start))
    c.find('CurrentEnd').set('Value', str(start + length))
    lp = c.find('Loop')
    for tag, v in (('LoopStart', 0), ('LoopEnd', length), ('OutMarker', length),
                   ('HiddenLoopStart', 0), ('HiddenLoopEnd', length), ('StartRelative', 0)):
        lp.find(tag).set('Value', str(v))
    lp.find('LoopOn').set('Value', 'false')
    c.find('Name').set('Value', name)
    c.find('Color').set('Value', str(color))
    c.find('ScrollerTimePreserver/RightTime').set('Value', str(length))
    c.find('TimeSelection/OtherTime').set('Value', str(length))
    env = c.find('Envelopes/Envelopes')
    if env is not None:
        for e in list(env): env.remove(e)
    kts = c.find('Notes/KeyTracks')
    for k in list(kts): kts.remove(k)
    pa = c.find('Notes/PerNoteEventStore/EventLists')
    if pa is not None:
        for e in list(pa): pa.remove(e)
    nid = 1
    for i, pitch in enumerate(sorted({n[0] for n in notes})):
        kt = ET.SubElement(kts, 'KeyTrack', Id=str(i))
        ns = ET.SubElement(kt, 'Notes')
        for p, s, d, v in sorted(notes, key=lambda n: n[1]):
            if p == pitch:
                ET.SubElement(ns, 'MidiNoteEvent', Time=str(s), Duration=str(d), Velocity=str(v),
                              OffVelocity='64', NoteId=str(nid))
                nid += 1
        ET.SubElement(kt, 'MidiKey', Value=str(pitch))
    c.find('Notes/NoteIdGenerator/NextId').set('Value', str(nid))
    events.append(c)


def automate_steps(envs_parent, pointee, initial, steps):
    """Ступенчатая автоматизация: steps = (time, value)."""
    envs = envs_parent.find('AutomationEnvelopes/Envelopes')
    env = ET.SubElement(envs, 'AutomationEnvelope', Id=str(len(envs)))
    ET.SubElement(ET.SubElement(env, 'EnvelopeTarget'), 'PointeeId', Value=str(pointee))
    auto = ET.SubElement(env, 'Automation')
    ev = ET.SubElement(auto, 'Events')
    n = 0
    ET.SubElement(ev, 'FloatEvent', Id=str(n), Time='-63072000', Value=repr(float(initial))); n += 1
    prev = initial
    for time, value in steps:
        ET.SubElement(ev, 'FloatEvent', Id=str(n), Time=repr(float(time)), Value=repr(float(prev))); n += 1
        ET.SubElement(ev, 'FloatEvent', Id=str(n), Time=repr(float(time)), Value=repr(float(value))); n += 1
        prev = value
    tv = ET.SubElement(auto, 'AutomationTransformViewState')
    ET.SubElement(tv, 'IsTransformPending', Value='false')
    ET.SubElement(tv, 'TimeAndValueTransforms')


tid = max(int(t.get('Id')) for t in all_tracks) + 1

# ---------- дорожка 1: плагин ----------
plug_t = copy.deepcopy(drift_src); plug_t.set('Id', str(tid)); tid += 1
clear(plug_t)
devs = plug_t.find('DeviceChain/DeviceChain/Devices')
for d in list(devs): devs.remove(d)
plugin = ET.parse(TEMPLATE).getroot()
plugin.set('Id', '0')
info = plugin.find('PluginDesc/Vst3PluginInfo')
info.find('Name').set('Value', PLUGIN_NAME)
info.find('NumAudioInputs').set('Value', '0')
info.find('NumAudioOutputs').set('Value', str(PLUGIN_AUDIO_OUTS))
for uid in (info.find('Uid'), info.find('Preset/Vst3Preset/Uid')):
    for i, v in enumerate(vst3_uid_fields(PLUGIN_CLAP_ID)):
        uid.find(f'Fields.{i}').set('Value', str(v))
plugin.find('UserName').set('Value', '')
for e in plugin.iter('BrowserContentPath'):   # откуда устройство перетащили в браузере (чужой плагин)
    e.set('Value', '')
for sc in plugin.iter('SideChain'):
    sc.find('OnOff/Manual').set('Value', 'false')
devs.append(plugin)
renumber(plug_t)
set_name(plug_t, PLUGIN_NAME)
plug_t.find('Color').set('Value', '13')
set_routing(plug_t, 'MidiInputRouting', 'MidiIn/External.All/-1', 'Ext: All Ins')
# Arm выключен: иначе запись с таймлайна перезапишет клипы-сценарии. Для игры с клавиатуры армить вручную.
set_arm_monitor(plug_t, False, 1)

# ---------- дорожка 2: Drift, MIDI From = дорожка 1 / плагин ----------
synth_t = copy.deepcopy(drift_src); synth_t.set('Id', str(tid)); tid += 1
clear(synth_t)
devs = synth_t.find('DeviceChain/DeviceChain/Devices')
for d in list(devs):
    if d.tag != 'Drift': devs.remove(d)
renumber(synth_t)
set_name(synth_t, 'Звук (Drift)')
synth_t.find('Color').set('Value', '26')
# MIDI-выход устройства: MidiIn/Track.<дорожка>/DeviceOut.<Id устройства>.<канал, -1 = все>
# (снято с проекта, сохранённого Live 12.3, 2026-11-21)
PLUG_OUT = f'MidiIn/Track.{plug_t.get("Id")}/DeviceOut.{plugin.get("Id")}.-1'
set_routing(synth_t, 'MidiInputRouting', PLUG_OUT, PLUGIN_NAME, PLUGIN_NAME)
set_arm_monitor(synth_t, False, 0)

# ---------- дорожка 3: запись MIDI-выхода плагина (без инструмента) ----------
rec_t = copy.deepcopy(drift_src); rec_t.set('Id', str(tid)); tid += 1
clear(rec_t)
devs = rec_t.find('DeviceChain/DeviceChain/Devices')
for d in list(devs): devs.remove(d)
renumber(rec_t)
set_name(rec_t, 'Запись выхода')
rec_t.find('Color').set('Value', '2')
set_routing(rec_t, 'MidiInputRouting', PLUG_OUT, PLUGIN_NAME, PLUGIN_NAME)
set_arm_monitor(rec_t, True, 1)

# ---------- СЦЕНАРИИ (таймлайн, такты от 1) ----------
def bar(n): return (n - 1) * BAR

C = 13
add_clip(plug_t, '1 одиночные ноты (эхо +12 через 1/8)', bar(1), 2 * BAR,
         [(60, 0, 0.5, 100), (62, 1, 0.5, 100), (64, 2, 0.5, 100), (65, 3, 0.5, 100), (60, 4, 2, 100)], C)
add_clip(plug_t, '2 аккорд 5 нот на такт (тест 1 спецификации)', bar(3), 2 * BAR,
         [(p, 0, 4, 100) for p in (48, 52, 55, 60, 64)], C)
add_clip(plug_t, '3 шестнадцатые (эхо на границах блоков)', bar(5), 2 * BAR,
         [(60 + (i % 8), i * 0.25, 0.2, 90) for i in range(32)], C)
add_clip(plug_t, '4 те же ноты на 60 BPM (эхо вдвое позже)', bar(7), 2 * BAR,
         [(60, 0, 0.5, 100), (62, 1, 0.5, 100), (64, 2, 0.5, 100), (65, 3, 0.5, 100), (60, 4, 2, 100)], C)
add_clip(plug_t, '5 нота, обрыв стопом (жать Stop на 10.1)', bar(9), BAR,
         [(60, 3.75, 0.25, 100)], C)

# Темп: 120, с такта 7 — 60, с такта 9 — снова 120
main = ls.find('MainTrack')
for c in list(main.find('AutomationEnvelopes/Envelopes')): main.find('AutomationEnvelopes/Envelopes').remove(c)
tempo = main.find('DeviceChain/Mixer/Tempo')
tempo.find('Manual').set('Value', '120')
automate_steps(main, tempo.find('AutomationTarget').get('Id'), 120, [(bar(7), 60), (bar(9), 120)])

# Локаторы и сцены демо не нужны
for c in list(ls.find('Locators/Locators')): ls.find('Locators/Locators').remove(c)
for sc in ls.find('Scenes'):
    sc.find('Name').set('Value', '')

for t in all_tracks: tracks.remove(t)
for t in [plug_t, synth_t, rec_t] + returns: tracks.append(t)
ls.find('NextPointeeId').set('Value', str(next_ptr))

# Папка «Ableton Project Info» делает каталог проектом Live: без неё Live при сохранении создаёт вложенный проект
os.makedirs(os.path.join(OUT_DIR, 'Ableton Project Info'), exist_ok=True)
with gzip.open(OUT, 'wb') as f:
    f.write(ET.tostring(root, encoding='UTF-8', xml_declaration=True))

GUIDE_RU = f'''Единственный тестовый проект для проверки STRUM в Live 12. Генерируется tools/make_live_test.py
(не править руками: при обновлении файл перезаписывается — сначала закрой его в Live).

Схема:
  «{PLUGIN_NAME}»   плагин как инструмент без звука; на ней клипы-сценарии. Arm выключен, чтобы запись
                    не стёрла клипы; поиграть с клавиатуры — включить Arm на ней.
  «Звук (Drift)»    MIDI From = «{PLUGIN_NAME}» / «{PLUGIN_NAME}», Monitor = In: слушаем выход плагина.
  «Запись выхода»   тот же MIDI From, без инструмента, Arm включён: сюда пишется всё, что выдал плагин.

Перед первым открытием: Preferences → Plug-Ins → «Use VST3 Plug-In System Folders» вкл., Rescan.

Если в MIDI From не стоит {PLUGIN_NAME}: выбрать вручную (оба поля «{PLUGIN_NAME}»), сохранить, сказать Claude.

Таймлайн (Arrangement, Tab), Play с 1-го такта:
  такты 1-2  одиночные ноты: каждая звучит + эхо на октаву выше через 1/8, длиной 1/16.
  такты 3-4  аккорд из 5 нот на такт: все 5 нот + 5 эхо через 1/8 одновременно.
  такты 5-6  шестнадцатые: эхо ровно через 2 шестнадцатых, без пропусков и дрожания.
  такты 7-8  темп 60: те же ноты, эхо через 1/8 (по времени вдвое позже, чем в тактах 1-2).
  такт 9     одна нота на 4-й доле; нажать Stop сразу после неё: эхо не должно прозвучать
             и ничего не должно зависнуть.
Зависшие ноты: удалить плагин с дорожки во время звучания — Drift должен замолчать.
Объективная проверка (главная): в Arrangement встать на такт 1, нажать запись (F9), доиграть до такта 9,
Stop, сохранить (Ctrl+S) и сказать Claude — он прочитает записанные ноты из файла и сверит эхо и тайминг.
'''
with open(os.path.join(OUT_DIR, 'КАК ПОЛЬЗОВАТЬСЯ.txt'), 'w', encoding='utf-8') as f:
    f.write(GUIDE_RU)
print('written:', OUT)
