<p align="right"><b>English</b> · <a href="README.ru.md">Русский</a></p>

<p align="center">
  <img src="docs/readme/hero.png" alt="STRUM window: header with slots 1-8, lane with down strokes, up strokes and mutes, STROKE tab">
</p>

<p align="center">
  <b>STRUM</b> is a MIDI effect that turns a held chord into a guitarist's strumming hand:<br>
  down, up, mutes and picking, locked to the host tempo, for any instrument.
</p>

<p align="center">VST3 and CLAP · Windows · Ableton Live 12, Bitwig, Reaper</p>

---

## Quick start

### Installation

1. Build the plugin (see [Building from source](#building-from-source)) or take ready-made `STRUM.vst3` and `STRUM.clap`.
2. Put the files into the system plugin folders:
   - `STRUM.vst3` → `C:\Program Files\Common Files\VST3\STRUM\`
   - `STRUM.clap` → `C:\Program Files\Common Files\CLAP\STRUM\`
3. In Live: Options → Preferences → Plug-Ins, turn on **Use VST3 Plug-In System Folders**, press **Rescan**.

Live keeps the VST3 file open while it runs: close Live before replacing the plugin.

### Live setup: two tracks

Live does not allow third-party plugins in the MIDI effect chain. So STRUM goes onto one track **as an instrument**,
and the sound comes from an instrument on a second track that takes STRUM's notes.

<p align="center">
  <img src="docs/readme/routing.svg" alt="Diagram: track 1 with STRUM sends strum notes to track 2 with an instrument">
</p>

1. **Track 1** (MIDI): drag in `Plug-Ins → STRUM`. The chord clip or your keyboard goes here.
2. **Track 2** (MIDI): any instrument. `MIDI From` → track 1, second field → `STRUM`. Monitor → `In`.
3. Play a chord on track 1. The STRUM window opens with the wrench button on the device title bar.

In Bitwig, Reaper and other hosts STRUM loads as a regular MIDI/note effect before the instrument, no second track needed.

<details>
<summary><b>Multi-channel instrument</b> — STRUM on one channel of Kontakt and the like</summary>
<br>

The STRUM track has no `MIDI To` field: STRUM sits on it as an instrument. So an empty pass-through track goes between
STRUM and the multi-channel instrument, and that track picks the channel.

<p align="center">
  <img src="docs/readme/routing-channel.svg" alt="Diagram: STRUM → empty track with MIDI To on channel 2 → multi-channel instrument">
</p>

1. **Track 1**: STRUM and the chord clip.
2. **Track 2**, no devices: `MIDI From` → track 1 / `STRUM`, Monitor → `In`, `MIDI To` → the instrument track,
   channel (for example `Ch. 2`).
3. **Track 3**: the multi-channel instrument; channel 2 is the guitar STRUM plays.

One more part — one more pair: its own STRUM and its own pass-through track on its own channel.

</details>

---

## Features

The window has three parts: the **header** (division, slots 1-8, bank), the **lane** (each step's stroke across the
strings) and the **tabs** CHORD, STROKE, FEEL with their cells.

Drag any cell up or down with the mouse (with Shift for fine steps), double-click for the default value, right-click to
type a number and press Enter. A hint for whatever is under the mouse shows in the bottom line of the window.

<details open>
<summary><b>Strumming and slots 1-8</b> — a strum pattern in the song's tempo</summary>
<br>

Hold a chord and STRUM strums it with the current slot's pattern: the strokes land exactly on the tempo grid for as
long as the chord is held. Let go and the strumming stops.

<p align="center">
  <img src="docs/readme/play.gif" alt="The playhead runs along the lane, the strings light up in stroke order">
</p>

Slowed down 3× (1/4 at 120 BPM) so the string order of every stroke is visible. The playhead runs along the lane, the
strings light up in stroke order and fade in tempo. On the left are the note names of the held chord.

- **Division** — the list next to the logo: `1/1`, `1/2`, `1/4`, `1/8`, `1/16`, `1/4T`, `1/8T`. This is the length of one step.
- **Cross** right of the division (Release Stops): on — release the chord mid-stroke and the unplayed strings stay silent;
  off — the stroke finishes.
- **Slots 1-8** in the header — eight strum patterns. Change the slot with a click, the mouse wheel or an automation
  lane; switching in the middle of a song keeps the rhythm. Ctrl+click on another slot copies the current one into it.

<p align="center">
  <img src="docs/readme/slots.gif" width="481" alt="Clicking slots 1-8 while playing (slowed down 2×): the lane shows the new pattern; slot 1 is picking">
</p>

Factory patterns:

| Slot | Pattern | |
|---|---|---|
| 1 | `D U` | down-up on every step |
| 2 | `D - D U - U D U` | the classic "down, down-up, up-down-up" |
| 3 | `D U X U D U X U` | with mutes on beats 2 and 4 |
| 4 | `- U - U - U - U` | up on the three high strings on the "and" |
| 5 | `D D U D D U D U` | |
| 6 | `D - D U X U D U D - D U X U D U` | two bars long |
| 7 | `D U` | down on the three low strings, up on the three high ones |
| 8 | `D - D U - U` | three beats long, runs across the bars |

`D` — down, `U` — up, `X` — mute, `-` — rest. Every pattern can be reworked (see "Lane").

</details>

<details>
<summary><b>Lane</b> — down strokes, up strokes, mutes, editing with the mouse</summary>
<br>

<p align="center">
  <img src="docs/readme/stroke.gif" width="481" alt="Editing a stroke on the lane with the mouse: right — wider TIME, up — SHAPE, first bar down — quieter START">
</p>

Above the lane are the **step signs**: down arrow (amber), up arrow (blue), mute, rest. A click selects a step (it
fills with the stroke colour), another click cycles its type: down → up → mute → rest.
**− / +** at the right above the lane set the pattern length, from 1 to 16 steps.

<p align="center">
  <img src="docs/readme/steps.gif" width="481" alt="Clicks on the sign of step 2: rest → down → up → mute → rest; then + and − change the pattern length">
</p>

On the lane every string is a row, and a stroke is a set of velocity bars across the strings: the louder, the longer.
A stroke is edited right on the lane:

- first bar of the stroke, up-down — **START**, the velocity of the first string;
- last bar — **END**, the velocity of the last string;
- middle of the stroke: up-down — **SHAPE** (the stroke speeds up or slows down), left-right — **TIME** (wider or
  narrower stroke);
- double-click on the middle — SHAPE and TIME back to default.

<p align="center">
  <img src="docs/readme/vel.gif" width="481" alt="Down stroke: START dragged to 10 — swells from the bass; up stroke: END to 10 — fades toward the bass">
</p>

A string's velocity shows as the length of its bar. In the picture the down stroke's START goes down to 10 — the
stroke swells from the bass; the up stroke's END goes down to 10 — it fades toward the bass.

The **STROKE** tab shows the same as numbers for the selected step: TIME (share of the step), SHAPE, START, END,
**STR** (which strings: ALL — all, LOW — the three low ones, HIGH — the three high ones), **PALM** (palm mute, see
"Electric guitar") and **LINK**.

- **LINK OFF** — every stroke is set on its own: an edit changes only the selected step.
- **LINK ON** — editing one stroke moves every stroke of the same kind in the slot: down moves all downs, up all ups,
  a mute all mutes. Numbers shift by the same amount rather than becoming equal: if the down strokes have different END
  values and you add 10 to one, every down stroke gets +10 and the differences between them stay. STR and PALM are set
  to the same value on all of them.
- The shift stops when any stroke of the group reaches its limit; the bottom line of the window says which one, for
  example "LINK: STEP 5 IS AT 127".

A mute is a short "chuck" on all strings; it only has a velocity and a string choice.

</details>

<details>
<summary><b>Picking</b> — string order with numbers 0-6</summary>
<br>

<p align="center">
  <img src="docs/readme/order.gif" alt="While playing (slowed down 3×): the 123 button turns on the number boxes; dragging changes the step's string numbers">
</p>

The **123** button in the corner above the note names shows a number box at every string of the step — when that
string sounds within the stroke:

- `1` … `6` — in order: 1 first, 6 last;
- equal numbers — the strings sound together;
- `0` — the string does not play (a cross in the box).

Change a number by dragging up or down (up is higher) or with the mouse wheel; a double-click restores the default.
This turns a stroke into a picking pattern: "bass, 3, 2, 1", "bass and first string together", "just the third string".

Press **123** again — the lane goes back to bars, with small numbers at the notes. Strings that don't play are marked
with a cross.

If the chord has fewer than six notes, the pattern's top strings land on the chord's top notes: picking a triad does
not fall silent.

</details>

<details>
<summary><b>Legato</b> — every note rings until the next one</summary>
<br>

<p align="center">
  <img src="docs/readme/legato.gif" width="481" alt="While playing (slowed down 2×): a click on the staircase sign — the note length lines on the lane become a staircase">
</p>

The **staircase** sign in the corner above the note names (right of **123**). On — every note ends exactly where the
next note on any string begins: a clean picking line without a ringing chord. The note length lines on the lane turn
into a staircase, and the GATE cell in FEEL dims (Legato sets the length). A rest cuts the sound, a mute cuts it short.

</details>

<details>
<summary><b>6 / 12 strings</b> — the sound of a twelve-string guitar</summary>
<br>

<p align="center">
  <img src="docs/readme/twelve.gif" width="481" alt="Top-left corner of the window while playing (slowed down 2×): a click on the three-lines sign — three pairs of lines, 12 strings; another click — back to 6">
</p>

The **three lines** sign in the left corner above the note names. Click it — **three pairs of lines**: every string of
the stroke sounds together with a copy an octave higher, at the same moment, like on a twelve-string guitar. Works with
picking too.

</details>

<details>
<summary><b>Chord generator</b> — one key, a whole chord</summary>
<br>

<p align="center">
  <img src="docs/readme/chord.gif" width="481" alt="MODE SCALE, C major: the keys C D E F G A one by one give C, Dm, Em, F, G, Am — the chord notes on the left">
</p>

The **CHORD** tab. In the picture (slowed down 2×) MODE is `SCALE` in C major: the keys C D E F G A are pressed one by
one, and the left column shows the notes of the chord STRUM plays.

- **MODE**:
  - `OFF` — the chord you hold is played;
  - `TYPE` — hold one key and a chord of the chosen type sounds from it: MAJ, MIN, 7 and others (11 types);
  - `SCALE` — pick a key (**KEY** C … B, **SCALE** MAJ / MIN), and every key gives the chord of its scale degree.
    In C major the keys C D E F G A B give C, Dm, Em, F, G, Am, Bdim.
- **VOICE**: `GTR` — the chord is voiced like on a guitar (a 6-string fingering), `PIANO` — close, within one octave,
  `PWR` and `PWR2` — a power chord for a distorted electric guitar (see below).
- **VOICE INPUT**: `AS PLAYED` — a played chord sounds as pressed; `VOICED` — VOICE re-voices it too.
- **Octaves**: a higher key — a higher chord. C2 … B2 is the reference octave, each octave of the key shifts the chord
  by 12. GTR stays within the guitar range E1 … D5.
- **CHANGE**: on a chord change the strumming starts over (`NEW`) or keeps the grid (`KEEP`).

**Electric guitar.** A full chord through distortion turns to mush: thirds and close intervals beat against
each other. With VOICE `PWR` any chord keeps only the root, fifth and octave on the three low strings; `PWR2` keeps
just the root and fifth. This works with the generator (TYPE, SCALE) and with a played chord under VOICE INPUT
`VOICED`: the lowest note becomes the root. The **LOW** cell (`E` / `D`) is Drop D tuning: with `D` the D and D#
chords move to the lowered bottom string. For a "chug" on a down or up stroke there is the **PALM** cell in the
STROKE tab: that stroke is palm-muted, shorter and quieter. In the lane header it gets a bar above its arrow, so muted
strokes can alternate with open ones.

</details>

<details>
<summary><b>FEEL</b> — groove: swing, humanize, note length, starting on the grid</summary>
<br>

<p align="center">
  <img src="docs/readme/feel.gif" width="481" alt="Dragging SWING up while playing (slowed down 2×): every second step moves later">
</p>

| Cell | What it does |
|---|---|
| **SWING** | 0 … 100 %: every second grid step comes later; 100 — triplet feel |
| **HUM T** | random timing spread of the stroke's strings, as a share of the stroke |
| **HUM V** | random velocity spread of the strings |
| **START** | when strumming starts: `KEY` — right on the key press; `1/16`, `1/8`, `1/4`, `BAR` — on the nearest beat or bar. A chord played slightly off lands on the grid |
| **GATE** | note length relative to the step (dimmed with Legato) |
| **WIN** | chord window, ms: notes pressed not quite together count as one chord |
| **FOLLOW** | 0 … 100 %: how much key velocity affects the strum's loudness |

</details>

<details>
<summary><b>Thru</b> — notes pass through, no strumming</summary>
<br>

<p align="center">
  <img src="docs/readme/thru.gif" width="481" alt="Top-left corner of the window while playing (slowed down 2×): a click on the STRUM logo — the word THRU; another click — STRUM again">
</p>

Click the **STRUM logo** in the top-left corner and it turns into **THRU**: notes go to the instrument as played, with
no strumming. Click again to strum. You can switch in the middle of a chord: nothing hangs or doubles.

</details>

<details>
<summary><b>Automation</b> — everything shown in the cells can be written as lanes</summary>
<br>

- All global parameters — division, Release Stops, slot, the FEEL and CHORD cells, 12 strings, Legato, Thru — are
  visible to the host: you can automate them and record lanes. Dragging in the window writes automation, Ctrl+Z undoes
  it in one step.
- Stroke settings (type, TIME, SHAPE, START, END, STR, picking numbers) live in the slots and are saved with the
  project. Change the pattern over the song with the **Slot** lane.
- CC and pitch bend from the STRUM track pass through to the instrument, including VST3 in Live.
- A Live quirk: a lane whose value never changes is not passed to the plugin. It needs at least one step.

</details>

<details>
<summary><b>Bank files</b> — 8 slots to a file and back</summary>
<br>

The **floppy** and **folder** signs in the header, right of the slots:

- **floppy** — save all 8 slots to a `.strumbank` file (`BANK SAVED` at the bottom of the window);
- **folder** — load a bank from a file into this STRUM (`BANK LOADED`).

This is how patterns move to another project. The file holds only the patterns and leaves parameters (Swing, Gate
and so on) alone. A foreign file won't load (`NOT A STRUM BANK FILE`), and an interrupted save does not damage the old
file.

</details>

---

## Building from source

The build runs in Docker (Ubuntu + MinGW-w64); nothing is installed on the system.

```sh
docker build -t strum-build docker      # once: the build image
sh tools/fetch_deps.sh                  # once: CLAP, clap-wrapper, VST3 SDK → third_party/
sh tools/build_plugin.sh                # build/out/STRUM.vst3, STRUM.clap; tests → build/tests/
sh tools/install.sh                     # copy into the system VST3 and CLAP folders
```

Write access to `C:\Program Files\Common Files\VST3\STRUM` and `...\CLAP\STRUM` is granted once by
`tools/setup_folders.ps1` (run as administrator). Our patches to third-party libraries live in `patches/` and are
applied during the build.

Code layout — [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), work plan — [docs/ROADMAP.md](docs/ROADMAP.md),
decisions — [docs/DECISIONS.md](docs/DECISIONS.md). The project docs are in Russian.

## Testing

- **Core**: `build/tests/core_test.exe` — strumming, sample-accurate timing, patterns, chord generator.
- **Mini host**: `build/tests/clap_host.exe` loads `STRUM.clap`, plays note scenarios and logs every output event with
  its absolute time.
- **Window without a host**: `build/tests/gui_test.exe` opens the window, clicks with the mouse and checks the frames.
- **Live**: a single test project `live/STRUM Test Project/STRUM Test.als` is made by `python tools/make_live_test.py`.
  Track pairs play the whole scenario at once, about 3 minutes. `python tools/check_live_recording.py` reads the
  recorded output and checks every note against the model to the sample.
- The pictures on this page are real frames of the window: `python tools/make_readme_images.py`.
