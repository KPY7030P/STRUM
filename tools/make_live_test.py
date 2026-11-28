"""Единственный тестовый проект Live для проверки STRUM.

    python tools/make_live_test.py                       # (пере)создать проект
    python tools/make_live_test.py --template-from X.als # взять шаблон устройства из набора X (см. ниже)

Пишет live/STRUM Test Project/STRUM Test.als и «КАК ПОЛЬЗОВАТЬСЯ.txt». Проект ОДИН: новые сценарии
проверки добавляются сюда (раздел СЦЕНАРИИ + строки в GUIDE_RU), файл перезаписывается.
Перед запуском закрыть проект в Live: ручные правки в нём будут потеряны.

Откуда что берётся:
  * основа набора, MIDI-дорожка и Drift — демо-проект Live 12 Suite (только чтение);
  * VST3-устройство — live/templates/vst3_plugin_device.xml (вынут из набора с плагином на clap-wrapper,
    параметры и состояние вычищены); Uid считается из CLAP id так же, как это делает clap-wrapper;
  * слоты параметров STRUM (ParameterList) — по образцу слота, который сохранил сам Live 12.3; если Live
    сгенерированные ленты не примет, владелец ставит STRUM в проект, рисует руками одну ленту, сохраняет, и
    --template-from <его .als> кладёт устройство STRUM со списком параметров в live/templates/strum_device.xml —
    тогда слоты берутся оттуда;
  * клипы и ленты автоматизации — tools/live_scenario.py (его же читает check_live_recording.py).
"""
import copy, gzip, os, re, struct, sys, uuid
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import live_scenario as S

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# папка Live меняется с обновлением (.Live 12 Suite_updated ↔ Live 12 Suite): берём первую, где демо есть
DEMO_NAME = r'Resources\Core Library\Lessons\Demo Songs\Chuck Sutton - Patience (Live 12 Suite Demo).als'
DEMO = next((p for p in (os.path.join(r'C:\ProgramData\Ableton', d, DEMO_NAME)
                         for d in ('Live 12 Suite', '.Live 12 Suite_updated')) if os.path.exists(p)),
            os.path.join(r'C:\ProgramData\Ableton\Live 12 Suite', DEMO_NAME))
TEMPLATE = os.path.join(REPO, 'live', 'templates', 'vst3_plugin_device.xml')
STRUM_TEMPLATE = os.path.join(REPO, 'live', 'templates', 'strum_device.xml')
OUT_DIR = os.path.join(REPO, 'live', 'STRUM Test Project')
OUT = os.path.join(OUT_DIR, 'STRUM Test.als')

# Плагин, который проверяем
PLUGIN_NAME = 'STRUM'
PLUGIN_CLAP_ID = 'com.trojan247.strum'
PLUGIN_AUDIO_OUTS = 1

# Слот параметра VST3 в ParameterList устройства — так его пишет Live 12.3 (снято с сохранённого набора)
PARAM_SLOT = '''<PluginFloatParameter Id="0">
  <ParameterName Value="" />
  <ParameterId Value="-1" />
  <ParameterIdFlankBool Value="false" />
  <VisualIndex Value="1073741823" />
  <ParameterValue>
    <LomId Value="0" />
    <Manual Value="0" />
    <MidiControllerRange><Min Value="0" /><Max Value="1" /></MidiControllerRange>
    <AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
    <ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget>
  </ParameterValue>
  <LastUserRange><First Value="Invalid" /><Last Value="Invalid" /></LastUserRange>
  <LastInternalRange><First Value="0" /><Last Value="1" /></LastInternalRange>
</PluginFloatParameter>'''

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


def strum_uid():
    return [str(v) for v in vst3_uid_fields(PLUGIN_CLAP_ID)]


def extract_strum_device(src):
    """Устройство STRUM из набора владельца: со списком параметров, без лент и состояния."""
    root = ET.fromstring(gzip.open(src).read())
    for pd in root.iter('PluginDevice'):
        uid = pd.find('PluginDesc/Vst3PluginInfo/Uid')
        if uid is not None and [uid.find(f'Fields.{i}').get('Value') for i in range(4)] == strum_uid():
            preset = pd.find('PluginDesc/Vst3PluginInfo/Preset/Vst3Preset')
            preset.find('ProcessorState').text = None
            preset.find('ControllerState').text = None
            os.makedirs(os.path.dirname(STRUM_TEMPLATE), exist_ok=True)
            ET.ElementTree(pd).write(STRUM_TEMPLATE, encoding='UTF-8', xml_declaration=True)
            n = len([p for p in pd.find('ParameterList') if p.find('ParameterId').get('Value') != '-1'])
            print('template:', STRUM_TEMPLATE, f'(назначенных слотов параметров: {n})')
            return True
    return False


if len(sys.argv) == 3 and sys.argv[1] == '--template-from':
    if not extract_strum_device(sys.argv[2]):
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


def controller_target(t, ctrl):
    """Id цели MIDI-контроллера дорожки: ControllerTargets.0 — колесо, .1 — channel pressure, .2+n — CC n
    (в демо Live 12 у .0 значения −8192…8191)."""
    idx = 0 if ctrl == 'pb' else int(ctrl) + 2
    return t.find(f'DeviceChain/MainSequencer/MidiControllers/ControllerTargets.{idx}').get('Id')


def add_clip_envelope(env, pointee, points):
    """Огибающая клипа: points — (доля от начала клипа, значение); две точки в одном моменте — ступень."""
    ce = ET.SubElement(env, 'ClipEnvelope', Id=str(len(env)))
    ET.SubElement(ET.SubElement(ce, 'EnvelopeTarget'), 'PointeeId', Value=str(pointee))
    auto = ET.SubElement(ce, 'Automation')
    ev = ET.SubElement(auto, 'Events')
    ET.SubElement(ev, 'FloatEvent', Id='0', Time='-63072000', Value=repr(float(points[0][1])))
    for n, (time, value) in enumerate(points, 1):
        ET.SubElement(ev, 'FloatEvent', Id=str(n), Time=repr(float(time)), Value=repr(float(value)))
    tv = ET.SubElement(auto, 'AutomationTransformViewState')
    ET.SubElement(tv, 'IsTransformPending', Value='false')
    ET.SubElement(tv, 'TimeAndValueTransforms')
    ET.SubElement(ET.SubElement(ce, 'LoopSlot'), 'Value')
    sp = ET.SubElement(ce, 'ScrollerTimePreserver')
    ET.SubElement(sp, 'LeftTime', Value='0'); ET.SubElement(sp, 'RightTime', Value='0')


def add_clip(t, name, start, length, notes, color, envs=()):
    """notes: (pitch, time from clip start, duration, velocity); envs: (контроллер, точки) — огибающие CC клипа."""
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
        for ctrl, pts in envs:
            add_clip_envelope(env, controller_target(t, ctrl), [(float(a), float(v)) for a, v in pts])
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


def automate_points(envs_parent, pointee, points):
    """Лента по точкам (момент, значение): между точками линейно, две точки в одном моменте — ступень."""
    envs = envs_parent.find('AutomationEnvelopes/Envelopes')
    env = ET.SubElement(envs, 'AutomationEnvelope', Id=str(len(envs)))
    ET.SubElement(ET.SubElement(env, 'EnvelopeTarget'), 'PointeeId', Value=str(pointee))
    auto = ET.SubElement(env, 'Automation')
    ev = ET.SubElement(auto, 'Events')
    ET.SubElement(ev, 'FloatEvent', Id='0', Time='-63072000', Value=repr(float(points[0][1])))
    for n, (time, value) in enumerate(points, 1):
        ET.SubElement(ev, 'FloatEvent', Id=str(n), Time=repr(float(time)), Value=repr(float(value)))
    tv = ET.SubElement(auto, 'AutomationTransformViewState')
    ET.SubElement(tv, 'IsTransformPending', Value='false')
    ET.SubElement(tv, 'TimeAndValueTransforms')


tid = max(int(t.get('Id')) for t in all_tracks) + 1


def make_plugin():
    """Устройство STRUM: шаблон VST3, Uid из CLAP id, банк тестового проекта, слоты параметров."""
    plugin = ET.parse(STRUM_TEMPLATE if os.path.exists(STRUM_TEMPLATE) else TEMPLATE).getroot()
    plugin.set('Id', '0')
    info = plugin.find('PluginDesc/Vst3PluginInfo')
    info.find('Name').set('Value', PLUGIN_NAME)
    info.find('NumAudioInputs').set('Value', '0')
    info.find('NumAudioOutputs').set('Value', str(PLUGIN_AUDIO_OUTS))
    for uid in (info.find('Uid'), info.find('Preset/Vst3Preset/Uid')):
        for i, v in enumerate(vst3_uid_fields(PLUGIN_CLAP_ID)):
            uid.find(f'Fields.{i}').set('Value', str(v))
    plugin.find('UserName').set('Value', '')
    # Этап 20: состояние плагина — банк тестового проекта (заводской, слот 4 — перебор), hex как пишет Live
    _hex = S.bank_blob().hex().upper()
    info.find('Preset/Vst3Preset/ProcessorState').text = '\n' + '\n'.join(_hex[i:i + 80] for i in range(0, len(_hex), 80)) + '\n'
    # Слоты параметров STRUM: ParameterId = id CLAP (wrapper: VST3 id = CLAP id), Manual = значение по умолчанию 0..1
    plist = plugin.find('ParameterList')
    if not os.path.exists(STRUM_TEMPLATE):
        for c in list(plist): plist.remove(c)
        for i, (pid, (name, lo, hi, d, _)) in enumerate(S.PARAMS.items()):
            slot = ET.fromstring(PARAM_SLOT)
            slot.set('Id', str(i))
            slot.find('ParameterName').set('Value', name)
            slot.find('ParameterId').set('Value', str(pid))
            slot.find('VisualIndex').set('Value', str(i))
            slot.find('ParameterValue/Manual').set('Value', repr(S.normalized(pid, d)))
            plist.append(slot)
    for e in plugin.iter('BrowserContentPath'):   # откуда устройство перетащили в браузере (чужой плагин)
        e.set('Value', '')
    for sc in plugin.iter('SideChain'):
        sc.find('OnOff/Manual').set('Value', 'false')
    return plugin


CLIP_COLOR = 13


def make_pair(lane, color):
    """Пара этапа 25: «STRUM …» — плагин, клипы и ленты кусков сценария; «Запись …» — MIDI From = этот STRUM,
    Drift (пару слышно соло), Arm: сюда пишется выход плагина."""
    global tid
    plug_t = copy.deepcopy(drift_src); plug_t.set('Id', str(tid)); tid += 1
    clear(plug_t)
    devs = plug_t.find('DeviceChain/DeviceChain/Devices')
    for d in list(devs): devs.remove(d)
    plugin = make_plugin()
    devs.append(plugin)
    renumber(plug_t)
    name = f'{PLUGIN_NAME} {lane.name}'
    set_name(plug_t, name)
    plug_t.find('Color').set('Value', str(color))
    set_routing(plug_t, 'MidiInputRouting', 'MidiIn/External.All/-1', 'Ext: All Ins')
    # Arm выключен: иначе запись с таймлайна перезапишет клипы-сценарии. Для игры с клавиатуры армить вручную.
    set_arm_monitor(plug_t, False, 1)
    # клипы сценария на месте куска; имя клипа начинается с исходных тактов
    for start_bar, length, cname, notes, orig_bar in lane.clips:
        add_clip(plug_t, cname, float(S.bar(start_bar)), float(length),
                 [(k, float(st), float(d), v) for k, st, d, v in notes], CLIP_COLOR,
                 [(ctrl, pts) for b, ctrl, pts in S.CC_ENVS if b == orig_bar])
    # ленты STRUM: по AutomationTarget слота с нужным ParameterId; значения 0..1
    targets = {int(p.find('ParameterId').get('Value')): p.find('ParameterValue/AutomationTarget').get('Id')
               for p in plugin.find('ParameterList')}
    for pid, pts in lane.lanes.items():
        initial = S.PARAMS[pid][3]
        if pts and pts[0][0] == 0:                 # ступенька на самом такте 1 — это начальное значение
            initial, pts = pts[0][1], pts[1:]
        automate_steps(plug_t, targets[pid], S.normalized(pid, initial), [(float(t), S.normalized(pid, v)) for t, v in pts])

    rec_t = copy.deepcopy(drift_src); rec_t.set('Id', str(tid)); tid += 1
    clear(rec_t)
    devs = rec_t.find('DeviceChain/DeviceChain/Devices')
    for d in list(devs):
        if d.tag != 'Drift': devs.remove(d)
    # Пэд демо (атака 0.11 с, sustain 0.8) сливает удар в один аккорд: делаем щипок — каждая струна слышна отдельно
    drift = devs.find('Drift')
    for pn, v in (('Envelope1_Attack', 0.001), ('Envelope1_Decay', 1.0), ('Envelope1_Sustain', 0.0),
                  ('Envelope1_Release', 0.3)):
        drift.find(f'{pn}/Manual').set('Value', repr(v))
    drift.find('Global_VoiceMode').set('Value', '0')          # Poly
    renumber(rec_t)
    set_name(rec_t, f'Запись {lane.name}')
    rec_t.find('Color').set('Value', str(color))
    # MIDI-выход устройства: MidiIn/Track.<дорожка>/DeviceOut.<Id устройства>.<канал, -1 = все>
    # (снято с проекта, сохранённого Live 12.3, 2026-11-21)
    out = f'MidiIn/Track.{plug_t.get("Id")}/DeviceOut.{plugin.get("Id")}.-1'
    set_routing(rec_t, 'MidiInputRouting', out, name, PLUGIN_NAME)
    set_arm_monitor(rec_t, True, 1)                           # Arm + Auto: пишет и звучит
    check_as_live_reads(lane, plug_t, plugin)
    return [plug_t, rec_t]


def check_as_live_reads(lane, plug_t, plugin):
    """Ленты пары так, как их прочтёт Live, == ленты модели (S.Lane.lanes). Мини-хост подаёт параметры событиями и
    этого не видит; правила Live — из прогона этапа 25: (1) лента, где значение ни разу не меняется, не действует;
    (2) Manual в плагин не передаётся — плагин стартует со своего значения по умолчанию, и Live шлёт значение ленты,
    только когда оно отличается от Manual. Поэтому Manual = значение по умолчанию, а у каждой ленты есть ступень."""
    envs = {e.find('EnvelopeTarget/PointeeId').get('Value'): [(float(x.get('Time')), float(x.get('Value')))
                                                               for x in e.iter('FloatEvent')]
            for e in plug_t.find('AutomationEnvelopes/Envelopes')}
    bad = []
    for slot in plugin.find('ParameterList'):
        pid = int(slot.find('ParameterId').get('Value'))
        if pid not in S.PARAMS: continue
        dflt = S.normalized(pid, S.PARAMS[pid][3])
        if abs(float(slot.find('ParameterValue/Manual').get('Value')) - dflt) > 1e-9:
            bad.append(f'{S.PARAMS[pid][0]}: Manual не равен значению по умолчанию')
        ev = envs.get(slot.find('ParameterValue/AutomationTarget').get('Id'), [])
        if len({v for _, v in ev}) <= 1: ev = []                  # (1): постоянная лента не действует
        pts = lane.lanes.get(pid, [])
        for t in sorted({S.F(0)} | {t for t, _ in pts} | {S.bar(lb) for _, _, lb in lane.pieces}):
            want = S.normalized(pid, S.PARAMS[pid][3])
            for pt, pv in pts:
                if pt <= t: want = S.normalized(pid, pv)
            got = dflt
            for et, ev_ in ev:
                if et <= float(t) + 1e-9: got = ev_
            if abs(got - want) > 1e-9:
                bad.append(f'{S.PARAMS[pid][0]} на доле {float(t):g}: Live прочтёт {got:g}, модель ждёт {want:g}')
                break
    if bad:
        sys.exit(f'пара «{lane.name}»: ленты в наборе расходятся с моделью:\n  ' + '\n  '.join(bad))


# ---------- СЦЕНАРИИ (tools/live_scenario.py), этап 25: пары дорожек ----------
_bad = S.layout_errors()
if _bad:
    sys.exit('раскладка LAYOUT в tools/live_scenario.py:\n  ' + '\n  '.join(_bad))
pairs = []
for i, lane in enumerate(S.lanes()):
    pairs += make_pair(lane, (13, 26, 2, 17)[i % 4])

# Темп: карта набора — куски темповой пары на своих местах, вне их 70 BPM (S.PROJECT_TEMPO)
main = ls.find('MainTrack')
for c in list(main.find('AutomationEnvelopes/Envelopes')): main.find('AutomationEnvelopes/Envelopes').remove(c)
tempo = main.find('DeviceChain/Mixer/Tempo')
tempo.find('Manual').set('Value', str(S.TEMPO))
automate_points(main, tempo.find('AutomationTarget').get('Id'), S.PROJECT_TEMPO)

# Луп-скобка этапа 2 (такты 45-48) — на месте своего куска, выключена: иначе Play с такта 1 закрутит весь набор.
# Проверка лупа — отдельный прогон probe --loop (КАК ПОЛЬЗОВАТЬСЯ.txt).
LOOP = S.project_loop()
tr = ls.find('Transport')
tr.find('LoopOn').set('Value', 'false')
tr.find('LoopStart').set('Value', repr(float(LOOP[0])))
tr.find('LoopLength').set('Value', repr(float(LOOP[1] - LOOP[0])))
tr.find('CurrentTime').set('Value', '0')

# Локаторы и сцены демо не нужны
for c in list(ls.find('Locators/Locators')): ls.find('Locators/Locators').remove(c)
for sc in ls.find('Scenes'):
    sc.find('Name').set('Value', '')

for t in all_tracks: tracks.remove(t)
for t in pairs + returns: tracks.append(t)
ls.find('NextPointeeId').set('Value', str(next_ptr))

# Папка «Ableton Project Info» делает каталог проектом Live: без неё Live при сохранении создаёт вложенный проект
os.makedirs(os.path.join(OUT_DIR, 'Ableton Project Info'), exist_ok=True)
with gzip.open(OUT, 'wb') as f:
    f.write(ET.tostring(root, encoding='UTF-8', xml_declaration=True))

_TABLE = '\n'.join(f'  {f"{a}-{b}" if a != b else a:>9}  ->  «{PLUGIN_NAME} {S.pair_name(p)}», такты дорожки {lb}-{lb + b - a}'
                   for p, a, b, lb in sorted(S.pieces(), key=lambda x: x[1]))
_LOOP = S.project_loop()
_LOOP_BARS = f'{int(_LOOP[0] // 4) + 1}-{int(_LOOP[1] // 4)}'
GUIDE_RU = f'''Единственный тестовый проект для проверки STRUM в Live 12. Генерируется tools/make_live_test.py
(не править руками: при обновлении файл перезаписывается — сначала закрой его в Live).

Схема (этап 25): {len(S.LAYOUT)} пар дорожек, все играют одновременно с такта 1 — весь набор {S.project_bars()} тактов,
около {S.seconds_at(S.bar(S.project_bars() + 1), S.PROJECT_TEMPO) / 60:.0f} минут. Каждая пара играет свои куски сценария:
  «{PLUGIN_NAME} …»         плагин как инструмент без звука; на ней клипы-сценарии и ленты STRUM. Arm выключен, чтобы запись
                    не стёрла клипы; поиграть с клавиатуры — включить Arm на ней.
  «Запись …»        MIDI From = своя «{PLUGIN_NAME} …», Drift, Arm включён: сюда пишется выход плагина, и его слышно.
                    Послушать одну пару — Solo на её «Запись …».
В имени пары — исходные номера тактов её кусков. Номера тактов ниже и в чек-листах docs/owner-check-N.md — исходные:
такт 162 лежит на паре, в имени которой есть 162-…; имя клипа начинается с исходных тактов. Где лежит такт:

     такты  ->  пара, такты дорожки
{_TABLE}

То же в консоли: python tools/live_scenario.py --where 162 (такт дорожки = исходный такт − начало куска + его такт
дорожки). Темп общий на набор: 70 BPM, кроме кусков темповой пары «{PLUGIN_NAME} {S.pair_name(S.TEMPO_PAIR)}» —
там темп свой, как в сценарии (лента темпа на Main); остальные куски стоят там, где темп 70.

Перед первым открытием: Preferences → Plug-Ins → «Use VST3 Plug-In System Folders» вкл., Rescan.

Если в MIDI From не стоит {PLUGIN_NAME}: выбрать вручную (оба поля «{PLUGIN_NAME}»), сохранить, сказать Claude.

Панель устройства STRUM (стрелка в заголовке устройства) сразу показывает 17 параметров, без Configure:
Strum Division, Release Stops, Chord Window, Gate, Chord Change, Slot, Swing, Hum T, Hum V, Follow, Start,
Chord Mode, Chord Type, Key, Scale, Voice, Voice Input.
Ленты автоматизации STRUM — на дорожке «{PLUGIN_NAME} …» своей пары. Лента темпа — на Main.

Что в тактах (исходные номера). Этап 1, такты 1-24, темп 70:
  такты 1-2    аккорд из 5 нот на такт, 1/2: вниз 1.1, вверх 1.2, вниз 1.3, вверх 1.4; на 2.1 повтора нет
  такты 3-4    5 нот -> 1 нота -> 5 нот легато, 1/4: каждый удар — ровно свои ноты, без задержки
  такт 5       аккорд длиной 3/128, Release Stops вкл: только первые 3 струны, удара вверх нет
  такт 6       тот же аккорд, Release Stops выкл: удар вниз целиком, удара вверх нет
  такты 7-13   по аккорду на такт: Division 1/1, 1/2, 1/4, 1/8, 1/16, 1/4T, 1/8T
  такт 14      пауза: тишина, ничего не висит
  такты 15-16  3 ноты, 1/8, Gate 4: длинные ноты, каждый повтор обрывает прошлую ноту той же высоты
  такты 17-18  смены аккорда C-F-G-C каждые полтакта, 1/8: ровный бой, без двойных и неполных ударов
  такты 19-20  3 ноты, верхняя отпущена на 19.3, 1/4: дальше бой без верхней ноты
  такты 21-22  5 нот, 1/2: ровный бой (ленты Curve Dn с этапа 3 нет)
  такты 23-24  5 нот, 1/4 -> 1/8 на 23.3: с 23.3 удары вдвое чаще
Этап 2, такты 25-48 (темп меняет лента темпа на дорожке Main):
  такт 25      тишина; с 25.1 темп 120
  такты 26-29  5 нот, 1/4; на 28.2.75 темп 120 -> 60 посреди боя: удары остаются на долях, просто реже
  такт 30      тишина
  такты 31-36  5 нот, 1/8; темп плавно 60 -> 140 с 31.1 до 35.1: бой ускоряется вместе с темпом
  такт 37      тишина
  такты 38-41  5 нот, 1/8T, Gate 0.5; темп ступенями 140 -> 100 -> 75 -> 133
  такты 42-44  тишина; с 43.1 темп 120
  такты 45-48  ЛУП-СКОБКА (стоит на них, выключена; см. проверку лупа внизу): аккорд C (Gate 4 в такте 45), легато в G на 47.1, держится до стыка лупа;
               каждый круг звучит одинаково, на стыке круга нет лишних и пропавших ударов

Этап 3, такты 49-60: новая кривая удара
(с этапа 14 — доля шага: вниз 19 %, вверх 13 % окна удара), Chord Change
  такты 49-51  1, 3, 6 нот, 1/4, темп 70
  такт 53      смена аккорда «конец в начало» на месте удара вверх (53.2.5), Chord Change Restart:
               новый аккорд начинает бой с удара вниз
  такт 55      то же, Chord Change Continue: новый аккорд вступает ударом вверх, сетка продолжается
  такты 57-59  1, 3, 6 нот, 1/4, темп 160: удар короче, чем на 70 (та же доля шага)
Этап 4, такты 61-76: рисунки боя, один аккорд из 6 нот, лента Slot меняет слот каждые 2 такта, 1/4, темп 70
  такты 61-62  слот 1 DU: прежний бой вниз-вверх
  такты 63-64  слот 2 D-DU-UDU «шестёрка» (- = пауза)
  такты 65-66  слот 3 DUXUDUXU: X — глушение, короткий «чак» всеми струнами
  такты 67-68  слот 4: в этом наборе с этапа 20 — перебор (банк набора; заводской слот 4 — -U-U-U-U)
  такты 69-70  слот 5 DDUDDUDU
  такты 71-72  слот 6 D-DUXUDUD-DUXUDU (16 шагов, 2 такта)
  такты 73-74  слот 7 DU: вниз по 3 нижним струнам, вверх по 3 верхним
  такты 75-76  слот 8 D-DU-U (3 доли, не кратно такту): вступает с середины рисунка («-U»), дальше по кругу
Этап 5, такты 77-92: живой удар, аккорд из 6 нот, темп 70
  такты 77-80  слот 1, 1/8, Swing по такту 0 / 33 / 67 / 100: каждый второй удар (вверх) всё позже,
               удары вниз — ровно на сетке; на 100 — триольная «оттяжка»
  такты 81-82  слот 8 D-DU-U, 1/8, Swing 100: оттяжка — у каждого второго шага сетки, паузы тоже шаги
  такты 83-84  1/4, Gate 0.5, Hum T 4 / 8 %: струны разлетаются по времени, удар «неровный»
  такты 85-86  1/4, Gate 0.5, Hum V 20 / 40: струны разной громкости
  такты 87-88  1/16, Gate 0.5, Hum T 20 % и Hum V 40 вместе
  такты 89-92  такт аккорда с разной силой нажатия по струнам (127 внизу … 20 вверху), такт тихого (40):
               Follow 0 на 89-90 — оба такта одинаково громко; Follow 100 на 91-92 — бой следует нажатию
Этап 6, такты 93-104: старт с сетки, аккорд из 5 нот, 1/4, темп 70. Аккорды нажаты чуть мимо доли (клип):
  такты 93-96  Start KEY: бой идёт от нажатия — удары мимо долей, как нажал
  такты 97-100 Start 1/4, те же нажатия: за 1/32 до доли 97.2 и до такта 98.1 — первый удар ровно на 97.2 и 98.1;
               на 1/64 позже доли 99.2 — сразу, дальше по долям; на 1/16 позже доли 100.2 — ждёт доли 100.3
  такты 101-104 Start BAR: на 1/64 позже 101.1 — сразу; за 1/32 до такта 102.1 — на 102.1;
               за 1/32 до доли 102.4 и на 1/16 позже доли 103.4 — ждут следующего такта (103.1, 104.1)
Этап 7, такты 105-116: генератор аккордов, одна клавиша — аккорд, 1/4, темп 70
  такты 105-108  Mode TYPE, Voice GTR, по клавише на такт: C -> C MAJ, A -> A MIN, G -> G 7, D -> D SUS4
                 (аккорд разложен как гитарная аппликатура, бас — тоника)
  такты 109-110  Mode SCALE, Key C, Scale MAJ, GTR: клавиши C2 D2 E2 F2 G2 A2 B2 C3 по доле —
                 C, Dm, Em, F, G, Am, Bdim, C (последний — на октаву выше, этап 17)
  такты 111-112  то же, Voice PIANO: те же аккорды плотно, в одной октаве с удвоенной тоникой
  такты 113-114  Mode SCALE, Key A, Scale MIN, GTR: клавиши A1 B1 C2 D2 E2 F2 G2 A2 по доле — Am, Bdim, C, Dm, Em, F, G, Am
                 (A1 и B1 на гитаре ниже не уходят — звучат как A2 и B2)
  такт 115       Mode OFF, Voice Input VOICED, GTR: сыгранный C (C3 E3 G3) звучит гитарным C, как в такте 105
  такт 116       то же, Voice PIANO: сыгранный Am (A2 C3 E3) звучит плотно от A
Этап 8, такты 117-124: окно STRUM. Аккорд из 6 нот, темп 70; ленты меняют Slot, Division и Swing на тактовой черте.
Открыть окно STRUM (гаечный ключ на устройстве) и смотреть во время игры: окно идёт за лентами.
  такт 117  слот 2, 1/4          такт 118  слот 3          такт 119  слот 5, 1/8          такт 120  слот 6
  такт 121  Swing 50 (удары вверх на ленте вправо)         такт 122  Swing 100
  такт 123  слот 1, 1/16, Swing 50                         такт 124  слот 8, 1/4T, Swing 0
  Правка ячеек окна и ударов — по чек-листу docs/owner-check-8.md.
Этап 11, такты 125-132: окно STRUM во время игры (удар виден). Темп 70, окно открыто.
  такты 125-126  6 нот, 1/2: струны загораются по очереди (вниз — сверху вниз, вверх — снизу вверх), гаснут долго
  такты 127-128  6 нот, 1/16: короткие вспышки, курсор бежит по шагам
  такты 129-130  смена аккорда на 130.1: имена нот меняются, у C из 5 нот шестая струна тусклая, имя «---»
  такты 131-132  слот 4 (в этом наборе — перебор, этап 20) на 131.1, слот 7 (DU: вниз по нижним, вверх по верхним) на 132.1;
                 аккорд отпущен посреди удара 132.4: несыгранные струны — контуром, имена тускнеют
  Чек-лист — docs/owner-check-11.md.
Этап 12, такты 133-136: CC и колесо с дорожки 1 доходят до Drift. Аккорд из 6 нот, 1/4, темп 70. В клипе дорожки 1
огибающие (Clip → Envelopes → MIDI Ctrl): CC1, CC64, Pitch Bend.
  такт 133       CC1 ступенями 0 -> 32 -> 64 -> 96 по долям (на Drift CC1 — модуляция: тембр меняется по долям)
  такт 134       CC1 127 -> 0 плавно; педаль CC64 нажата на 134.1 вместе с ударом
  такт 135       педаль отпущена на 135.1; колесо плавно вверх до упора к 135.3, держится
  такт 136       колесо сброшено на 136.1; на 136.2.5 рывок вниз (полтона-тон), на 136.3.5 назад
  В записи (дорожка «Запись …» той же пары) — те же огибающие: Clip → Envelopes → MIDI Ctrl. Чек-лист — docs/owner-check-12.md.
Этап 14, такты 137-153: удар от темпа и шага. Аккорд из 6 нот, слот 1; темп меняется в тихих тактах.
  такты 138-140  120 BPM, Division 1/4 -> 1/8 -> 1/16 по такту: удар каждый раз та же доля шага, не «прилипает» к краю
  такты 142-143  70 BPM, 1/4: удар растянут (медленный бой)
  такты 145-146  160 BPM, 1/4: удар короче
  такты 148-149  160 BPM, 1/16, Gate 0.5, Hum T 20 %: струны разбросаны, но каждый удар сам по себе, не налезает на соседний
  такты 151-152  120 BPM, 1/8, Swing 100: удар вверх с оттяжкой — короче, в своём окне
  Новый шаг и двойной щелчок по ленте — TIME 100 % (весь шаг), SHAPE 80: docs/owner-check-14.md.
Этап 15, такты 154-161: Thru — ноты насквозь (лента Thru; в окне логотип STRUM становится THRU). Темп 70, 1/4.
  такты 155-158  аккорд C на 4 такта: Thru вкл посреди удара вниз 156.2 — бой обрывается, аккорд звучит ровно как
                 нажат; Thru выкл на 157.3 1/3 (не на доле) — бой начинается сразу с удара вниз. Висящих нот нет.
  такты 160-161  Thru вкл вместе с нажатием C на 160.1 — C звучит как нажат; смена на G на 160.3 — тоже как нажат;
                 Thru выкл на 161.1 вместе со сменой на Fm — G гаснет, Fm бьётся.
  Чек-лист — docs/owner-check-15.md.
Этап 17, такты 162-175: высота аккорда идёт за октавой клавиши. Mode TYPE MAJ, одна клавиша C, 1/4, темп 70.
Опорная октава — C2…B2 (как на этапе 7); каждая октава клавиши выше или ниже сдвигает аккорд на октаву.
  такты 162-166  GTR, клавиша C0 C1 C2 C3 C5 по такту: C0, C1, C2 — один и тот же аккорд (ниже E1 гитара не берёт),
                 C3 и C5 — на октаву выше (выше D5 не берёт)
  такты 167-171  PIANO, те же клавиши: каждый такт на октаву своей клавиши — C0 C1 C2 C3, затем сразу C5
  такты 172-173  GTR, легато C2 -> C5 на 172.3 -> C0 на 173.1: удар после смены — уже новой высоты
  такты 174-175  PIANO, то же легато. Висящих нот нет.
  Чек-лист — docs/owner-check-17.md.
Этап 19, такты 181-188: 12 струн (лента 12 Strings; в окне значок в углу над именами нот: три черты / три пары черт). Темп 70, 1/4.
  такт 182       гитарный аккорд, 6 струн
  такт 183       тот же аккорд, 12 струн: каждая струна звучит вместе с копией на октаву выше — звук ярче, «звонче»
  такты 185-186  12 струн выкл посреди удара 185.3 (удар доигрывается с октавами, следующий — без), вкл посреди
                 удара 186.2 (этот без октав, следующий — с ними). Висящих нот нет.
  такт 188       C (48 52 55 60 64), 12 струн: у 48 и 52 копий нет (60 и 64 уже есть в аккорде), у 55 60 64 — есть
  Чек-лист — docs/owner-check-19.md.
Этап 20, такты 191-198: перебор — номера порядка струн в шаге. Банк этого набора — заводской, кроме слота 4: в нём
перебор (он же звучит в тактах 67-68 и 131). 1/4, 8 шагов = такт, темп 70. Открыть окно STRUM, слот 4, кнопка «1 2 3»
(угол над именами струн, справа; слева — значок 6/12) — номера на ленте.
  такты 192-195  6 нот: бас, 3, 2, 1 / бас и 1-я вместе / одна 3-я / вверх 1, 2, 3 / бас и 1-я через весь шаг /
                 всё разом (TIME 0) / глушение 6-я, 4-я, 2-я / вверх по нижним трём (без номеров, как раньше)
  такты 196-197  4 ноты C E G C: тот же перебор; с этапа 24 верхние струны ложатся на верхние ноты (см. 231-240)
  Чек-лист — docs/owner-check-20.md.
Этап 21, такты 201-210: ритм не сбивается — удары всегда на долях такта, когда бы ни сменился слот. Темп 70.
  такты 202-205  6 нот с 202.3 (не с такта), 1/4: слот 2 на 203.2 и 1/16, слот 6 на 204.3, слот 8 сразу после 205.1 —
                 удары остаются на долях, новый слот продолжает счёт шагов от нажатия
  такты 207-208  6 нот нажаты мимо доли (207.2 + 5/16): первый удар сразу, следующие — на долях; слот 3 на 207.4 и 1/16
  такты 209-210  C, 1/8, Swing 50: слот 5 на 209.3 и 1/32 — оттяжка на тех же восьмых такта
  Руками: курсор в другое место клипа во время игры и пуск с середины длинной ноты — удары на долях
  (docs/owner-check-21.md, п. про курсор).
  Чек-лист — docs/owner-check-21.md.
Этап 23, такты 221-230: Legato — каждая нота звучит ровно до начала следующей ноты (на любой струне), без звенящего
аккорда; GATE в этом режиме не действует. Лента Legato (в окне — значок «лесенка» под кнопкой «1 2 3»). Темп 70, 1/4.
  такты 222-223  6 нот, слот 4 (перебор): чистая линия; струны с одним номером звучат и гаснут вместе; глушение
                 обрывает линию; TIME 0 — все струны разом до следующего шага
  такты 225-226  C, слот 2 (D-DU-UDU): на паузе звук обрывается, после паузы линия идёт дальше
  такт 228       6 нот, слот 1, аккорд отпущен посреди удара 228.3: несыгранные струны отменены, висящих нот нет
  такт 229       Legato выкл на 229.2: дальше обычный бой с GATE, хвост гаснет на первой ноте этого удара
  Чек-лист — docs/owner-check-23.md.
Этап 24, такты 231-240: шаг с номерами порядка не молчит на аккорде меньше 6 нот. Слот 4 (перебор), 1/4, темп 70.
Струны 1-3 снизу ложатся на нижние ноты аккорда, 4-6 — на верхние; две струны на одной ноте — играет меньший номер.
  такты 232-233  трезвучие C E G: «вверх 1, 2, 3» звучит на всех трёх нотах (раньше молчал), «одна 3-я» — нижняя нота
  такты 234-235  5 нот C E G C E: «бас, 3, 2, 1» — бас и три верхние ноты (у 2-й снизу номера нет), «вверх 1, 2, 3» — верхние три
  такт 237       2 ноты C G: ни один шаг не молчит
  Окно, кнопка «1 2 3»: крестик у струны, чей номер на этом аккорде ничего не задаёт.
  Чек-лист — docs/owner-check-24.md.
Этап 27, такты 241-259: Voice PWR — пауэр-аккорд для электрогитары с перегрузом: тоника, квинта, октава на трёх
нижних струнах, без терций. Темп 70, 1/4, слот 1. Пару «STRUM 241-249» лучше слушать с дисторшном.
  такты 241-244  TYPE, одна клавиша: C MAJ, A MIN, G 7, D SUS4 -> C5 A5 G5 D5 (C G C, A E A, G D G, D A D)
  такты 245-246  SCALE C MAJ: C D E F G A B C по доле — пауэр от каждой ступени, у B тоже чистая квинта
  такты 247-248  Mode OFF, Voice Input VOICED: сыгранный C (C3 E3 G3) и Am (A2 C3 E3) -> C5 и A5 от нижней ноты
  такт 249       октава клавиши: C3 -> на октаву выше (60 67 72), C0 -> ниже некуда (48 55 60)
  Окно: на ленте строки 4-6 — крестики (в аккорде 3 ноты).
  такты 251-252  Voice PWR2: C и A — только тоника и квинта (2 ноты)
  такты 253-254  Low String D (Drop D): D и D# — на нижней D (D2 38, D#2 39), E — как в строе E, C — на A
  такты 256-257  слот 7 (DU): вниз ладонью — короткий тихий чаг по басу, вверх — открыто; PWR от C
  такты 258-259  то же на 6 нотах как нажато; 259 — Legato: ноты ладонью всё равно короткие
  Слот 7 тестового банка с этапа 27 — вниз ладонью: такты 73-74 и 132 звучат по-новому.
  Чек-лист — docs/owner-check-27.md.
Объективная проверка (главная): Claude делает её сам через ableton-probe (docs/LIVE_AUTOMATION.md). Руками:
встать на такт 1, запись (F9), доиграть до такта {S.project_bars() + 2} (все пары кончились), Stop, сохранить (Ctrl+S) и сказать
Claude — он сверит запись каждой пары со своей копией формул (python tools/check_live_recording.py).
Проверка лупа этапа 2: луп-скобка стоит на тактах дорожки {_LOOP_BARS} (исходные 45-48); включить луп, запись с такта
{S.where(25, 25)[0][2]} (исходный 25), дать лупу прокрутиться 2 раза, Stop.
Чек-листы: docs/owner-check-1.md (такты 1-24), docs/owner-check-2.md (25-48), docs/owner-check-3.md (49-60),
docs/owner-check-4.md (61-76),
docs/owner-check-5.md (77-92), docs/owner-check-6.md (93-104), docs/owner-check-7.md (105-116),
docs/owner-check-8.md (117-124, окно), docs/owner-check-11.md (125-132, удар виден), docs/owner-check-12.md (133-136, CC и колесо),
docs/owner-check-14.md (137-153, удар от темпа и шага), docs/owner-check-15.md (154-161, Thru),
docs/owner-check-17.md (162-175, октава клавиши), docs/owner-check-19.md (181-188, 12 струн),
docs/owner-check-20.md (191-198, перебор), docs/owner-check-21.md (201-210, ритм при смене слота и курсора),
docs/owner-check-23.md (221-230, Legato),
docs/owner-check-24.md (231-240, номера порядка на малых аккордах), docs/owner-check-27.md (241-259, пауэр-аккорды, Drop D, ладонь).
'''
with open(os.path.join(OUT_DIR, 'КАК ПОЛЬЗОВАТЬСЯ.txt'), 'w', encoding='utf-8', newline=chr(10)) as f:
    f.write(GUIDE_RU)
print('written:', OUT)
