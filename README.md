# HELIO: a drone synth for the M-VAVE FM-1

A module for [fm1-dock](https://github.com/joakimeriksson/fm1-dock), inspired by the Elta Music Solar 42
(not affiliated with Elta Music or M-VAVE).

- 6 drone voices × 4 oscillators (one per knob), free microtonal tuning, slow random "analog" drift
- sine → saw morph per drone, slow swell and fade
- drones 1–3 → filter A (left), drones 4–6 → filter B (right): resonant, saturating low-pass filters,
  swept in opposite directions by one slow LFO
- an LFO on every oscillator (24 in all), each swelling its oscillator's level at its own speed
- 2 melodic voices: 2 oscillators each (saw → square, detuned against each other), noise, their own
  resonant filter with an envelope, attack-decay-sustain-release, glide
- a 5-step sequencer that plays voice 1, recorded from the keys
- noise and sample & hold (free running, or a new random value on every sequencer step) on the voices'
  cutoff and pitch
- an echo on the voices (up to 1 s, tape-like, stereo)
- a big hall reverb on everything: 8-line feedback delay network with diffusion and slow modulation,
  decay up to 60 s
- **SWEET** (the ALGORITHM knob), one per drone: morphs the drone's 4 oscillators into a pure-tuned chord;
  drone 1 chooses it, drones 2–6 follow in a progression
- each drone has its own colour, so one look tells you which drone you are editing
- the sound is saved with SAVE and comes back at the next start (sounds saved by older HELIOs still load)

## SWEET: chords

Every drone has its own SWEET: turn **ALGORITHM** and it sets the selected drone's. At 0 % the
drone's 4 oscillators sound exactly as you tuned them; turning it up morphs them into a chord, and at
100 % they play it. Every chord is tuned pure (just ratios from its root: 5/4, 3/2, 15/8 …), so it
does not beat or wobble.

- **Drone 1 chooses the chord.** HELIO looks at how its 4 oscillators are tuned and finds the nearest
  chord (major 7, 7, 6, add 9, sus 4, power, minor 7, minor 6), each oscillator moving to the chord
  tone nearest to it, in its own octave.
- **Drones 2–6 follow** with the next chords of a progression in drone 1's key (major or minor, from
  drone 1's chord), each moving its oscillators to the nearest notes of its chord.
- **SEL + ALGORITHM** chooses the progression (drones 1 → 6, from a C major 7 on drone 1):

| Progression | Chords |
|---|---|
| DREAM | C maj7 · F maj7 · A m7 · D m7 · G7 · E m7 |
| POP | C maj7 · G7 · A m7 · F maj7 · C maj7 · G7 |
| DARK | i · VI · III · VII · iv · i (made for a minor drone 1) |
| STILL | the same chord six times, in six voicings |
| FIFTHS | round the circle: C · F · B♭ · E♭ · A♭ · D♭, all like drone 1's chord |

On the start screen the title shows the drone's chord (`1 CMAJ7`) once its SWEET is up, each
oscillator shows which chord tone it goes to (R, 3, 5, 7, 9 …, white when it is there), and a white
line under the title shows how far SWEET is turned up.

## Drone colours

1 red · 2 orange · 3 yellow · 4 green · 5 blue · 6 violet. The start screen is drawn in the selected
drone's colour, the six boxes at the top right are the six drones in theirs (filled while they sound,
the selected one framed in white), and on the selected drone's pages (EDIT, LFO 1/4 and 2/4, ENV) the
bars are in its colour too, under the page's own coloured title.

## The screen

Big letters, one colour per page on black. Each page is a title bar and four rows, one per knob: the
knob's number, the name, the value and a long bar. The start screen (in the selected drone's colour) shows the selected drone
and its note, the six drones as boxes (filled while they sound) and the four oscillators' tuning, with
their levels as bars.

| Page | Colour |
|---|---|
| start screen (drone) | the drone's colour |
| EDIT | white |
| FX | cyan |
| GLO | magenta |
| LFO | green |
| ENV | orange |
| ARP (voices) | violet |
| SEQ | yellow (red while recording) |

## Controls

| Control | Does |
|---|---|
| white keys **F3 G3 A3 B3 C4 D4** | drone 1–6 on/off (and selects it) |
| keys **F4 … G5** | play the 2 voices (two notes at once) |
| hold **SEL** + key F4 … G5 | root note of the selected drone (two octaves lower) |
| **OCT− / OCT+** | selected drone one octave down / up |
| **SELECT** knob | selected drone's root, one semitone per click |
| **ALGORITHM** knob | selected drone's **SWEET**: 0 % as tuned → 100 % its chord |
| hold **SEL** + **ALGORITHM** | the chord progression (DREAM, POP, DARK, STILL, FIFTHS) |
| **HOME**, a short press | out of any page, straight back to the selected drone |
| **PRESETS** knob | selected drone's volume |
| **KNOB 1–4** | tune oscillator 1–4, 5 cents per click (hold **SEL**: 1 semitone) |
| **PLAY** | sequencer start / stop |
| hold **SEL** + **PLAY** | all drones off / back on |
| **REC** | record the 5 steps: play up to 5 keys, press SEL for a rest; REC again ends early |
| **SAVE** | keep the sound |
| hold **HOME** 1.5 s | back to fm1-dock's module list |

Pages: press a page button to open it (its light comes on). Pages with more than one part show
"1/3" in the corner: press the same button again for the next part. After the last part it closes.
A short press on HOME leaves any page at once and goes back to the selected drone.

| Page | KNOB 1 | KNOB 2 | KNOB 3 | KNOB 4 |
|---|---|---|---|---|
| **EDIT** | level osc 1 | level osc 2 | level osc 3 | level osc 4 |
| **FX** 1/2 reverb | decay 0.5–60 s | size | tone | mix |
| **FX** 2/2 echo | time 20–1000 ms | repeats | tone | mix |
| **GLO** | filter A cutoff | A resonance | filter B cutoff | B resonance |
| **LFO** 1/4 | LFO speed osc 1 | osc 2 | osc 3 | osc 4 |
| **LFO** 2/4 | LFO depth osc 1 | osc 2 | osc 3 | osc 4 |
| **LFO** 3/4 | filter LFO speed | filter LFO depth | drift | drive |
| **LFO** 4/4 noise + S&H | S&H rate (lowest: SEQ) | to voice cutoff | to voice pitch (semitones) | noise |
| **ENV** (selected drone) | swell | fade | wave | volume |
| **ARP** 1/3 voice | wave saw → square | beat (detune) | cutoff | resonance |
| **ARP** 2/3 voice env | attack | decay | sustain | release |
| **ARP** 3/3 voice play | filter envelope | glide | octave | volume |
| **SEQ** 1/2 | rate (BPM) | gate | steps 1–5 | key (transpose) |
| **SEQ** 2/2 steps | step 1 | step 2 | step 3 | step 4 (PRESETS: step 5) |

On the steps page: turn to change a step's note; hold SEL and turn left for a rest, right for the note.
While the sequencer runs it plays voice 1 and the keys play voice 2, so you can play over it.

MIDI: notes C3–F3 (48–53) switch drones 1–6, all other notes play the voices, CC 123 turns all off.
Hold SEL on the start screen to see how much of the chip's time the sound uses (CPU %).

## Building

Push to GitHub: the workflow in `.github/workflows/build.yml` builds `helio.dock` on GitHub's servers and
renders `helio_test.wav` from the same code (Actions → the latest run → Artifacts → helio).
`test/screens.c` draws every page with the firmware's fonts (`screens/*.png`).

Locally, inside an fm1-dock checkout with the JieLi toolchain:

    cp -r helio modules/helio && python3 tools/hbmod.py modules/helio

## Licence

GPL-3.0-only, as fm1-dock.

---

# HELIO42: the SOLAR 42F on the FM-1

A second module, next to HELIO: the SOLAR 42F as built in VCV Rack from
[AmbientModules](https://github.com/neilbgr/AmbientModules) by Neil Baumberger (GPL-3.0), with its sound
engines ported to the FM-1. It starts with the patch **Solar421spooky**: the same voices, cables and knob
settings.

| Part | What it is | From the patch |
|---|---|---|
| drones 1 2 4 5 | Classic Solar 50: 5 saw oscillators, VOLT (detune down, then cross-FM), swell/fade | drone 2 latched on, drone 4 on HOLD |
| drones 3 6 | Papa Srapa: a square modulator cross-modulating (FM/AM) a square oscillator, plus noise | |
| VCO A, VCO B | AS3340-style oscillators with ADSR, played from the upper keys | |
| LFO A, LFO B | triangle → square | A → drone 1's VOLT, B → filter L |
| sequencer | 3–5 steps, internal pulser | → drone 1's pitch |
| mixer | 9 channels, level and pan | |
| filters | two Polivoks filters (LP/BP, self-oscillating), distortion, master | |
| reverb | HELIO's hall reverb, set like Surge's "Long 1" (7.6 s, 100 % wet) | |
| joystick | X → both filters' cutoff, Y → the Solar 50 drones' VOLT (two knobs) | not patched |

Not on the FM-1: the Detector (the FM-1 has no audio input), MIDI-CAT (the FM-1's knobs do that) and the recorder.

## Controls

| Control | Does |
|---|---|
| white keys **F3 G3 A3 B3 C4 D4** | drone 1–6 on/off (latched pads) and select it |
| black keys **F#3 G#3 A#3 C#4 D#4** | Solar 50: oscillator 1–5 on/off · Papa Srapa: FM, AM, noise solo |
| hold **SEL** + black key | Solar 50: that oscillator follows the sequencer (or not) |
| key **E4** | the selected drone's HOLD (always on) |
| keys **F4 … G5** | VCO A and B (the highest key held) |
| **OCT− / OCT+** | the keyboard's octave |
| **SELECT** knob | select a drone |
| **ALGORITHM** knob | the selected drone's VOLT (Papa Srapa: its pitch) |
| **PRESETS** knob | the selected drone's mixer level |
| **PLAY** | the sequencer runs / stops |
| **SAVE** | keep the sound (it comes back at the next start) |
| **HOME**, a short press | back to the selected drone |

The start screen is the selected drone, in its colour (1 red, 2 orange, 3 yellow, 4 green, 5 blue, 6 violet).
For a Solar 50 drone it shows oscillators 1–4 as notes: the name is white while the oscillator sounds,
dim while it's off, and its cents are white when it follows the sequencer. Hold SEL while turning for
semitone steps.

| Page | KNOB 1 | KNOB 2 | KNOB 3 | KNOB 4 |
|---|---|---|---|---|
| start (Solar 50) | osc 1 | osc 2 | osc 3 | osc 4 |
| start (Papa Srapa) | LFO rate | depth | divider | pitch |
| **EDIT** 1/2 (Solar 50) | osc 5 | VOLT | swell | fade |
| **EDIT** 2/2 (Solar 50) | CV amount | level | pan | |
| **EDIT** 1/2 (Papa Srapa) | noise | swell | fade | level |
| **EDIT** 2/2 (Papa Srapa) | pan | | | |
| **FX** reverb | decay | size | tone | mix |
| **GLO** 1/3 filters | cutoff L | resonance L | cutoff R | resonance R |
| **GLO** 2/3 filter mod | LFO B → L | type L (LP/BP) | type R | link |
| **GLO** 3/3 distortion | gain | blend | master | |
| **LFO** 1/2 | rate A | wave A | rate B | wave B |
| **LFO** 2/2 joystick | X (cutoff) | Y (VOLT) | | |
| **ENV** VCO mix | A level | A pan | B level | B pan |
| **ARP** 1/4, 3/4 VCO A, B | wave | shape | tune | sub |
| **ARP** 2/4, 4/4 their envelopes | attack | decay | sustain | release |
| **SEQ** 1/2 | step 1 | step 2 | step 3 | step 4 |
| **SEQ** 2/2 | step 5 | rate | stages (3–5) | |

The sequencer's steps are voltages (0–5 V, 1 V per octave), as on the hardware.
