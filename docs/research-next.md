# Research: similar products and next candidate features

Status: research notes (December 2026), not a plan. Written from a short web
and GitHub survey (about a dozen searches) plus a reading of the current
`NoteTracker` Note-lock code. Some claims could not be verified first-hand;
they are marked **(unverified)**, and *What I could not verify* at the end
lists them. Several sites (core.ac.uk, musictech.net and the c4dm/pyin
GitHub repository) could not be reached from the research session, so their
details come from search-result summaries or from memory of the published
papers.

Product rule observed throughout: everything proposed below is
deterministic DSP (state machines, filters, histograms, fixed-parameter
HMM/Viterbi decoding, nearest-centroid). Nothing needs a trained model.

---

## 1. Survey

| Project | What it does | Features relevant to MICtoMIDI | Licence / price |
|---|---|---|---|
| **Vochlea Dubler 2** | Real-time voice → MIDI (app + DAW plug-in), the closest commercial match | Pitch mode with **IntelliBend** (holds the note until you bend away on purpose) and **TruBend** (bend follows the voice), bend range 1–12 st; **key detection** ("Sing In Notes": sing the notes and it picks a key that fits, or match the closest key to the input); 15 scales plus custom scales; **Chord mode** (14 chord modes, voice → polyphonic chords, bend can apply to melody, chords or both); **Trigger mode** for beatbox/mouth sounds, trained with up to 12 examples per trigger, default kick C1 / snare D1 / closed hat F#1. Reviews say it is better for beats than for pitch. Recent versions are software-only and work with any dynamic mic. | Commercial; about $219–249, Studio Kit about $329 (prices vary by source and date) |
| **Vochlea DubBox** | Mobile app: beatbox → drum loops | Trains on the user's own sounds | Commercial |
| **imitone** | Real-time voice → MIDI (standalone, later plug-in) | "Tone stabilizer", **vibrato control**, pitch glide, pitch bend, loudness → expression; scale picked from the on-screen keyboard; auto key/scale detection and a percussion mode were on its roadmap; one reviewer measured 6.6 ms latency **(unverified, single review)** | Commercial, sold through itch.io (still in beta/early access) |
| **Jam Origin MIDI Guitar 3** | Guitar → polyphonic MIDI/MPE in real time | **MPE output** (per-note pitch bend and pressure), separate mono-lead tracking, a "Hex" version for hexaphonic pickups. Vendor says latency is comparable to hardware; no independent measurement found. Whether its tracker is ML-based is not public. | Commercial, roughly $10–150 by edition; MG3 in open beta |
| **Sonivox Pitch2MIDI, Synodeia, WIDI, Beat Bars A2M** | Real-time monophonic audio → MIDI plug-ins | Basic pitch → note, some pitch bend | Commercial |
| **Celemony Melodyne** | Offline note-blob analysis and editing | Note segmentation that keeps vibrato and drift inside one blob; separation tool; audio → MIDI export | Commercial (offline, not real-time) |
| **Ableton Live** "Convert Melody/Drums/Harmony to MIDI" | Offline audio → MIDI clip | The user can move transient markers before conversion to control where notes split | Bundled with Live |
| **Logic Flex Pitch / Cubase VariAudio** | Offline monophonic pitch editing, export to MIDI | VariAudio can export pitch bend. Forum users say it "falls down on notes with a lot of vibrato" (anecdotal), so offline tools struggle with the same problem we have | Bundled with the DAW |
| **pYIN + Tony** (Mauch, Dixon et al., QMUL) | Offline F0 (pYIN) + note transcription (Tony) | pYIN: YIN candidates + **HMM/Viterbi** smoothing of F0, no training. Tony: **note HMM** (per pitch: attack / stable / silent states) Viterbi-decoded over the pYIN track, plus onset splitting on amplitude rises. Deterministic with fixed parameters. | GPL (Vamp plug-in); pYIN also in librosa (ISC) |
| **aubio** | C library: onset, pitch (YIN, YINFFT, MComb…), tempo, `aubionotes` | Real-time notes from pitch plus onset, silence gate, minimum IOI | GPL-3.0 |
| **Essentia** `Vibrato` | Vibrato rate (Hz) and extent (cents, default max 250) from a pitch contour | Reference for vibrato rate/extent estimation | AGPL (reference only, see PLAN §13) |
| **cycfi/hz_audio_to_midi** (Cycfi Q library) | Multichannel pitch → MIDI for hex guitar pickups | Bitstream-autocorrelation pitch, onset handling, low latency | GPL-3.0 |
| **sevagh/pitch-detection** | C++ YIN/MPM/pYIN implementations | Reference implementations | MIT |
| **feathVR/PitchToMIDI**, small JUCE projects | Real-time audio → MIDI with JUCE | Small hobby projects, nothing new | MIT |
| **sfztools/beatbox-juce** | JUCE beatbox → drums | Live drum triggering into SFZ/MIDI | GPL-3.0 |
| Out of scope (ML): **CREPE**, **Spotify basic-pitch**, **NeuralNote**, UltraSinger, Deepbeat, Dubler's own classifier (likely ML **(unverified)**) | Neural pitch, transcription or beatbox classification | Listed only to show what exists. CREPE, basic-pitch and NeuralNote are neural networks and break the product rule. | Various |

What MICtoMIDI already has that some of these lack: per-user nearest-centroid
calibration (up to 16 examples per class, more than Dubler's 12), Note
lock, a stability macro, take recording with exact replay, a CI regression
gate, a reported latency, and toms in the classifier (off by default).

What they have that MICtoMIDI lacks (deterministic and feasible): key
detection, a chord mode, a vibrato-amount control on the bend, an
IntelliBend-style "hold until a deliberate bend" mode, expression CC
output, MPE, and HMM/Viterbi note decoding.

---

## 2. Ranked candidate features and refinements

Ranked by user value relative to effort, with the known Note-lock bug
first.

### 1. Vibrato-aware Note lock (the known bug, see §3)
- **User value:** high. Trained singers use wide vibrato, and today Note
  lock turns one held note into several. That undermines Note lock's
  "one note per syllable" promise.
- **Approach:** estimate the vibrato centre from the last peak and trough
  of the pitch track instead of short flat windows (details in §3).
- **Effort:** S–M.
- **Latency risk:** none for notes without vibrato (the current settle rule
  still decides them). A note that starts with wide vibrato is chosen after
  about one half-cycle (~70 ms at 7 Hz). Today's fallback already waits up
  to 60 ms after the window fills, so the worst case is about the same.
- **Test:** new scenarios `wide_vibrato` and `wide_vibrato_legato` (§3)
  added to `melody` and `melody_lock`; unit test over start phases.

### 2. Vibrato amount and IntelliBend-style hold for pitch-bend output
> **Status: done** (`bendVibrato` 0–100 % and `bendMode` Follow/Hold;
> plugin `mel_bend_vibrato`, `mel_bend_mode`; see docs/m2m-cli.md,
> "Vibrato amount and bend mode"). Differences from the plan below: the
> amount goes to 100 % (not 150 %), and Hold centres the whole bend while
> disengaged (vibrato included), as IntelliBend does; the vibrato amount
> applies once a slide has engaged it.

- **User value:** high for people who already use bend output. Dubler
  (IntelliBend vs TruBend) and imitone (vibrato control) both offer this,
  and today our bend reproduces all of the voice's vibrato or none of it
  (dead zone).
- **Approach:** split the pitch into a centre (the vibrato-centre estimator
  from #1, or a one-pole average when no vibrato is detected) and a
  vibrato part. Bend = (centre − note) + `vibratoAmount` × (pitch − centre),
  with `vibratoAmount` from 0 to 150 %. "Hold" mode: the centre's bend is
  sent only after it has moved more than the dead zone for more than N ms,
  so slides come through and wobble does not.
- **Effort:** S once #1 exists.
- **Latency risk:** none for note-ons. The bend is only as late as the
  centre estimate (about half a vibrato period for the vibrato part, which
  stays live).
- **Test:** extend the existing bend checks in docs/m2m-cli.md ("Pitch
  bend") with assertions on the bend signal: at amount 0 the bend's RMS on
  `vibrato` and `wide_vibrato` is below 10 ct; at amount 100 % the measured
  extent is within ±15 % of the synthetic extent; on `glide` the bend still
  reaches the target within X ms. Keep the message-rate bound (≤ 250/s).

### 3. Key detection / "Sing in notes" scale learning
> **Status: done, suggest-only** (`m2m::KeyDetector`; *Listen for key* +
> *Apply* in the plugin's *Scale & bend* group; `m2m-cli key`). Krumhansl–
> Kessler correlation over a duration-weighted histogram of the engine's
> unsnapped pitch while a note sounds, accumulated since the button was
> pressed (no sliding window). Unit tests: all 24 keys from a tonal tune,
> relative/parallel ambiguity (bare scale run → low confidence), confidence
> vs. material, transposition, reset; ctest `m2m_cli_key_detect` on
> generated melodies; an RT allocation check. Passive: every melody gate is
> unchanged. Not done: custom scales (ScaleSnap has a fixed set; the "notes
> held" are fitted to the smallest ScaleSnap scale containing them, shown
> by `m2m-cli key` only, not in the UI) and a 24-key synthetic-audio gate.

- **User value:** medium–high. Scale snap is our strongest fix for unsteady
  singers, but the user has to know the key. Dubler offers this; imitone
  had it on its roadmap.
- **Approach:** a pitch-class histogram weighted by duration (from note-ons
  and held notes, or from confident pitch frames) over the last N seconds,
  correlated with the 24 Krumhansl–Kessler (or Temperley) key profiles; the
  best match wins. "Sing in notes" mode: a set of the pitch classes sung
  while the button is held becomes a custom scale. This is classic
  deterministic MIR. It runs on the message thread or at a low rate, needs
  no allocation, and never moves the audio path.
- **Effort:** S–M (core ~150 lines, a UI button, a "suggested key" label).
  It should suggest and never silently change the scale mid-take.
- **Latency risk:** none (it is not in the note path).
- **Test:** new harness check `key_detect` on synthetic melodies in all 24
  keys (scale degrees with tonic emphasis, built from the existing
  `voiceLike` tone generator), plus the unsteady scenarios. Gate: correct
  key ≥ 90 %, relative major/minor confusions reported separately.

### 4. Expression CC output (level, brightness, vowel)
- **User value:** medium–high. It makes voice a performance controller and
  not only a note source (Dubler's pitch-to-CC and envelope controls,
  imitone's loudness → expression; the exact Dubler CC set is
  **(unverified)**).
- **Approach:** CC11/CC2 from the existing envelope follower (dB → 0–127
  with the velocity curve). CC74 from spectral centroid or from an
  LPC-based F1/F2 vowel position (open/closed vowel, front/back vowel).
  Rate-limited and smoothed like the bend (the 4 ms limit already exists).
  Later: MPE (per-note bend + CC74 + pressure on a member channel), already
  noted in PLAN §4.
- **Effort:** M (level CC is S; LPC formants M; MPE M).
- **Latency risk:** none for notes. CCs lag by their smoothing (5–20 ms),
  which is fine for expression.
- **Test:** harness assertions on `dynamics` (CC follows the ±dB steps
  monotonically, within 1 dB → CC step) and `voice_formants` (vowel CC
  separates a/o/i/e consistently), a message-rate bound, and RT allocation
  tests (`tests/rt`).

### 5. Chord mode (diatonic harmoniser on the sent note)
- **User value:** medium. One voice plays pads and chords. This is Dubler's
  headline "Chord mode".
- **Approach:** a pure MIDI-domain mapping. For each melody note, emit a
  triad or seventh built on that degree of the selected scale (or fixed
  intervals, or a user-chosen voicing), with voice-leading by smallest
  movement from the previous chord. Note-off, retrigger and legato rules
  apply to the whole chord. No DSP change at all.
- **Effort:** S.
- **Latency risk:** none.
- **Test:** unit tests on the mapping (every degree of every scale, the
  voice-leading rule, no stuck notes when a legato change or a mode switch
  happens mid-chord); the harness scores melody on the root only, and
  checks pairing of note-on/off for chords.

### 6. Online HMM/Viterbi pitch smoothing (octave errors), pYIN style
- **User value:** medium. PLAN §4 and §12 already keep this in reserve for
  octave errors on breathy or low voices.
- **Approach:** take the 2–4 best MPM/YIN candidates per hop (period, clarity)
  as observations. A fixed HMM over pitch bins (e.g. 1/5 semitone, voiced
  and unvoiced) with a transition cost that grows with the jump size and a
  fixed octave-jump penalty. **Fixed-lag Viterbi** (decide frame t − L, with
  L = 2–4 hops) keeps it streaming and allocation-free (preallocated
  trellis ring). Deterministic with fixed parameters.
- **Effort:** M–L (the candidate extraction in MPM/YIN, the decoder, tuning).
- **Latency risk:** real. L hops are added (~3–6 ms at hop 64–128 at 48 kHz),
  and `latencySamples()` must include them. It could be an option (on with
  Stability ≥ 0.6) instead of the default.
- **Test:** `weak_fundamental`, `low_male_range`, `voice_formants`,
  `noisy_20db_snr`: octave-error rate must not rise, and should fall on a
  new `breathy_low` scenario (strong 2nd harmonic, breath noise). The full
  gate must hold within latency tolerance.

### 7. Beatbox: "multi-prototype" calibration and per-class thresholds
- **User value:** medium. Users who make two kinds of kick (e.g. a lip kick
  and a throat kick) currently average them into one centroid that matches
  neither well.
- **Approach:** allow up to 2–3 centroids per class (the user records them
  as "Kick A / Kick B", or the class's examples are split by a
  deterministic 2-means with a fixed seed and a fixed iteration count).
  Classification stays nearest-centroid. **This needs a product decision:**
  automatic 2-means may count as "training"; user-labelled sub-classes
  clearly do not. Also expose a per-class reject distance next to the
  existing sensitivity, and make toms easy to turn on in the calibration flow.
- **Effort:** S (sub-classes) to M (auto split and UI).
- **Latency risk:** none (same classification window).
- **Test:** a synthetic `two_kicks` scenario (pitch-drop kick plus a
  noisier kick) through calibration in the harness; the confusion matrix
  must not get worse on the existing 17 beatbox scenarios.

### 8. Tony-style note HMM as an alternative tracker (research spike)
- **User value:** uncertain. It is the principled version of what the
  NoteTracker does by hand, and it handles vibrato, scoops and drift in one
  model. But our hand-written tracker already scores F1 ≈ 0.98 with the
  100 ms window in Lock, and the real-time decoder needs lag.
- **Approach:** per MIDI note (or per scale note), states attack → stable →
  (silent); a stable state accepts a wide pitch range (vibrato), and
  note-to-note transitions are weighted by interval and need a silent or
  attack state. Online fixed-lag Viterbi.
- **Effort:** L.
- **Latency risk:** high (a lag of tens of ms is needed for the decoding to
  beat the current rules). Only worth a spike in `m2m-cli` (offline first)
  to see whether it beats the current rules on the unsteady and vibrato
  scenarios.
- **Test:** run it as a third `follow` mode in the harness against all
  melody scenarios and the take corpus; adopt only if it wins at the 50 ms
  window without a latency rise.

Not ranked: delay-to-grid (already PLAN Phase 8); auto-calibration from a
take (the existing calibration flow is fine).

---

## 3. Fix: wide fast vibrato in Note lock

> **Status: done** (`VibratoTracker`, NoteTracker Lock rules; see
> docs/m2m-cli.md "Note lock"). The mechanism below was confirmed by the
> new scenarios: the note is chosen at a peak or trough, then flips between
> the two neighbours (`wide_vibrato`, Lock: 428 false triggers/min,
> F1 0.02 before; 0/min after, one note per tone; `wide_vibrato_legato`
> F1 0.04 → 1.0). One part of the plan did not hold: at the onset a vibrato
> peak cannot be told from the end of a scoop until the pitch turns back
> (10-20 ms later), so "stop accepting a flat window at an extremum" would
> delay every scooped note. With vibrato at full depth from the first frame
> the note can therefore still be the neighbour (`wide_vibrato` F1 0.11,
> known limitation); vibrato that builds up after the onset gets the centre
> note (`wide_vibrato_buildup` F1 1.0, as before).

### Likely mechanism (from reading `core/src/melody/NoteTracker.cpp`; not yet confirmed by a run)

1. **The settle rule picks a vibrato extremum.** The note-on waits until the
   last `lockSettleMs` (15 ms) of pitch are "flat": trimmed spread ≤ 60 ct
   and least-squares slope ≤ 4.5 st/s. On a 7 Hz, ±100 ct vibrato the slope
   at a zero crossing is 2π·7·1 ≈ 44 st/s, so the window never passes there.
   A 15 ms window **centred on a peak or trough** does pass, though: spread
   ≈ 5 ct, slope ≈ 0. So the note is chosen at an extremum, which is ~1
   semitone off centre, and snaps to the neighbouring note.
2. **The leap escape then flips between the extremes.** After the note-on,
   `lockCentre` = that median (the extremum). The distance d = pitch −
   lockCentre then swings from 0 to −2 st. For |d| > 0.6 st the
   one-pole centre **pauses** (the portamento guard), so it does not recover
   towards the true centre. d < −1.2 st lasts ~60 ms of each 143 ms cycle
   (> `lockLeapMs` 20 ms). The settle check then passes at the opposite
   extremum, |median − centre| ≈ 2 st > 1.2 → Note Off + Note On on the
   other neighbour, and the cycle repeats.
3. The same arithmetic explains the threshold: at ±50 ct the full swing is
   1.0 st < 1.2, so nothing fires (the `vibrato` scenario passes). At ±70 ct
   the swing is 1.4 st and d < −1.2 holds for ~36 ms per cycle, so it starts
   to fire. That matches the reported ±70–100 ct range.

(Possible minor contributor: vibrato-induced amplitude modulation through
formants, which the Lock retrigger boost makes easier to mistake for a
re-articulation. `tremolo_vibrato` (±3 dB) passes, so this is secondary.)

**Step zero:** reproduce this with a scenario before changing code (see
*Tests*). If the run shows a different mechanism, revisit.

### Recommended approach: a peak/trough vibrato-centre tracker

A small streaming component (`VibratoCentre`, JUCE-free, allocation-free):

- Feed it every confident pitch frame (in semitones). Track local extrema
  with a hysteresis of ~15 ct, so jitter does not count as an extremum.
- Keep the last 2–4 extrema with their times. Vibrato is **present** when
  the last three alternate (max, min, max or the reverse), each half-period
  is between 40 and 125 ms (4–12.5 Hz), and each extent is between 30 and
  250 ct (Essentia uses a 250 ct maximum).
- **Centre** = mean of the last peak–trough midpoints (or (max + 2·min +
  max)/4 over three extrema, which cancels a linear drift). **Extent** =
  half of peak − trough.

Use it in Note lock in three places:

1. **Choosing the note.** If vibrato is present (or the pitch has alternated
   direction at least twice since the onset), do not use the flat-window
   rule. Choose the note from the vibrato centre as soon as one peak and one
   trough exist (~½ period, ~70 ms at 7 Hz, ~90 ms at 5.5 Hz). Also stop
   accepting a "flat" window that sits at a local extremum while the pitch
   is oscillating. Notes without vibrato do not change.
2. **Leap reference.** While vibrato is present, set `lockCentre` from the
   vibrato centre instead of the paused one-pole average, and test leaps on
   the **centre** (a new centre more than `lockLeapSemitones` from the
   note's centre for `lockLeapMs`), not on the instantaneous pitch. A real
   legato step with vibrato moves the centre. Vibrato alone never does.
3. **Bend output** (feature #2): the same centre gives the "vibrato amount"
   split for free.

Why this one: it fixes the root cause (wrong centre and wrong reference)
with ~100 lines and four constants that are easy to explain. It adds no
latency to notes without vibrato. It is deterministic and easy to unit-test.
An HMM (#6, #8) would also handle it, but at much higher effort and with
added lag for every note.

Alternatives considered:
- **Raise `lockLeapSemitones` adaptively** (threshold = max(1.2, extent +
  0.3)). It is a one-line mitigation for the leap flips, but it does not fix
  the wrong first note (mechanism 1), and it weakens whole-tone legato in
  vibrato. Possible as a stopgap only.
- **Longer settle window covering a full period** (mean over ~1/4.5 Hz ≈
  220 ms). Simple, but it delays every note. Rejected.
- **Low-pass the pitch at ~3 Hz for the leap test.** It adds a group delay
  of ~50–100 ms to legato leaps and leaves residual ripple at ±100 ct.
  Worse than extremum midpoints.
- **Tony-style note HMM** (stable state with a wide pitch distribution).
  Principled, but L effort plus lag (#8).

### Tests

- New synthetic scenarios (in `tests/support/src/Scenarios.cpp`, using the
  existing `vibratoTone`):
  - `wide_vibrato`: 6 held notes, extents ±70/±85/±100 ct × rates 5.5/7/8
    Hz, each starting at a different vibrato phase (0, π/2, π, 3π/2, so the
    onset lands on an extremum and on a zero crossing). Truth: one note each.
  - `wide_vibrato_legato`: wide vibrato (±80 ct, 6.5 Hz) with whole-tone
    and minor-third legato steps, so the leap escape must still fire on real
    steps and only on them.
  - Optionally `wide_vibrato_tremolo`: ±90 ct with ±3 dB AM, which checks
    the retrigger path.
- Unit test (NoteTracker tests): for start phases 0..2π in π/8 steps and
  extents of 50–100 ct, Note lock emits **exactly one** note-on, and it is
  the centre note.
- Gates: `melody_lock` baseline F1 = 1.0 on the new scenarios with 0 false
  triggers; no regression elsewhere (in particular `glide`, `scoop_ups`,
  `major_scale_legato`, `unsteady_*` and the take corpus); reported
  `latencySamples()` unchanged. Run Free mode too: the bug is reported for
  Lock, but Free's hysteresis (60 ct) is also below a ±100 ct swing, and the
  numbers should be written down even if Free is left as it is.

---

## 4. What I could not verify

- Dubler 2 details beyond review and search summaries: the exact CC and
  envelope outputs, whether its trigger classifier is ML, and current
  pricing. Its review pages could not be fetched from this session.
- imitone's current feature set (no official feature list found; the
  sources are a review and forum posts) and its 6.6 ms latency (one review).
- Whether MIDI Guitar 3's tracker is ML-based. Its latency claims are
  vendor-only.
- Tony/pYIN note-HMM specifics (state layout, pitch-bin size, the
  stable-state pitch spread, how it treats vibrato). The paper (core.ac.uk)
  and the c4dm/pyin source were not reachable. The description above is
  from search summaries and memory of the papers. Read MonoNoteParameters
  in c4dm/pyin before implementing #6 or #8.
- How Ableton/Logic/Melodyne segment vibrato internally (not public); only
  user anecdotes were found.
- The Note-lock mechanism in §3 is derived from reading the code and doing
  the arithmetic, **not from a run**. The first implementation step is to
  reproduce it with `wide_vibrato`.
- "Billboard" as a beatbox-to-MIDI tool: nothing relevant found under that
  name.

---

## 5. Sources

Products and reviews
- Sound On Sound, Vochlea Dubler 2 review: https://www.soundonsound.com/reviews/vochlea-dubler-2
- MusicTech, Dubler 2 review (via search summary): https://musictech.net/reviews/software-instruments/vochlea-dubler-2-review/
- MusicRadar, Dubler 2: https://musicradar.com/news/vochlea-dubler-2-audio-to-midi
- Synthtopia, Dubler 2: https://www.synthtopia.com/content/2021/10/04/dubler-2-turns-your-voice-into-a-midi-controller/
- EDM.com, Dubler 2: https://edm.com/gear-tech/innovative-music-production-tool-dubler-2-voice-midi-real-time/
- MusicRadar, Vochlea DubBox: https://www.musicradar.com/music-tech/beatbox-your-ideas-into-reality-with-vochleas-dubbox-an-app-that-converts-your-voice-into-drum-loops
- Ask.Audio, imitone review: https://ask.audio/articles/review-imitone---mind-to-melody-software
- imitone devlog: https://imitone.itch.io/imitone/devlog/363796/0111-save-and-load-multi-voice
- KVR forum, imitone thread: https://www.kvraudio.com/forum/viewtopic.php?p=6515474
- Jam Origin: https://jamorigin.com/ and https://www.jamorigin.com/technology/
- KVR, MIDI Guitar: https://www.kvraudio.com/product/midi-guitar-by-jamorigin
- KVR, Sonivox Pitch2MIDI: https://www.kvraudio.com/news/sonivox-announces-pitch2midi---real-time-audio-to-midi-conversion-plugin-32347
- Ableton manual, Converting Audio to MIDI: https://www.ableton.com/en/manual/converting-audio-to-midi/
- LANDR, audio-to-MIDI tools overview: https://blog.landr.com/audio-to-midi
- Steinberg forum, Melodyne vs VariAudio: https://forums.steinberg.net/t/melodyne-5-v-steinberg-variaudio-and-audio-editor/692964
- KVR forum, vocal pitch bend to MIDI: https://www.kvraudio.com/forum/viewtopic.php?p=7898979

Research and libraries
- pYIN / Tony project page: https://code.soundsoftware.ac.uk/projects/pyin
- c4dm/pyin (GitHub): https://github.com/c4dm/pyin
- Tony paper (Mauch et al., TENOR 2015): https://core.ac.uk/download/30696897.pdf
- Cheng, Dixon, Mauch, note tracking (EUSIPCO 2015): https://webspace.eecs.qmul.ac.uk/s.e.dixon/pub/2015/ChengDixonMauch-EUSIPCO2015-NoteTracking.pdf
- Nishikimi et al., HMM singing note estimation (ISMIR 2016): https://archives.ismir.net/ismir2016/paper/000004.pdf
- Essentia Vibrato: https://essentia.upf.edu/reference/std_Vibrato.html
- Yang, vibrato/portamento PhD thesis (QMUL): https://qmro.qmul.ac.uk/xmlui/bitstream/123456789/24857/1/YANG_Luwei_Final_PhD_210417.pdf
- US patent 8494842, vibrato detection in sung-melody transcription: https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8494842
- aubio: https://github.com/aubio/aubio
- cycfi/hz_audio_to_midi: https://github.com/cycfi/hz_audio_to_midi
- sevagh/pitch-detection: https://github.com/sevagh/pitch-detection
- feathVR/PitchToMIDI: https://github.com/feathVR/PitchToMIDI
- sfztools/beatbox-juce: https://github.com/sfztools/beatbox-juce
- Out of scope (ML), for reference: https://github.com/spotify/basic-pitch, https://github.com/DamRsn/NeuralNote, https://github.com/eupston/Deepbeat-beatbox2midi
