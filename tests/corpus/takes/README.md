# Real-take corpus

Every folder here is a take recorded with MICtoMIDI's **Record take** button
plus a hand-corrected `truth.json`. Together they form a regression gate on
real voices (the scenario gates in `tests/baselines/` are synthetic).

The gate runs in ctest (`m2m_cli_gate_corpus`) and in CI only when at least
one folder has a `truth.json`, so an empty corpus keeps CI green.

## Turning a take into a test

1. Copy the take folder in (keep or shorten its name; the name is the key in
   the baseline): `tests/corpus/takes/<name>/` with `take.wav`, `take.json`,
   `detected.mid`, `detected_events.csv`.
2. Check the take replays as the user heard it:
   `m2m-cli take tests/corpus/takes/<name> --expect-identical`
   (a difference means the engine has changed since the take was recorded,
   or the take was recorded by a build whose parameter mapping differs).
3. Pre-fill the ground truth from what the plugin sent:
   `m2m-cli take tests/corpus/takes/<name> --write-truth`
4. Correct `truth.json` by hand, listening to `take.wav` (and reading the
   user's `notes` in `take.json`):
   - **Melody:** one entry per note that was *sung*: `onsetSec` where the
     note starts in the audio (detected onsets are late by the latency,
     about 20 ms), `offsetSec` where it ends, `note` the MIDI note that was
     meant. Delete notes that should not exist (false triggers), add missed
     ones, fix wrong pitches. Optional `"glides"` as in the scenario truth
     files (docs/m2m-cli.md).
   - **Beatbox:** one entry per hit: `onsetSec` at the start of the sound,
     `offsetSec` equal to `onsetSec`, `note` the drum that was meant
     (kick 36, snare 38, clap 39, closed hat 42, open hat 46, or the note
     the take's `bb_*_note` parameters map that drum to).
5. Score it: `m2m-cli take tests/corpus/takes/<name>` prints the metrics.
6. Update the gate:
   `m2m-cli corpus tests/corpus/takes --write-baseline tests/baselines/corpus.json`
   (add `--baseline tests/baselines/corpus.json` too to keep hand-edited
   gates and `knownLimitation` notes). Commit the folder, `truth.json` and
   the baseline. Re-run cmake so ctest picks up the corpus.

A take that scores badly today is still worth adding: write its baseline,
mark it with a `knownLimitation` in `corpus.json`, and the gate stops it
getting worse while showing the improvement when it comes.

## Size

Takes are mono 32-bit float WAV: about 11 MB per minute at 48 kHz. Keep
corpus takes short: ask for a take of just the part that goes wrong (under
~30 s / 6 MB). Don't trim `take.wav` by hand: the detected MIDI and the
parameter changes are positioned relative to its first sample. If the corpus grows past a few tens of MB, move `*.wav` to Git LFS
(`git lfs track "tests/corpus/takes/**/*.wav"`).

Get the singer's permission before committing a take: the audio is their
voice.
