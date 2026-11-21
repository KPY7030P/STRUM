// Таблица «клавиша → ноты» генератора аккордов, снятая с кода макета v4 (docs/design/ui-mockup-v4.html):
// берёт из макета CTYPES, SCALES, TUNING, chordSpec, voice как есть и печатает tools/test/mockup_chords.h.
//     node tools/test/mockup_chords.js > tools/test/mockup_chords.h
const fs = require('fs'), path = require('path');
const html = fs.readFileSync(path.join(__dirname, '../../docs/design/ui-mockup-v4.html'), 'utf8');
const grab = re => { const m = html.match(re); if (!m) throw new Error('нет в макете: ' + re); return m[0]; };
const src = [
  grab(/const CTYPES = [\s\S]*?\]\]\];/), grab(/const SCALES = .*;/), grab(/const PC = .*;/), grab(/const TUNING = .*;/),
  grab(/function chordSpec\(root\) \{[\s\S]*?\n\}/), grab(/function voice\(spec\) \{[\s\S]*?\n\}/),
].join('\n');
const S = {};
const { CTYPES, SCALES, chordSpec, voice } = new Function('S', src + '\nreturn { CTYPES, SCALES, chordSpec, voice };')(S);
const rows = [];
const row = (mode, type, key, scale, v, note) => {
  Object.assign(S, { gmode: mode, gtype: type, gkey: key, gscale: scale, gvoice: v });
  const out = voice(chordSpec(note));
  rows.push(`    { ${mode}, ${type}, ${key}, ${scale}, ${v}, ${note}, ${out.length}, { ${out.join(', ')} } },`);
};
// TYPE: каждый тип от каждой из 12 нот (октава клавиши не важна: берётся её звук), GTR и PIANO
for (let t = 0; t < CTYPES.length; t++) for (let r = 0; r < 12; r++) for (let v = 0; v < 2; v++) row(1, t, 0, 0, v, 48 + r);
// SCALE: MAJ и MIN, тоника C и A, все 12 клавиш октавы (ноты вне гаммы — ступень ниже), GTR и PIANO
for (let sc = 0; sc < SCALES.length; sc++) for (const k of [0, 9]) for (let r = 0; r < 12; r++) for (let v = 0; v < 2; v++)
  row(2, 0, k, sc, v, 60 + r);
console.log('/* Снято с макета v4: node tools/test/mockup_chords.js > tools/test/mockup_chords.h (не править руками).');
console.log(' * mode, type, key, scale, voice, клавиша, n, ноты (порядок макета; повторы высоты — как в макете). */');
console.log('static const struct { int mode, type, key, scale, voice, note, n, out[7]; } MOCKUP_CHORDS[] = {');
rows.forEach(r => console.log(r));
console.log('};');
