# MICtoMIDI

Real-time voice-to-MIDI as a VST3/AU instrument and a standalone app:
**Melody Mode** (singing/humming → notes) and **Beatbox Mode** (vocal percussion → drums).
It uses conventional, deterministic signal processing only (no neural networks).

See [PLAN.md](PLAN.md) for the full design and roadmap.

## Status

Both modes work in the plugin and the standalone app, with a full UI. Not
yet tried by many people: please send a take when something goes wrong
(see *Record take* below).

- **Melody mode:** sing, hum or whistle → MIDI notes (MPM pitch detection by
  default, YIN as an option; note tracking with vibrato hysteresis,
  retrigger, scale snap, transpose, level-based velocity). For wavering
  voices: a **Stability** control (Loose ↔ Tight) and **Note lock** (one
  note per sung syllable; pitch wobble never changes a held note).
  Optional **pitch-bend output** (bend range 1–24 semitones, dead zone) so
  the synth follows slides and vibrato while the note holds (best with
  Note lock); a vibrato amount, and a *Hold* mode that keeps held notes
  centred and bends only on deliberate slides. **Listen for key** (in
  *Scale & bend*): sing a phrase and MICtoMIDI suggests the key it hears
  (major or minor, with a confidence and the runner-up); *Apply* sets
  Scale and Root, nothing changes before that. The
  window shows the detected note, Hz, cents, confidence and a scrolling
  pitch trace with the sent notes.
- **Beatbox mode:** vocal percussion → General MIDI drums on channel 10
  (kick, snare, clap, closed hat, open hat). Rule-based classifier out of the box,
  or calibrate it to your own sounds (a few examples per sound; saved with your
  project, exportable to a file).
- **Latency** is reported to the host and shown in the window. With the
  default settings: Melody about 18 ms (Note lock about 23 ms; Stability
  fully Tight about 28 ms, or 38 ms with Note lock), Beatbox about 19 ms.
  These are the values `latencySamples()` reports; they do not depend on
  the sample rate or the host's buffer size (the buffer adds its own delay).
- **CPU:** about 0.55 % of one core for Melody and 0.3 % for Beatbox at
  48 kHz, any block size (`m2m-cli bench`, see
  [docs/audit-2026-12.md](docs/audit-2026-12.md)).
- **Record take:** one click records what MICtoMIDI hears and the MIDI it
  sends to `~/Music/MICtoMIDI Takes/`, to send in when something goes wrong;
  `m2m-cli take` replays a take exactly and `m2m-cli corpus` turns corrected
  takes into a regression gate (`tests/corpus/takes/`).
- **Mac installer:** a `.pkg` with the app and the VST3/AU plug-ins,
  universal (Apple Silicon and Intel). Not signed yet.
- **Windows (x64):** VST3 plug-in and standalone app, built and tested in
  CI (unit tests, regression gates with the same metrics as Linux, hosted
  VST3 smoke test, pluginval), **not yet tried on a real PC**. Unsigned zip,
  no installer yet. The standalone app needs loopMIDI on Windows (no
  virtual MIDI ports there); the VST3 does not.
- Accuracy is measured on every change by an offline harness (`m2m-cli`) with
  47 synthetic scenarios (29 melody, 17 beatbox, 1 trigger) and a CI regression gate; see [docs/m2m-cli.md](docs/m2m-cli.md).
- **Known limitations (Melody):** with *Follow pitch*, wide vibrato
  (±70 cents or more) alternates between neighbouring notes by design (use
  Note lock). In Note lock, wide vibrato gives one note per syllable, but
  when the vibrato is at full depth from the very first moment of a note,
  the note is chosen at its first peak or trough and can be the one next to
  the sung note (pitch bend still follows the voice); vibrato that builds
  up after the onset, the usual case, gets the right note.

**In Ableton Live, use the standalone app for now.** It is confirmed to work
on a real Mac. In the first real test (before the installer existed) the
VST3 did not appear in Live's plug-in list; the installer now puts the
plug-ins where Live looks, but that has not been confirmed on a real Mac
yet. Manual checklist: [docs/phase1-ableton-test.md](docs/phase1-ableton-test.md).

## Using it

**Install on a Mac:** download `MICtoMIDI-<version>-macOS-universal.pkg` from
the latest [release](https://github.com/EnkiClaude/MICtoMIDI/releases)
(or **MICtoMIDI-macOS-installer-unsigned** from a CI run's *Artifacts* for
an in-between build) and open the `.pkg` with
**right-click → Open** (it isn't signed yet). Details:
[docs/ableton-setup.md](docs/ableton-setup.md#installing-mac).

**Install on Windows:** download `MICtoMIDI-<version>-windows-x64.zip` from
the latest [release](https://github.com/EnkiClaude/MICtoMIDI/releases) (or
**MICtoMIDI-windows-x64** from a CI run's *Artifacts*), copy the `MICtoMIDI.vst3` folder to
`C:\Program Files\Common Files\VST3\` and/or run `MICtoMIDI.exe` (see
`INSTALL.txt` inside; it isn't signed, so SmartScreen asks: *More info → Run
anyway*). Details: [docs/ableton-setup.md](docs/ableton-setup.md#installing-windows).

Set-up guide for Ableton Live (standalone app or plugin, calibration, latency):
**[docs/ableton-setup.md](docs/ableton-setup.md)**.

In short: the standalone app creates a virtual MIDI port named
**MICtoMIDI** (macOS/Linux; on Windows pick a loopMIDI port as its MIDI
output instead) that Live or any other DAW can use as a MIDI
input. As a plugin, MICtoMIDI is an **instrument** that takes the mic
through its **sidechain** (or main) input, because Live only forwards MIDI
from instruments; a second MIDI track picks up its notes with *MIDI From →
MICtoMIDI*. Use headphones: speaker sound leaking into the mic produces
stray notes.

All settings are host-automatable parameters with stable IDs (`mode`,
`input_gain`, `vel_*`, `mel_*`, `bb_*`); see `core/include/m2m/params/PluginParams.h`.

## Layout

```
core/                 JUCE-free DSP + MIDI library (all analysis logic lives here)
plugin/               JUCE plugin: VST3, AU (macOS) and Standalone
tools/plugin-smoke-test/  loads the built VST3 in a host and checks melody/beatbox MIDI,
                      mode switching, latency and state; also m2m_ui_snapshot
                      (renders the editor to PNG with synthetic input) and
                      m2m_take_test (records takes through the plugin code)
tests/                Catch2 unit tests for core/, test harness, baselines,
                      tests/corpus/takes/ (real takes as regression tests)
```

## Build

Requirements: CMake ≥ 3.22, a C++20 compiler, Ninja (recommended). JUCE 8 and
Catch2 are downloaded automatically when you configure.

```sh
# Everything (plugin + standalone + tests)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure

# Core library + tests only (fast, no JUCE)
cmake -S . -B build-core -G Ninja -DM2M_BUILD_PLUGIN=OFF
cmake --build build-core && ctest --test-dir build-core
```

macOS: add `"-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"` for a universal build
(Apple Silicon and Intel, what CI and the installer use); `arm64` alone builds
faster for local testing on Apple Silicon. To install into your user plug-in
folders after building, add `-DM2M_COPY_PLUGIN_AFTER_BUILD=ON` (or build the
installer below).

Linux needs the JUCE system packages:
`libasound2-dev libx11-dev libxext-dev libxinerama-dev libxrandr-dev libxcursor-dev libxcomposite-dev libfreetype6-dev libfontconfig1-dev libgl1-mesa-dev`.

Windows (x64, MSVC from Visual Studio 2022 or later; CI uses the
`windows-latest` image's Visual Studio): run the same commands from an
*x64 Native Tools Command Prompt* (it puts `cl`, CMake and Ninja on the
PATH; CI does the same by running `vcvars64.bat`, found with `vswhere`). Builds the
VST3 and the standalone `.exe` (no AU). With the Visual Studio generator
instead of Ninja, outputs go under `Release/` subfolders per target and ctest
needs `-C Release`. CI uploads `MICtoMIDI-windows-x64` (the `.vst3` folder,
the `.exe` and `INSTALL.txt`).

Build outputs: `build/plugin/MICtoMIDI_artefacts/Release/{VST3,AU,Standalone}/`.

### Releases

Pushing a version tag `vX.Y.Z` that matches `project(MICtoMIDI VERSION X.Y.Z)`
runs the full CI and, when every job is green, the `release` job attaches
the Mac `.pkg`, the Mac zip, the Windows zip and `SHA256SUMS.txt` to the
GitHub release for that tag (it creates a draft if there is none yet).

### macOS installer

```sh
packaging/macos/build-pkg.sh build/plugin/MICtoMIDI_artefacts/Release 0.1.0 MICtoMIDI.pkg
```

Builds an (unsigned) installer with three selectable parts: the app in
/Applications and the VST3/AU plug-ins in /Library/Audio/Plug-Ins. CI builds
it, test-installs it on the macOS runner and uploads it as
`MICtoMIDI-macOS-installer-unsigned`.

## Checking a build

```sh
# Hosts the VST3 and checks Melody/Beatbox output end to end (Linux: run under xvfb-run -a)
build/tools/plugin-smoke-test/m2m_plugin_smoke_test_artefacts/Release/m2m_plugin_smoke_test \
    build/plugin/MICtoMIDI_artefacts/Release/VST3/MICtoMIDI.vst3

# Renders the editor to PNG files (both modes, default and minimum size,
# Stability/Manual views, Record take panels) and checks a few UI states
build/tools/plugin-smoke-test/m2m_ui_snapshot_artefacts/Release/m2m_ui_snapshot /tmp/m2m-ui
```

## License

MICtoMIDI is licensed under the GNU Affero General Public License v3.0 or later
(see [LICENSE](LICENSE)). It is built with [JUCE](https://juce.com), used here
under JUCE's AGPLv3 option.
