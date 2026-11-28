#include "chordgen.h"

/* Таблицы — макет v4 (docs/design/ui-mockup-v4.html: CTYPES, SCALES, PC, TUNING). Списки — только дописывать. */
const char *const strum_chord_type_names[STRUM_CHORD_TYPES] = {
    "MAJ", "MIN", "7", "MAJ7", "MIN7", "SUS2", "SUS4", "DIM", "AUG", "ADD9", "5"
};
static const int k_type_ivs[STRUM_CHORD_TYPES][5] = {    /* [0] — число интервалов */
    { 3, 0, 4, 7 }, { 3, 0, 3, 7 }, { 4, 0, 4, 7, 10 }, { 4, 0, 4, 7, 11 }, { 4, 0, 3, 7, 10 },
    { 3, 0, 2, 7 }, { 3, 0, 5, 7 }, { 3, 0, 3, 6 }, { 3, 0, 4, 8 }, { 4, 0, 4, 7, 14 }, { 2, 0, 7 }
};
const char *const strum_scale_names[STRUM_SCALES] = { "MAJ", "MIN" };
static const int k_scale[STRUM_SCALES][7] = { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 } };
const char *const strum_key_names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
static const int k_tuning[6] = { 40, 45, 50, 55, 59, 64 };    /* E2 A2 D3 G3 B3 E4 */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int pc_of(int n) { return ((n % 12) + 12) % 12; }

bool chordgen_active(const strum_chordgen *g)
{
    return g && (g->mode != STRUM_CG_OFF || g->input == STRUM_VIN_VOICED);
}

int chordgen_spec(const strum_chordgen *g, int key, int *root, int ivs[4])
{
    if (g->mode == STRUM_CG_TYPE) {
        const int *t = k_type_ivs[clampi(g->type, 0, STRUM_CHORD_TYPES - 1)];
        *root = pc_of(key);
        for (int i = 0; i < t[0]; ++i) ivs[i] = t[1 + i];
        return t[0];
    }
    const int *sc = k_scale[clampi(g->scale, 0, STRUM_SCALES - 1)];
    int tonic = clampi(g->key, 0, 11), pc = pc_of(key - tonic), deg = 0;
    for (int j = 0; j < 7; ++j) if (sc[j] <= pc) deg = j;   /* нота вне гаммы — ступень ниже */
    for (int o = 0; o < 3; ++o) {                             /* трезвучие ступени: через одну ноту гаммы */
        int x = deg + 2 * o;
        ivs[o] = sc[x % 7] + 12 * (x / 7) - sc[deg];
    }
    *root = (tonic + sc[deg]) % 12;
    return 3;
}

static int push(int *out, int n, int note)
{
    for (int i = 0; i < n; ++i) if (out[i] == note) return n;   /* повтор высоты: в MIDI не звучит дважды */
    out[n] = note;
    return n + 1;
}

bool chordgen_is_pwr(int voice) { return voice == STRUM_VOICE_PWR || voice == STRUM_VOICE_PWR2; }

int chordgen_voice(int voice, bool drop, int root, const int *ivs, int niv, int out[STRUM_CHORD_NOTES])
{
    int n = 0;
    if (voice == STRUM_VOICE_PIANO) {                         /* плотно: 48 + тоника, интервалы, октава */
        int base = 48 + root;
        for (int i = 0; i < niv && n < STRUM_CHORD_NOTES; ++i) n = push(out, n, base + ivs[i]);
        if (n < STRUM_CHORD_NOTES) n = push(out, n, base + 12);
        return n;
    }
    if (chordgen_is_pwr(voice)) {   /* этап 27: тоника на нижней струне или на A, где лад меньше (E 0-4 / A 0-6; */
        int low = drop ? STRUM_DROP_LO : k_tuning[0];               /* Drop D: D 0-6 / A 0-4), квинта и октава на */
        int fe = pc_of(root - low), fa = pc_of(root - k_tuning[1]); /* двух следующих струнах; 38-63 */
        int base = fe <= fa ? low + fe : k_tuning[1] + fa;
        out[0] = base; out[1] = base + 7; out[2] = base + 12;
        return voice == STRUM_VOICE_PWR2 ? 2 : 3;
    }
    /* GTR: бас — тоника на одной из трёх нижних струн, ладом 0..3 (иначе — самым низким ладом); выше — по струне
     * нота аккорда в окне ладов около баса, сначала новая нота аккорда, затем ниже лад. */
    bool in_chord[12] = { false };
    for (int i = 0; i < niv; ++i) in_chord[pc_of(root + ivs[i])] = true;
    int bs = -1, fb = 99;
    for (int s = 0; s < 3; ++s) {
        int f = pc_of(root - k_tuning[s]);
        if (f <= 3 && bs < 0) { bs = s; fb = f; }
    }
    if (bs < 0)
        for (int s = 0; s < 3; ++s) {
            int f = pc_of(root - k_tuning[s]);
            if (f < fb) { bs = s; fb = f; }
        }
    int lo = fb - 1 > 0 ? fb - 1 : 0, hi = (fb > 1 ? fb : 1) + 3;
    bool have[12] = { false };
    have[root] = true;
    n = push(out, n, k_tuning[bs] + fb);
    for (int s = bs + 1; s < 6; ++s) {
        int best = -1, best_score = 0;
        for (int f = lo; f <= hi; ++f) {
            int pc = pc_of(k_tuning[s] + f);
            if (!in_chord[pc]) continue;
            int score = (have[pc] ? 10 : 0) + f;
            if (best < 0 || score < best_score) { best = k_tuning[s] + f; best_score = score; }
        }
        if (best >= 0) { n = push(out, n, best); have[pc_of(best)] = true; }
    }
    return n;
}

void chordgen_octave(int voice, bool drop, int key, int *notes, int n)
{
    if (n <= 0) return;
    bool gtr = voice != STRUM_VOICE_PIANO;                          /* GTR и PWR — гитарный предел */
    int lo = drop && chordgen_is_pwr(voice) ? STRUM_DROP_LO : gtr ? STRUM_GTR_LO : 0, hi = gtr ? STRUM_GTR_HI : 127;
    int mn = notes[0], mx = notes[0];
    for (int i = 1; i < n; ++i) { if (notes[i] < mn) mn = notes[i]; if (notes[i] > mx) mx = notes[i]; }
    int want = clampi(key, 0, 127) / 12 - 4;                        /* 48-59 → 0 */
    int dmin = (lo - mn + 12 * 20) / 12 - 20 + ((lo - mn + 12 * 20) % 12 != 0);   /* ceil((lo - mn) / 12) */
    int dmax = (hi - mx + 12 * 20) / 12 - 20;                                      /* floor((hi - mx) / 12) */
    if (dmin > dmax) return;                                        /* не помещается ни в одну октаву: как есть */
    int d = clampi(want, dmin, dmax);
    for (int i = 0; i < n; ++i) notes[i] += 12 * d;
}
