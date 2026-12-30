# m2m-cli — offline test tool

`m2m-cli` runs the MICtoMIDI analysis engines on audio files or on built-in
synthetic scenarios, scores the result against ground truth, writes MIDI and
JSON reports, and gates CI on metric regressions (PLAN.md §9, Phase 2).

It is built from `tools/m2m-cli/` when `M2M_BUILD_TOOLS=ON` (the default) and
does not need JUCE:

```
cmake -S . -B build -G Ninja -DM2M_BUILD_PLUGIN=OFF
cmake --build build
build/tools/m2m-cli/m2m-cli --help
```

The harness code lives in the `m2m_testsupport` library (`tests/support/`):
signal generators, drum synths, the scenario library, WAV/MIDI/JSON I/O,
`EngineRunner` and metrics. The unit tests use the same library.

## Commands

### `run` — analyse one WAV file

```
m2m-cli run --mode <trigger|melody|beatbox> in.wav [--truth t.json] [--out out.mid]
            [--report r.json] [--block N] [--tolerance-ms T] [engine options]
```

- Reads PCM 8/16/24/32-bit or float 32/64-bit WAV (any channel count, mixed
  down to mono), runs the engine in blocks of `N` samples (default 256), then
  flushes held notes at the end.
- Prints processing time per block (mean/max), realtime factor (processing
  time / audio duration; lower is better) and the detected notes.
- `--truth`: scores the notes (see Metrics) and prints a summary.
- `--out`: writes a format-0 Standard MIDI File (120 bpm, 960 ppq).
- `--report`: writes a JSON report (run info, detected notes, metrics).

### Engine options (`run` and `eval`)

| option | meaning |
|--------|---------|
| `--set key=value` | override one engine parameter; repeatable, applied in order |
| `--detector yin\|mpm`, `--min-hz HZ`, `--max-hz HZ` | melody shorthands for `--set detector=…`, `minHz=…`, `maxHz=…` |
| `--dump-hits` (`-v`, `--verbose`) | beatbox: print every detected onset (see below) |

`m2m-cli settings --mode melody|beatbox` lists the keys. Melody:
`detector`, `minHz`, `maxHz`, `confidenceThreshold`, `medianFrames`,
`smoothingMs`, `highPassHz`, `onThresholdDb`, `offThresholdDb`, `minNoteMs`,
`changeHysteresisCents`, `minStableMs`, `releaseMs`, `retriggerEnabled`,
`retriggerSensitivity`, `attackWindowMs`, `transpose`, `follow`
(`free` | `lock`, see "Note lock"), `stability` (0..1, the Stability macro:
sets `changeHysteresisCents`, `minStableMs`, `medianFrames`, `smoothingMs`,
`minNoteMs` and `lockSettleMs` at once; later `--set` keys override single
values), `lockSettleMs`, `lockLeapSemitones`, `lockLeapMs`,
`lockRetriggerBoost`, `bend` (`on` | `off`, pitch-bend output, see
"Pitch bend"), `bendRange` (1..24 semitones), `bendDeadZoneCents`,
`bendSmoothingMs`, `bendAmount` (0..1), `bendMode` (`follow` | `hold`),
`bendVibrato` (0..1, how much of detected vibrato is bent). Beatbox:
`onset.sensitivity`, `onset.refractoryMs`, `onset.minLevelDb`,
`analysisWindowMs`, `classifier` (`rules|calibrated`), `classifier.minScore`,
`gateMs`, `velocityWindowMs`, `highPassHz`. An unknown key or a bad value is
a usage error (exit 2). The effective parameters are printed and stored in
the report (`"engine"`).

`--dump-hits` prints one line per onset the beatbox engine detected, whether
or not it produced MIDI: onset time (s), delay from onset to NoteOn (ms),
class, score, accepted (`yes`/`no`, `cal` = captured as a calibration
example), velocity, the nearest truth hit with its timing error (or
`spurious`), and the full feature vector. Truth hits with no onset within
the tolerance are listed as `MISSED ONSET`. This separates the two ways a
hit can be lost: not detected (onset detector) vs. rejected or
misclassified (classifier).

### `gen` — write scenarios to disk

```
m2m-cli gen <scenario|all|all-melody|all-beatbox|all-trigger> --out <dir>
            [--sample-rate SR] [--format float32|pcm16]
```

Writes `<name>.wav` (mono, float32 by default) and `<name>.truth.json`.

### `scenarios` — list scenarios

Prints name, category and a description for each built-in scenario.

### `eval` — score an engine on scenarios (and gate regressions)

```
m2m-cli eval --mode <mode> [--scenarios a,b,c|all|all-melody|all-beatbox|all-trigger]
             [--report r.json] [--baseline b.json] [--write-baseline b.json]
             [--block N] [--tolerance-ms T] [--sample-rate SR] [--max-bend-rms-cents C]
```

- Builds the scenarios in memory (default: all scenarios of the mode's
  category), runs a fresh engine on each and prints a table:
  P, R, F1, onset-only F1, mean |onset error|, mean signed onset error
  (latency), false triggers per minute, octave errors, wrong pitches and
  CPU (% of one core, wall clock; informational, never gated). Scenarios
  with glides also print the glide check.
- `--report`: combined JSON report (per scenario metrics + run info + summary).
- `--write-baseline`: stores the current metrics as a baseline (see below).
- `--baseline`: compares against a stored baseline; exits **4** if any gate
  fails, printing each regression.
- `--max-bend-rms-cents C` (melody, bend on): exits **4** if any scenario's
  pitch-bend RMS (cents, time-weighted while a note sounds) is above C.

### `take` — replay a recorded take

```
m2m-cli take <take-folder> [--report r.json] [--expect-identical]
             [--write-truth [--force]] [--tolerance-ms T] [--block N]
```

Replays `take.wav` from a take folder (written by the plugin's **Record
take** button, see "Takes" below) through the engine with the take's own
settings and writes `replay.mid` into the folder.

- Settings: every plugin parameter in `take.json` goes through the same
  mapping the plugin uses (`m2m::params::toMelodyParams` /
  `toBeatboxParams` in `core/include/m2m/params/PluginParams.h`); the beatbox
  calibration is loaded. Parameter changes and mode switches during the take
  (`paramChanges`) and bypass flushes (`flushes`) are replayed at their
  sample positions, a mode switch flushing and resetting the engines as the
  plugin does. Block size: the take's (`--block` overrides; the output does
  not depend on it). No flush at the end: notes held when the take stopped
  stay open, as in `detected.mid`. `--set` is not accepted.
- Compares the replay with what the plugin sent: sample-exact against
  `detected_events.csv`, and within one MIDI tick against `detected.mid`.
  Differences are listed event by event. `--expect-identical` exits **5** if
  they differ (the offline engine does not reproduce what the user heard:
  the engine changed since the take was recorded, or samples were dropped
  while recording).
- `--write-truth`: writes `truth.json` pre-filled from the detected MIDI
  (melody: notes with onset/offset; beatbox: hits with offset = onset) as a
  starting point for hand-correction (see `tests/corpus/takes/README.md`).
  Refuses to overwrite an existing `truth.json` without `--force`.
- If `truth.json` exists (and `--write-truth` is not given), the replay is
  scored against it with the same metrics as `run`/`eval`.
- `--report`: JSON with the comparison (`identical`, `identicalSampleExact`,
  `identicalMidiFile`, the diffs), the replayed notes and, with a truth,
  `metrics` / `onsetOnly`.

### `corpus` — gate a directory of takes

```
m2m-cli corpus <dir> [--baseline b.json] [--write-baseline b.json]
               [--report r.json] [--tolerance-ms T]
```

Replays every sub-folder of `<dir>` that has both `take.json` and
`truth.json` (sorted by name) and scores it against its truth, printing a
table like `eval`. Baselines have the `eval` format with `"mode": "corpus"`,
one entry per take folder name; `--baseline` gates exactly like `eval`
(exit **4** on a regression; `--tolerance-ms` defaults to the baseline's),
`--write-baseline` stores the current metrics (keeping the tolerance,
limits and `knownLimitation` notes of `--baseline` if given). Takes without
a baseline entry and baseline entries without a take are reported, not
gated. The committed corpus is `tests/corpus/takes/` with
`tests/baselines/corpus.json`; ctest (`m2m_cli_gate_corpus`) and CI run it
only when the corpus has at least one take.

### `key` — key detection (Listen for key)

```
m2m-cli key <in.wav|scenario> [--expect-key "A minor"] [--report r.json]
            [--block N] [--sample-rate SR] [engine options]
```

Runs the melody engine on a WAV file (or a scenario by name) and feeds
`m2m::KeyDetector` exactly like the plugin's *Listen for key*: after every
engine block, the engine's smoothed (unsnapped) pitch while a note sounds,
for the block's length. Prints the suggested key, its correlation and
confidence, the runner-up, the same estimate from the emitted notes for
comparison, the notes held long enough ("Sing in notes") with the
ScaleSnap scale that fits them, and the pitch-class histogram:

```
$ m2m-cli key unsteady_melody_detached
  key:        C major    r 0.803  confidence  66 %
  runner-up:  E minor    r 0.607
  from notes: C major    r 0.813  confidence  80 %
  sung: 5.31 s; notes held: C D E G A -> fits C major pentatonic
```

`--expect-key` ("A minor", "Am", "F# major", "C"…) exits **6** unless the
estimate is valid and names that key. Key detection is passive: it reads
the engine's telemetry and never changes the notes (the gates are the same
with it). ctest `m2m_cli_key_detect` runs it on generated WAVs
(`major_scale_legato`, `unsteady_melody_detached`: C major) and on
`unsteady_sustained` (A minor).

How it works (`core/include/m2m/melody/KeyDetector.h`): a duration-weighted
pitch-class histogram (full weight within 30 cents of a semitone, none at
50) correlated with the 24 Krumhansl–Kessler key profiles (major and
natural minor); the best wins. Confidence = margin × amount, with margin =
(r_best − r_runner-up) / 0.15 and amount = seconds / 8, both clamped to
0..1; a suggestion needs at least 1.5 s and three pitch classes. A bare
scale run or a phrase that does not stress its tonic gives a low
confidence, and the runner-up is then usually the relative (or parallel)
key. No custom scales: ScaleSnap has a fixed set, so the "notes held" are
mapped to the smallest ScaleSnap scale that contains them.

### `bench` — CPU per block

```
m2m-cli bench [--configs melody-free,melody-lock,melody-lock-bend,beatbox]
              [--blocks 64,128,512] [--repeat N] [--scenarios a,b,c]
              [--sample-rate SR] [--report r.json] [--set key=value ...]
```

Times every `process()` call of a fresh engine on every scenario of the
mode (all 29 melody or 17 beatbox scenarios by default, ~196 s / ~90 s of
audio) for each block size, and prints the CPU load (process time / audio
time, one core), the mean, 99th-percentile and worst block time in µs
(best of `--repeat` runs, default 3) and a hash of the output: every event
with its absolute sample position, plus the engine telemetry after each
block (melody pitch, confidence, level, bend; beatbox level and every
`HitInfo` with its features). The hash depends on the block size (the
telemetry is per block) but not on the machine: use it to check that an
optimisation leaves the output bit-identical. Configurations:
`melody-free` (defaults), `melody-lock` (`follow=lock`),
`melody-lock-bend` (`follow=lock bend=on bendMode=hold bendVibrato=0.5`)
and `beatbox` (rule classifier). Wall-clock numbers are informational and
never gated; exit code 5 if the hash differs between repeats. ctest
`m2m_cli_bench_smoke` runs a short one. Numbers from the last audit:
[audit-2026-12.md](audit-2026-12.md).

### Exit codes

| code | meaning |
|-----:|---------|
| 0 | success |
| 1 | I/O error (file missing, unreadable, unwritable, bad WAV/JSON) |
| 2 | usage error (bad option, unknown mode or scenario) |
| 3 | the mode's engine is not available in this build |
| 4 | metric regression against `--baseline` |
| 5 | `take --expect-identical`: the replay differs from the detected MIDI; `bench`: output differs between repeats |
| 6 | `key --expect-key`: a different (or no) key was detected |

## Engines

Engines are created in exactly one place, `tools/m2m-cli/EngineFactory.cpp`
(`makeEngine (mode, settings)`), which also maps the `--set` keys onto
`MelodyParams` / `BeatboxParams`. `trigger` is the Phase 1
`LevelTriggerEngine` (note 60, -30 dBFS threshold); `melody` is
`MelodyEngine`, `beatbox` is `BeatboxEngine`, both with default parameters
unless overridden. The exception is `take`/`corpus`, which replay the
plugin's processing (`replayTake` in `tests/support/src/Take.cpp`) and
configure the engines from plugin parameter values with the shared
`m2m::params` mapping instead of `--set` keys.

### Detector choice (melody)

`MelodyParams::detector` defaults to MPM. Measured on the 23 melody
scenarios that existed then (48 kHz, block 256, defaults otherwise):

| | YIN | MPM |
|---|---|---|
| scenarios at F1 = 1 | 21 / 23 | 21 / 23 (same two known limitations) |
| octave errors / wrong pitches | 0 / 6 (all in `scoop_ups`) | 0 / 6 (all in `scoop_ups`) |
| false triggers | only `scoop_ups` (70.6/min) | only `scoop_ups` (60.5/min) |
| mean note-on latency (scenarios with notes) | 31.2 ms | 21.4 ms |
| `sustained_notes` / `low_male_range` / `high_range` latency | 30.5 / 36.8 / 27.1 ms | 19.8 / 32.3 / 15.1 ms |
| CPU (mean, one core) | 1.03 % | 0.72 % |
| 22.05 kHz | `high_range` F1 0.91 | all as at 48 kHz |

(This table predates the low-voice changes below: hop 128, MPM window
2 periods of minHz.) MPM's normalised autocorrelation is confident about
one to two periods of the tone after the onset, YIN needs the tone in the
oldest half of its window; that is the latency difference.
`latencySamples()` reports window/4 (MPM) or window/2 (YIN) plus the
stability wait and one hop.
Lowering `minStableMs` to 5 ms saves another ~5 ms but breaks legato steps
and low notes (F1 0.29-0.77), so it stays at 10 ms; `medianFrames` 1 and
`attackWindowMs` 5 gain < 0.5 ms.

### Note lock (melody, `--set follow=lock`)

`MelodyParams::pitchFollow = PitchFollow::Lock` ("one note per syllable",
plugin parameter `mel_follow`). Rules (`NoteTracker`, "Note lock"):

- **Choosing the note.** A note starts as in Free mode (level + confident
  pitch), but its number comes from the pitch after it has settled: the
  note-on waits until the last `lockSettleMs` (default 15 ms) of pitch
  frames are flat (trimmed spread <= 60 cents and least-squares slope <= 4.5
  semitones/s), then sends the snapped median of that window. A scoop or
  fall into the note moves at 10-25 semitones/s, so it delays the note-on
  instead of choosing the wrong note. If the pitch never settles the note
  is chosen 60 ms after the window filled, from the median of the newer
  half since the onset. On vibrato at full depth from the first moment the
  first settled window is a peak or trough (it looks like the end of a
  scoop until the pitch turns back), so the note can be the neighbour of
  the sung one (`wide_vibrato`, known limitation); waiting for the turn
  would delay every scooped note. Vibrato that builds up after the onset
  gets the centre note (`wide_vibrato_buildup`).
- **Holding.** While a note sounds, pitch movement never changes it.
- **Ending / next note.** Release (level or confidence gone, as in Free) or
  a re-articulation (amplitude re-onset, retrigger rule as in Free). Lock
  adds `lockRetriggerBoost` (0.4) to `retriggerSensitivity` (0.5 -> 0.9,
  i.e. a 5.6 dB rise instead of 12 dB), because re-articulations are its only
  note boundary; 0.5 would break `tremolo_vibrato` (+-3 dB) with false
  retriggers. A re-articulation chooses the next note afresh.
- **Big-leap escape** (legato without any amplitude dip): a pitch more than
  `lockLeapSemitones` (1.2) away from where the note is being sung (a
  100 ms one-pole average of its pitch, which follows wander and vibrato but
  pauses while the pitch heads away), for `lockLeapMs` (20 ms) and then
  settled by the same rule (and still a leap), changes the note: Note Off +
  Note On at the same sample. So whole-tone and wider legato steps come
  through; semitone legato steps need a re-articulation. Measured
  alternatives (all melody scenarios, onset window 100 ms): leap off -> mean
  F1 0.88 (legato scenarios 0.12-0.22); 1.5 -> 0.969; 1.2 -> 0.977;
  1.0 -> 0.983; 0.9 -> 0.991 (also follows semitone steps, but then Lock
  behaves like a smarter Free mode and a wobble of a semitone would change
  the note). 1.2 keeps the rule simple to explain: "a semitone needs a new
  syllable, a whole tone does not".
- **Vibrato** (`VibratoTracker`): peaks and troughs found with a 15 cent
  hysteresis; vibrato is present when the last three are 40-125 ms apart
  (4-12.5 Hz) with a 60-250 cent swing (extent ±30-125 cents; a wider
  swing is a step). While it is present the leap reference is its centre
  ((e0 + 2 e1 + e2) / 4), the leap band is at least extent + 20 cents, and
  a leap's new note is chosen from the new centre: pitch minus the vibrato
  carried on from its last peak/trough (phase model) when that is clearly
  inside one note, else once every pitch since the leap pins the centre
  (within one extent) to one note, at most 120 ms after the leap test. A
  note chosen at the end of an approach whose pitch then turns back within
  160 ms (a vibrato peak, not a scoop's end) keeps the note and moves the
  reference to the swing's midpoint; without that, wide vibrato flipped
  between the two neighbours (`wide_vibrato`: 428 false triggers/min
  before, 0 after). A re-articulation inside running vibrato takes the
  centre's note. Notes without vibrato are unaffected (every other
  scenario's metrics are identical).
- **Latency.** `latencySamples()` = detection + max(lockSettleMs + one
  median frame, attack window) + one hop: 23.4 ms at the defaults (Free:
  18.4 ms). A scooped note comes later than that (until the pitch settles,
  at most ~75 ms after the first confident frame).

### Stability macro (melody, `--set stability=`)

`m2m::applyStability (MelodyParams, amount01)` (`core/include/m2m/melody/Stability.h`)
is the one mapping behind the plugin's `mel_stability` control. Piecewise
linear through three anchors; at 0.4 every value equals the `MelodyParams`
default, so the default position changes nothing:

| amount | hysteresis | minStable | median | smoothing | minNote | lockSettle | latency Free / Lock |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 (Loose) | 45 ct | 8 ms | 1 | 0 | 30 ms | 10 ms | 16.4 / 16.4 ms |
| 0.2 | 52 ct | 9 ms | 2 | 0 | 35 ms | 12.5 ms | 17.4 / 20.9 ms |
| **0.4 (default)** | **60 ct** | **10 ms** | **3** | **0** | **40 ms** | **15 ms** | **18.4 / 23.4 ms** |
| 0.6 | 70 ct | 13.3 ms | 4 | 0 | 47 ms | 20 ms | 21.7 / 28.4 ms |
| 0.8 | 80 ct | 16.7 ms | 4 | 0 | 53 ms | 25 ms | 25.1 / 33.4 ms |
| 1 (Tight) | 90 ct | 20 ms | 5 | 0 | 60 ms | 30 ms | 28.4 / 38.4 ms |

(Latency = `latencySamples()`, MPM, minHz 80, 48 kHz.) How the anchors were
chosen (Free mode, all 26 melody scenarios, one value changed at a time):
hysteresis 100+ ct loses legato semitone steps (`major_scale_legato` F1
0.09); minStableMs 25-30 pushes note-ons past the 30 ms target (mean F1
0.84 -> 0.77); medianFrames 5/7 costs `low_male_range`; any one-pole
`smoothingMs` (10 or 25 ms) made every pitch change late (mean F1 0.87 ->
0.76/0.73), so smoothing stays 0 at every position. The Tight end (90 ct /
20 ms / median 5) is the most a Free-mode user can get before legato and
latency break.

Measured (`eval`, all melody scenarios, before the low-voice changes
below, so latencies are ~1-3 ms higher than now; F1 / false triggers per
minute summed over scenarios / mean signed onset error):

| mode, stability | mean F1 (50 ms) | sum FT/min | mean latency | mean F1 (100 ms window) | unsteady_sustained / _detached / _legato (50 ms) | same (100 ms) |
|---|---:|---:|---:|---:|---|---|
| Free 0 | 0.872 | 557 | 20.8 | 0.900 | 0.25 / 0.59 / 0.44 | 0.30 / 0.64 / 0.52 |
| Free 0.2 | 0.869 | 436 | 21.9 | 0.908 | 0.29 / 0.51 / 0.50 | 0.34 / 0.72 / 0.58 |
| **Free 0.4 (default)** | 0.871 | 318 | 22.4 | 0.917 | 0.38 / 0.57 / 0.41 | 0.46 / 0.80 / 0.64 |
| Free 0.7 | 0.872 | 210 | 28.4 | 0.925 | 0.53 / 0.47 / 0.40 | 0.63 / 0.77 / 0.80 |
| Free 1 | 0.852 | 340 | 33.5 | 0.929 | 0.77 / 0.53 / 0.06 | 0.92 / 0.77 / 0.73 |
| Lock 0 | 0.877 | 255 | 24.5 | 0.971 | 0.83 / 0.63 / 0.64 | 1.00 / 1.00 / 0.86 |
| Lock 0.2 | 0.849 | 288 | 26.6 | 0.971 | 0.83 / 0.63 / 0.57 | 1.00 / 1.00 / 0.86 |
| **Lock 0.4 (default)** | 0.852 | 232 | 30.4 | 0.977 | 0.83 / 0.63 / 0.50 | 1.00 / 1.00 / 0.86 |
| Lock 0.7 | 0.822 | 350 | 36.5 | 0.986 | 0.83 / 0.56 / 0.07 | 1.00 / 1.00 / 0.93 |
| Lock 1 | 0.703 | 852 | 42.2 | 0.986 | 0.83 / 0.19 / 0.07 | 1.00 / 1.00 / 0.93 |

Reading it: with a wavering voice Free mode gets better with Stability but
never right (unsteady_sustained 0.38 -> 0.77, at +11 ms), because its notes
must still follow real semitone steps. Note lock gets every note of the
unsteady scenarios right (F1 1.0 with a 100 ms onset window); at the 50 ms
window its F1 is lower only because a note-on after a scoop or a soft
re-articulation is 50-90 ms late, which the 50 ms metric counts as a miss
plus a false trigger. `scoop_ups`: Free 0.0 at either window (a short wrong
note first, 60 false triggers/min); Lock 0.0 at 50 ms but 0.83 at 100 ms
(5 of 6 notes right, ~85 ms late, no false triggers). Lock with a Tight
Stability waits longer for every note, which only the 100 ms view rewards;
so for Lock a low-to-default Stability is best, for Free a higher one.

### Pitch bend (melody, `--set bend=on`)

Optional pitch-bend output (plugin: *Pitch bend* / *Bend range* / *Bend
mode* under *Scale & bend*, *Bend dead zone* and *Bend vibrato* in
Advanced; parameters `mel_bend_on`, `mel_bend_range`, `mel_bend_mode`,
`mel_bend_deadzone`, `mel_bend_vibrato`). Off by default, and it never
changes the notes: the eval gates run again with it on against the same
baselines (`m2m_cli_gate_melody_bend`, `m2m_cli_gate_melody_lock_bend`,
`m2m_cli_gate_melody_lock_bend_hold` with Hold and vibrato 50 %,
`m2m_cli_gate_melody_bend_vibrato0`).

- Bend = smoothed sung pitch − the tracker's note (after scale snap, before
  transpose), in semitones → one-pole smoothing (`bendSmoothingMs`, 10 ms)
  → soft dead zone (`bendDeadZoneCents`, 15: 0 below dz, a ramp from 0 to
  2·dz between dz and 2·dz, exact beyond, so it is continuous and a long
  slide still lands in tune) → × `bendAmount` → clamp to ±`bendRange`
  → `8192 + d / range · 8192` (0..16383) on the melody channel.
- Thinning: at most one message per 4 ms (two 2 ms hops) and only when the
  value moved by ≥ 1 cent (or reached centre / a limit). Unvoiced frames
  hold the last value.
- Centre (8192) is sent right before every NoteOn at the same sample
  offset when the last bend was not centre (or after reset), 250 ms after a
  NoteOff if no note followed (the synth's release keeps its pitch instead
  of jumping), after the NoteOff of `flush()` (bypass, stop, mode switch),
  at the next block after `reset()`, and once when bend is turned off while
  bent.
- Message rate (eval, all melody scenarios, bend on): the busiest second
  is 199 messages (Free) / 197 (Lock) on `vibrato` / `tremolo_vibrato`
  (~140/s mean there), ~60/s on drifting voices, 1 per note on steady
  notes. Unit test bound: ≤ 250/s on 5–7 Hz vibrato up to ±70 ct
  (measured ~190–240/s). Without the 4 ms limit a 6 Hz ±50 ct vibrato sent
  ~335/s.
- `eval` prints `pitch bends: N (X/s mean, Y in the busiest second), RMS
  Z ct while a note sounds` per scenario when bends were sent (report:
  `"pitchBends"`). Takes replay bends sample-exactly (`m2m-cli take
  --expect-identical`).

#### Vibrato amount and bend mode (`bendVibrato`, `bendMode`)

Defaults (`bendMode=follow`, `bendVibrato=1`) give exactly the bend above:
every melody scenario's MIDI output (Free; Lock range 12; Lock dead zone 0)
was compared byte for byte with the build before these settings existed.

- **Vibrato amount** (`bendVibrato`, plugin *Bend vibrato*, 0–100 %): a
  `VibratoTracker` on the smoothed pitch finds vibrato (peaks and troughs
  40–125 ms apart, swing 60–250 ct: ±30..125 ct at 4–12.5 Hz). While it is
  present the pitch is split into the vibrato centre (one-pole 40 ms) and
  the vibrato part; the part inside ±(1.5 × extent + 20 ct) of the centre
  is scaled by the amount, anything beyond it (a glide) passes unchanged,
  and a move beyond it ends the split until vibrato is found again. The
  split fades in over 60 ms and out over 25 ms. Vibrato is found about one
  period after it starts, so its first cycle still passes; narrower or
  irregular vibrato (e.g. `unsteady_sustained`) is not detected and passes
  as before (the dead zone handles most of it).
- **Hold** (`bendMode=hold`, IntelliBend-style): the bend stays centred
  while a note is held with vibrato, jitter or small drift, and follows
  only a deliberate move away. A centre estimate of the deviation (the
  vibrato centre while vibrato is present, otherwise a 60 ms one-pole of
  the deviation, starting at 0 at each NoteOn) must stay beyond
  max (50 ct, 2 × dead zone) for 50 ms; the bend then fades in over 30 ms
  and is the Follow bend (with the vibrato amount). It disengages, fading
  out over 60 ms, once the estimate has stayed inside max (25 ct, dead zone)
  for 100 ms. Every NoteOn starts disengaged. A slide in Note lock comes
  through ~50–100 ms after it starts (unit test: within 100 ms after a
  150 ms glide of 1–2 semitones ends, in tune 200 ms after). With *Follow
  pitch* a slide past the hysteresis changes the note anyway, so Hold
  sends almost nothing there. Wander of ±50–80 ct (`unsteady_sustained`)
  does engage it: that is as large as a small deliberate bend.
- Measured (eval, bend RMS while a note sounds, Note lock, dead zone 15):

  | scenario | Follow 100 % | Follow 50 % | Follow 0 % | Hold 100 % |
  |---|---|---|---|---|
  | `vibrato` (±50 ct) | 31.8 ct | 15.4 | 13.4 | 0.0 |
  | `tremolo_vibrato` (±40 ct) | 25.0 | 11.3 | 11.9 | 0.0 |
  | `wide_vibrato_buildup` (±70..100 ct) | 51.0 | 30.7 | 24.9 | 0.0 |
  | `pitch_drift` (±30 ct) | 17.8 | 17.8 | 17.8 | 0.0 |
  | `unsteady_sustained` | 36.4 | 36.4 | 36.4 | 21.2 |

  After the first vibrato cycle (unit test, dead zone 0, from 0.6 s into a
  2 s tone) the amount scales the RMS exactly: ±50 ct at 5.5 Hz gives
  33.4 / 16.6 / 0.0 ct at 100 / 50 / 0 %, ±100 ct (built up) 66.8 / 33.4 / 0.5.
  Hold also cuts the message rate (one centre per note on vibrato).
  Gates: `m2m_cli_gate_bend_hold_centred` (Hold, ≤ 1 ct RMS on six
  held-note scenarios), `m2m_cli_gate_bend_vibrato0` (0 %, ≤ 16 ct on
  `vibrato` and `tremolo_vibrato`).

### Low voices (melody latency)

`low_male_range` (82-131 Hz, formant vowels, 15 ms attack) started notes
32.3 ms after the onset, over the 30 ms target. Where the time went
(instrumented per frame, MPM, minHz 80, 48 kHz):

- **Detection, ~2 of the note's own periods** (16-25 ms): before that the
  NSDF's highest lobe is formant ringing (~500-700 Hz, confident enough to
  be usable but never the note), and the fundamental lobe only wins once
  about two periods of the rising tone are in the window. This depends on
  the note's period, not on the window rule.
- **Stability wait**: `minStableMs` 10 ms, but measured between frame times
  on a 128-sample grid, so 4 hops = 10.7 ms; plus up to one hop of grid
  quantisation of the first good frame.
- **Median lag after a transient**: when the usable formant frames came
  first, the median of 3 needed one more frame to switch to the real pitch
  (and the mean of a two-frame history could even pick a note in between),
  and the stability timer only started then.

Changes (each measured on all melody scenarios, Free and Lock):

1. **MPM window ceil(1.4 * maxLag)** instead of 2 * maxLag (YIN keeps 2).
   The NSDF only needs the lag plus some overlap, and a shorter window holds
   less pre-onset silence, so the fundamental is found sooner (a hard onset:
   ~1.1 periods instead of ~1.75). 1.3 loses glide notes in Note lock, 1.4
   to 2.0 keep every scenario exact; legato changes also come 4-6 ms sooner.
2. **Hop 96 at 48 kHz** (was 128; scaled with the sample rate, 2 ms): the
   10 ms waits land on whole frames and note-ons are quantised to 2 ms.
   `NoteTracker::prepare (sr, hop)` rounds the frame-grid waits
   (minStable, attack window, lock settle) to the nearest frame, so 10 ms at
   44.1 kHz waits 5 hops of 88 (440 samples), not 6. Costs ~30 % more CPU
   (MPM frames are as cheap as before: the FFT size is unchanged).
3. **Stability timer from the raw pitch** (Free mode, Pending): when the
   smoothed pitch moves to a new candidate, the timer starts at the first
   frame of the unbroken run of raw (unsmoothed) pitches inside the
   candidate's band, never before Pending began. The median still decides
   which note; it no longer adds its lag to the wait.
4. **PitchSmoother**: two frames a semitone or more apart give the newer
   one, not their mean.

Result (`eval`, 48 kHz, block 256; Lock scored with `--tolerance-ms 100`;
no octave errors or wrong pitches anywhere, before or after):

| scenario | Free F1 | Free latency ms | Free false/min | Lock F1 | Lock latency ms |
|---|---|---|---|---|---|
| `sustained_notes` | 1.000 | 19.8 → 18.0 | 0 | 1.000 | 27.3 → 26.8 |
| `chromatic_scale` | 1.000 | 20.5 → 19.5 | 0 | 1.000 | 28.2 → 27.8 |
| `major_scale_legato` | 1.000 | 29.3 → 23.2 | 0 | 0.857 | 37.3 → 31.6 |
| `vibrato` | 1.000 | 18.0 → 17.3 | 0 | 1.000 | 58.9 → 42.6 |
| `glide` | 1.000 | 19.3 → 16.5 | 0 | 1.000 | 32.6 → 27.5 |
| `repeated_same_pitch` | 1.000 | 19.2 → 18.0 | 0 | 1.000 | 26.3 → 26.0 |
| `weak_fundamental` | 1.000 | 22.5 → 21.6 | 0 | 1.000 | 27.8 → 27.6 |
| `dynamics` | 1.000 | 18.2 → 17.2 | 0 | 1.000 | 25.2 → 26.0 |
| `noisy_20db_snr` | 1.000 | 21.2 → 20.0 | 0 | 1.000 | 27.6 → 27.2 |
| `voice_formants` | 1.000 | 21.0 → 19.3 | 0 | 1.000 | 26.8 → 26.0 |
| **`low_male_range`** | 1.000 | **32.3 → 29.6** | 0 | 1.000 | 37.2 → 35.6 |
| `high_range` | 1.000 | 15.1 → 14.0 | 0 | 1.000 | 21.3 → 20.6 |
| `fast_16ths_legato` | 1.000 | 29.3 → 23.4 | 0 | 0.933 | 38.9 → 32.8 |
| `fast_16ths_detached` | 1.000 | 21.6 → 20.9 | 0 | 1.000 | 25.6 → 24.9 |
| `soft_rearticulation` | 0.286 | 20.0 → 19.0 | 0 | 0.909 | 42.4 → 40.6 |
| `consonant_onsets` | 1.000 | 24.0 → 20.5 | 0 | 1.000 | 31.6 → 29.8 |
| `pitch_drift` | 1.000 | 19.2 → 18.0 | 0 | 1.000 | 27.2 → 26.0 |
| `tremolo_vibrato` | 1.000 | 20.2 → 18.6 | 0 | 1.000 | 37.1 → 34.6 |
| `scoop_ups` | 0.000 | - | 60.5 | 0.833 | 85.2 → 83.6 |
| `unsteady_sustained` | 0.385 | 20.4 → 18.8 | 80.4 | 1.000 | 36.2 → 35.0 |
| `unsteady_melody_detached` | 0.571 | 26.1 → 21.3 | 41.1 | 1.000 | 48.9 → 47.4 |
| `unsteady_melody_legato` | 0.409 → 0.476 | 39.0 → 31.5 | 135.9 → 118.9 | 0.857 → 0.929 | 50.9 → 47.3 |
| `hum_50hz` / `hum_60hz` | 1.000 | 18.9 / 19.4 → 18.0 / 18.0 | 0 | 1.000 | 26.9 / 27.4 → 26.8 / 26.8 |
| mean latency | | 22.4 → 20.1 | | | 35.6 → 33.4 |
| mean CPU (wall clock) | | 0.68 → 0.88 % | | | 0.85 → 0.87 % |

Tried and dropped: a geometric-mean NSDF normalisation (tolerates the
attack's level change, but gives confident wrong lags at small overlaps);
the median over the newest odd number of frames while it fills (made Lock's
`tremolo_vibrato` 10 ms later); MPM windows 1.3 (Lock `glide` F1 0.86) and
1.5-1.6 (low_male_range only 31-32 ms). Shorter stability waits were not
considered: `minStableMs` is the Stability macro's to set.

Off the gated settings, a few marginal outcomes flipped (they flip in both
directions with any small timing change: e.g. Lock `glide` at minHz 50
passes with windows 1.5 and 2.0 but not 1.4 or 1.6): minHz 50 Free
`unsteady_sustained` 0.417 → 0.385 and Lock `glide` 1.0 → 0.857;
44.1 kHz Free `unsteady_sustained` 0.385 → 0.357 and Lock `scoop_ups`
0.833 → 0.667 (1.0 with a 128-sample hop). `low_male_range` is 29.6 ms at
44.1 kHz and 29.7 ms at 96 kHz too.

## Scenarios

All scenarios are deterministic (fixed seeds; noise comes from an
integer-only PRNG, so audio is bit-identical across runs and compilers) and
default to 48 kHz.

| category | scenarios |
|----------|-----------|
| trigger  | `level_bursts` (440 Hz bursts, truth note 60) |
| melody   | `sustained_notes`, `chromatic_scale`, `major_scale_legato`, `vibrato`, `glide`, `repeated_same_pitch`, `weak_fundamental`, `dynamics`, `noisy_20db_snr`, `voice_formants`, `low_male_range`, `high_range`, `fast_16ths_legato`, `fast_16ths_detached`, `soft_rearticulation`, `consonant_onsets`, `pitch_drift`, `tremolo_vibrato`, `wide_vibrato`, `wide_vibrato_buildup`, `wide_vibrato_legato`, `scoop_ups`, `unsteady_sustained`, `unsteady_melody_detached`, `unsteady_melody_legato`, `hum_50hz`, `hum_60hz`, `silence`, `noise_only` |
| beatbox  | `kick_only`, `snare_only`, `closed_hat_only`, `open_hat_only`, `clap_only`, `basic_beat_120bpm`, `fast_hats_16ths`, `beat_dynamics`, `beat_noise_floor`, `fast_16ths_200bpm`, `flams_50ms`, `voice_kick_only`, `voice_snare_only`, `voice_closed_hat_only`, `voice_open_hat_only`, `voice_clap_only`, `voice_beat_100bpm` |

`m2m-cli scenarios` describes each one. The harder melody scenarios use
vowel formants (a/o/i/e) with breath noise, the extremes of the voice range,
125 ms notes, 6-10 dB re-articulation dips, 20-40 ms consonants before the
vowel (truth onset = vowel), ±30 cent drift, vibrato with ±3 dB tremolo,
150-cent scoops and 50/60 Hz hum at -40 dBFS.

The `unsteady_*` scenarios model an untrained singer (seeded, deterministic;
truth = the intended notes): per note a slow wander of +-50-80 cents (two
slow sines, growing from 15 % to full over 350 ms), fast jitter +-10-20
cents, irregular vibrato 0-25 cents at 4.5-6.5 Hz fading in after 250 ms,
and on 40 % of articulated notes a scoop (60-150 cents below, or 60-100
above, 30-70 ms). `unsteady_sustained`: six 1.2-1.6 s notes;
`unsteady_melody_detached`: 16 notes with "normal" (60-120 ms gap) and
"soft" (9-15 dB dip, no silence; truth onset = dip centre)
re-articulations, repeated pitches included; `unsteady_melody_legato`: two
breaths of legato notes (30-70 ms portamento, no level change; truth onset =
portamento midpoint), whole tones, thirds, fourths and two semitone steps.

The `voice_*` beatbox scenarios use a second, deliberately different drum
family (`voiceDrum()` in `tests/support/m2m/test/Drums.h`): plosive "b/p"
kicks with a 75-125 Hz voiced body, "pf/k" snares (1-6 kHz noise, weak
tone), "ts" hats (4-10 kHz fricative), multi-burst claps, with wide random
variation of spectrum, length and level and a quiet breath/lip pre-roll
before the hit. `tests/unit/beatbox/CrossFamilyTests.cpp` checks the
classifiers on three families (the beatbox unit tests' own synth, the
harness drums and the voice family).

Conventions:

- Melody truth notes span the sound, including its 15 ms attack and 30 ms release.
- `major_scale_legato` has no gaps: each note's offset equals the next onset.
- `glide` truth is the start note until the glide begins and the end note
  from the moment the glide arrives; the glide itself is scored by the glide
  check (below).
- `noisy_20db_snr` uses pink noise; the SNR is relative to the RMS of a sustained note.
- Drum hits use GM notes (kick 36, snare 38, clap 39, closed hat 42, open hat 46)
  with `offsetSec == onsetSec`. The onset is the first sample of the synthetic hit.
  Beat patterns are monophonic (one sound at a time, as a beatboxer would make them).

## Metrics

Detections are matched one-to-one to truth notes with a maximum-cardinality
matching: the onsets must be within the tolerance (default 50 ms, inclusive),
and the MIDI note must match exactly. Closer onsets are preferred.

| metric | meaning |
|--------|---------|
| precision / recall / F1 | note-level, pitch-exact. No truth and no detections gives 1/1/1 |
| onset-only F1 | same matching, ignoring pitch |
| meanAbsOnsetErrorMs / maxAbsOnsetErrorMs | over matched pairs (null if none) |
| meanSignedOnsetErrorMs | detected − truth; positive = late (latency) |
| meanAbsOffsetErrorMs | over matched pairs whose truth has offset > onset (so not drum hits) |
| falseTriggersPerMinute | detections that match no truth onset even ignoring pitch, per minute of audio |
| octaveErrors / wrongPitch | unmatched truth/detection pairs that coincide in time but differ by ±12/±24 semitones / any other interval |
| confusion | `truth note → detected note → count`; row `"spurious"` = detections with no truth, column `"missed"` = truth with no detection |
| glideChecks / glideFailures / glidePassingNotes | see "Glides" below (only with glide segments) |

### Glides

A semitone-quantising tracker cannot follow a continuous glide with a single
switch at some reference time, and stepping through the notes in between
is legitimate. So a glide is not scored by a split point. Truth files (and
scenarios) can list glide segments `{ startSec, endSec, fromNote, toNote }`:

- truth notes are the start note (until `startSec`) and the end note with
  onset `endSec` (when the target pitch is reached);
- detections starting inside the glide (after `startSec`, up to
  `endSec` + tolerance) whose pitch lies strictly between the two notes are
  *passing notes*: neither hits nor false triggers;
- each glide is checked on the notes sounding from `startSec` to
  `endSec` + tolerance: the first is `fromNote` and the last `toNote`,
  pitches move monotonically in the glide's direction, at most
  |toNote - fromNote| + 1 notes, never two at once and no gaps (each note
  ends within 1 ms of where the next starts).

A broken rule counts one `glideFailure` (with a description in
`glideProblems`); baselines gate it with `maxGlideFailures`. This was
preferred over a truth of chromatic steps at the semitone crossings: with a
10 ms stability wait and ~20 ms detection delay, a 150 ms fifth (21 ms per
semitone) cannot be followed step by step, and skipping steps is musically
fine.

## File formats

### Truth (`*.truth.json`)

```json
{
  "version": 1,
  "name": "basic_beat_120bpm",
  "sampleRate": 48000,
  "durationSec": 4.75,
  "notes": [
    { "onsetSec": 0.25, "offsetSec": 0.25, "note": 36 },
    { "onsetSec": 0.5,  "offsetSec": 0.5,  "note": 42 }
  ]
}
```

Only `notes[].onsetSec` and `notes[].note` are required; a missing `offsetSec`
equals `onsetSec` (drum hits). Notes are sorted by onset on reading. An
optional `"glides": [{ "startSec", "endSec", "fromNote", "toNote" }]` array
marks glides (see Glides). Use this format for real-recording corpus files
too.

### Baseline (`--baseline` / `--write-baseline`)

```json
{
  "version": 1,
  "mode": "melody",
  "blockSize": 256,
  "toleranceMs": 50,
  "tolerance": { "f1": 0.02, "onsetErrorMs": 2.0, "falseTriggersPerMinute": 1.0 },
  "scenarios": {
    "sustained_notes": {
      "f1": 1.0, "meanAbsOnsetErrorMs": 12.3, "falseTriggersPerMinute": 0.0,
      "minF1": 0.98, "maxMeanAbsOnsetErrorMs": 14.3, "maxFalseTriggersPerMinute": 1.0
    }
  }
}
```

- `f1`, `meanAbsOnsetErrorMs`, `falseTriggersPerMinute`: measured when written (informational).
- `minF1`, `maxMeanAbsOnsetErrorMs`, `maxFalseTriggersPerMinute`,
  `maxGlideFailures` (scenarios with glides only): the gates.
  `--write-baseline` sets them to measured ∓ `tolerance` (an existing
  `--baseline`'s tolerance is reused), then clamps them to the optional
  top-level `"limits"` object (`minF1`, `maxMeanAbsOnsetErrorMs`,
  `maxFalseTriggersPerMinute`): the PLAN.md requirements a gate may never be
  looser than. Edit them by hand to tighten or loosen a gate;
  `null` or a missing field disables that gate (the onset gate is null when a
  scenario has no matches, e.g. `silence`).
- `knownLimitation` (text): the scenario is known to miss a PLAN.md target;
  its gates are measured ∓ tolerance without the limits, so it cannot get
  worse but is not required to meet the target. Kept by `--write-baseline`
  when rewriting from `--baseline`.

The committed gates are `tests/baselines/melody.json` (default settings =
the plugin's defaults: Follow pitch, Stability 40 %; limits: F1 ≥ 0.9,
mean onset error ≤ 30 ms, false triggers ≤ 0.5/min),
`tests/baselines/melody_lock.json` (Note lock, defaults otherwise, scored
with `--tolerance-ms 100`: Lock deliberately trades note-on latency for the
right note, so it is gated on pitch correctness; limits F1 ≥ 0.9, mean
onset error ≤ 60 ms, ≤ 0.5/min) and `tests/baselines/beatbox.json` (F1 ≥
0.95, ≤ 20 ms, ≤ 0.5/min). They run in ctest (`m2m_cli_gate_melody`,
`m2m_cli_gate_melody_lock`, `m2m_cli_gate_beatbox`) and in CI. The Lock gate
command is
`m2m-cli eval --mode melody --set follow=lock --tolerance-ms 100 --baseline tests/baselines/melody_lock.json`
(a baseline does not store engine settings; the `--set` and tolerance must
be given again, also with `--write-baseline`). Only
deterministic metrics are gated (no wall-clock time); the core library and
the harness are built with `-ffp-contract=off`, and gcc and clang give
identical metrics.
- A scenario missing from the baseline is reported but not gated. A `mode`
  mismatch is a usage error; a different `blockSize`/`toleranceMs` only prints a note.

Workflow after changing DSP code: run `eval --baseline`; if a change is an
intended improvement, re-create the baseline with
`eval --mode M --baseline tests/baselines/M.json --write-baseline tests/baselines/M.json`
(keeps tolerance, limits and known-limitation notes) and commit it with the
change.

### Takes (Record take)

The plugin and standalone app's **Record take** button writes one folder
per take to `~/Music/MICtoMIDI Takes/<YYYY-MM-DD_HH-MM-SS>_<mode>/`
(`juce::File::userMusicDirectory`; `-2`, `-3` … is appended if the name
exists):

| file | contents |
|------|----------|
| `take.wav` | mono 32-bit float WAV at the session sample rate: the analysis input exactly as the engine saw it (inputs summed to mono, after input gain) |
| `detected.mid` | every MIDI event the plugin sent during the take, format 1, 120 bpm, 960 ppq |
| `detected_events.csv` | the same events with exact sample positions: `sample,type,channel,note,velocity` (`type` = `on`/`off`/`bend`; a `bend` row has note 0 and the 14-bit pitch-bend value, 8192 = centre, in the last column) |
| `take.json` | metadata (below) |
| `README.txt` | "Describe what you sang and what went wrong in take.json → notes, then zip this folder and send it." |
| `replay.mid`, `truth.json` | written later by `m2m-cli take` |

`take.json`:

```json
{
  "format": "mictomidi-take", "version": 1,
  "notes": "",                                   // the user's description (Add note…)
  "app": { "name": "MICtoMIDI", "version": "0.1.0", "pluginFormat": "Standalone" },  // or "VST3", "AU"
  "created": "2026-12-07T10:15:02.123Z",
  "mode": "melody", "modeAtStop": "melody",
  "sampleRate": 48000.0, "blockSize": 512, "latencySamples": 1037,
  "numSamples": 187200, "durationSec": 3.9,
  "droppedSamples": 0, "droppedEvents": 0, "midiEvents": 12,
  "audio": { "file": "take.wav", ... }, "midi": { "file": "detected.mid", "events": "detected_events.csv", ... },
  "parameters": { "mode": 0.0, "input_gain": 0.0, "mel_min_hz": 80.0, ... },   // every parameter at the start
  "calibration": "...",                          // beatbox calibration string, "" if none
  "paramChanges": [ { "sample": 96000, "timeSec": 2.0, "id": "mel_transpose", "value": 2.0 } ],
  "flushes": [ 144000 ]                          // bypass flushes (sample positions)
}
```

Sample positions count from the first sample of `take.wav`. Starting a take
flushes held notes and resets the engines (the flush is sent before the take
begins and is not part of it), so the replay starts from the same state as
the plugin. Parameter values are the plugin's real values (dB, Hz, ms,
choice index, 0/1). If the recorder's buffers overflowed (`droppedSamples` >
0: the writer thread stalled for more than ~4 s) the missing audio is
silence in `take.wav` and the replay is not expected to match.

Edge cases (checked by `m2m_take_test`, run by ctest): a host
`prepareToPlay` during a take (e.g. a sample rate change) ends and saves it
at the rate it was recorded at; the next take uses the new rate. If the
take folder can't be created (missing or unwritable Music folder, a file in
the way, a too-long path) `Record take` shows the reason and records
nothing. If writing `take.wav` fails mid-take (disk full) the incomplete
take is deleted and reported as an error; to exercise that path, point
`M2M_TAKE_TEST_SMALL_DIR` at a small file system (e.g. a 256 KB tmpfs)
when running `m2m_take_test`.

### Report (`--report`)

`run` reports have `tool`, `version`, `command`, `mode`, `blockSize`,
`toleranceMs`, `input`, `run` (sample rate, blocks, latency, mean/max block
µs, realtime factor), `notes`, and with `--truth` also `metrics` and
`onsetOnly`. `eval` reports have `scenarios: [{ name, metrics, onsetOnly, run }]`,
`summary` (mean F1, mean onset-only F1, worst F1) and, with `--baseline`,
`baseline: { path, passed, failures }`. Non-finite values are written as `null`.
