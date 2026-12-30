# Manual test checklist: Ableton Live (macOS; Windows stub at the end)

This checklist covers the real Melody and Beatbox modes on a real Mac with a
real microphone in Ableton Live. Things that can't be checked automatically on
Linux CI (Live's routing, the AU version, real voices, real audio devices)
are tested here. Tick each box; write down anything odd.

You need: headphones, a microphone, Ableton Live 11 or 12, about 30 minutes.
How to set everything up is in [ableton-setup.md](ableton-setup.md); the
routing steps are the same as before.

**Use the standalone app (section E) for the Melody tests for now.** It is
confirmed to work in Live. The VST3 did not appear in Live in the first test,
before the installer existed; the installer now puts the plug-ins where Live
looks. If the plugin shows up for you, run section A as well and say so in
your report.

## 0. Get the build

Easiest: install the **.pkg** from the latest CI run (Actions tab → CI → the
newest run → *Artifacts* → **MICtoMIDI-macOS-installer-unsigned**). It's
unsigned, so open it with **right-click → Open → Open**. Full steps:
[ableton-setup.md → Installing](ableton-setup.md#installing-mac).

- [ ] The installer opens (via right-click → Open) and completes.
- [ ] MICtoMIDI.app is in Applications and opens without any Terminal commands.
- [ ] After a rescan (hold Option, click Rescan), Live lists MICtoMIDI under **VST3**: yes / no
- [ ] …and under **AU**: yes / no
- [ ] Your Mac: Apple Silicon / Intel (the installer is universal; both should work)

Or build it yourself:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
cmake --build build
packaging/macos/build-pkg.sh build/plugin/MICtoMIDI_artefacts/Release 0.1.0 MICtoMIDI.pkg
```

(Developers only: the zip artifact **MICtoMIDI-macOS-universal-unsigned**
holds the bare app and plug-ins; files copied from it by hand need
`xattr -dr com.apple.quarantine <file>` before macOS will load them. The
installer doesn't need this.)

## A. Plugin route (instrument + sidechain)

1. In Live, rescan plug-ins (Settings → Plug-Ins → Rescan).
2. **Track 1 (audio):** input = your mic, Monitor = **In**.
3. **Track 2 (MIDI):** load **MICtoMIDI** (Plug-ins → VST3 or AU, it shows as an instrument).
   Open the device's **sidechain** section (triangle at the top-left of the
   device) and choose **Audio From → 1-Audio**.
4. **Track 3 (MIDI):** load a synth (e.g. Operator) for now. Set
   **MIDI From → 2-MICtoMIDI**, second dropdown **MICtoMIDI**. Monitor = **In**.

- [ ] The INPUT meter in the MICtoMIDI window moves with your voice.
- [ ] The top-right says **Plugin MIDI out**, and **Notes sent** goes up when notes play.
- [ ] Clicking **Melody** / **Beatbox** switches the page. The mode also shows up
      as an automatable parameter in Live (“Mode”).
- [ ] Try it with the AU version as well as the VST3.

If Live offers the plugin's main input instead of a sidechain, use that (both are
mixed together). Write down which one Live offered: ______.

## B. Melody mode

Select **Melody**. Track 3: a simple synth.

- [ ] Sing a steady “ooh” on one note: the big note name shows it, **NOTE ON**
      lights up, track 3 plays the same note. The pitch trace draws a line with
      a bar under it.
- [ ] Sing a slow scale (do-re-mi…): each step plays one new note, no extra notes in between.
- [ ] Sing one long note with vibrato: exactly **one** note (one bar in the trace).
- [ ] Sing the same note three times (“da da da”): three separate notes.
- [ ] Stay silent and breathe near the mic: no notes. Talk normally: few or no notes.
- [ ] Hum and whistle: both work (whistling is high: check **Max freq** if not).
- [ ] Sing soft then loud: **Last velocity** goes up, track 3 gets louder.
      Switch on **Fixed velocity**: every note uses the fixed value.
- [ ] Set **Scale** = Major, **Root** = C, sing a slightly off note: it lands on
      a note of C major. **Transpose** +12 plays an octave higher.
- [ ] Change **Channel** to 2: track 3 still plays if it listens to all channels
      (and stops if you set track 3 to channel 1 only).
- [ ] Move **Min freq** from 80 Hz to 150 Hz: the latency readout in the header
      (and under the slider) goes down a little (about 18 → 16 ms).
- [ ] Open **Advanced**: Hysteresis, Min stable (and Min note under Notes) are
      greyed out, say "Set by Stability" and show the values Stability uses
      (move Stability: they follow). Switch on **Manual**: they become
      editable, show your own values, and the Stability slider greys out. Raise **Hysteresis**:
      vibrato is even less likely to change the note. Switch Manual off again.

- [ ] While a note is held, click **Beatbox**: the note stops immediately (no stuck note).
- [ ] While a note is held, bypass the plugin (device on/off): the note stops.

Rate the melody tracking from 1 (unusable) to 5 (feels like playing a keyboard): ___

### If it's hard to hold a steady note

- [ ] Set **Scale** + **Root** to the key you sing in. Fewer wrong notes?
- [ ] Sing one long, slightly wobbly note with **Follow pitch** at Stability
      40 %: count the notes it plays: ___
- [ ] Same note at Stability 100 % (Tight): notes: ___. The latency shown in
      the Steady notes panel goes up (about 32 ms).
- [ ] Switch to **Note lock — one note per syllable**, sing the same wobbly
      note: exactly **one** note however much it wobbles.
- [ ] In Note lock, sing a melody as "da-da-da" (a new syllable per note):
      every syllable is one note, including repeated pitches.
- [ ] In Note lock, slide up into a note (a scoop): the note comes slightly
      later but is the right one, with no short wrong note first.
- [ ] In Note lock, sing legato without new syllables: steps of a whole tone
      or more still change the note; a semitone step does not (expected).
- [ ] Follow, Stability and Manual come back as set after reopening (plugin:
      save and reopen the Live set; app: quit and reopen it).

Rate a wobbly voice with your best settings from 1 to 5: ___ (which settings? ___)

## C. Beatbox mode

Select **Beatbox**. Track 3: a **Drum Rack** (any kit).

- [ ] Do a few kicks (“b”/“boom”): the **Kick** lane flashes, track 3 plays the kick.
- [ ] Snares (“k”/“psh”), closed hats (“ts”), open hats (“tsss”), claps:
      each lane flashes and the drum rack plays the matching drum.
- [ ] A simple beat (“boots and cats”) at a slow tempo: count how many hits
      land on the wrong drum out of 20: ___
- [ ] Silence, breathing, talking: few or no hits.
- [ ] Lower a sound's **Sensitivity**: that sound is accepted less often
      (dim outlines appear in its lane instead of solid ticks).
- [ ] Switch a sound off with its toggle: it no longer plays.
- [ ] Change the Kick's **MIDI note** to 37: the drum rack now plays that pad.
- [ ] Notes go out on channel 10 by default; change **Channel** and confirm.
- [ ] Shorter **Analysis** window: lower latency readout. Do classifications get worse?
      Note the shortest window that still works for you: ___ ms

### Calibration walkthrough

- [ ] In the Calibration panel pick **Kick**, press **Calibrate**. The header
      says “Calibrating: no MIDI is sent”; the panel says “Perform 6 kicks…”.
- [ ] Do 6 kicks: the counter goes 1, 2, … 6 and the Kick lane shows circles.
      No drums play while calibrating.
- [ ] Press **Done**. The Kick lane shows “6 ex”.
- [ ] Repeat for Snare and Closed Hat (and the others you use).
- [ ] Try **Cancel** during a take: the old examples for that sound come back.
- [ ] Set **Classifier** to **Calibrated**. The status line turns green
      (“Using your calibration”). If it is yellow, it tells you what is missing.
- [ ] Do the same 20-hit beat again: wrong drums out of 20: ___
      (compare with the Rules result above).
- [ ] **Export…** the calibration to a file, **Clear All**, then **Import…** the
      file: the example counts come back.
- [ ] Save the Live set, close Live, reopen: mode, settings **and calibration**
      are all restored.

## D. Latency

1. Put a metronome-like click in your headphones (Live's metronome is fine).
2. On track 1 (audio) and track 3 (MIDI, armed), record yourself doing sharp
   “t” sounds (Beatbox) on the beat for a few bars.
3. Zoom in and compare where the audio transient and the MIDI note start.

- Melody mode: header latency ____ ms (expected about 18 ms at the defaults,
  23 ms with Note lock); measured audio → MIDI offset ____ ms
- Beatbox mode: header latency ____ ms (expected about 19 ms); measured
  audio → MIDI offset ____ ms
- [ ] Does Live shift the recorded MIDI to make up for the reported latency?
      (Offset roughly 0 = yes; offset ≈ the header value = no.)
- Live's audio buffer size during the test: ____ samples

## E. Standalone route (virtual MIDI port)

1. Open `MICtoMIDI.app` from **Applications** (installed by the .pkg).
   Allow microphone access when macOS asks.
2. **Options → Audio/MIDI Settings**: choose your mic as the input.
3. The top-right should say **MIDI out: virtual port "MICtoMIDI"**.
4. In Live: Settings → Link, Tempo & MIDI → turn on **Track** for the *MICtoMIDI* input port.
5. On a MIDI track with an instrument: **MIDI From → MICtoMIDI**, Monitor = **In**.

- [ ] The *MICtoMIDI* port appears in Live's MIDI settings.
- [ ] Melody and Beatbox both play the instrument in Live.
- [ ] Quit the app → the port disappears from Live; reopen it → the port comes back,
      with the last mode and settings.

## Report back

Please send:

- Live version, macOS version, Mac model, audio interface and buffer size.
- Every box that failed, with what you saw (a screenshot of the MICtoMIDI window helps).
- The numbers written above (wrong-drum counts, latency measurements, ratings).
- For anything that went badly (a melody it tracked wrong, a beat it
  misclassified): a **take** of it (see below). These become test cases.

### Send us a take

1. Click **Record take** in the MICtoMIDI window (red dot, top). It turns
   red and counts up; it stops by itself after 5 minutes.
2. Sing or beatbox the thing that goes wrong (10–30 seconds is plenty).
3. Click it again to stop. A panel says **Saved take: …**.
4. Click **Add note…**, write what you sang and what went wrong, **Save note**.
5. Click **Show in Finder**, right-click the folder → **Compress**, and attach
   the zip to a GitHub issue (drag it in) or send a cloud link.

Takes are in *Music → MICtoMIDI Takes*. Please also check:

- [ ] Record take works in the standalone app (takes appear in Music → MICtoMIDI Takes).
- [ ] Record take works in the plugin inside Live.
- [ ] **Show in Finder** opens Finder with the take folder selected.
- [ ] The saved take's `take.wav` plays back your voice.

---

## Windows checklist (stub)

Windows builds are made and tested in CI (unit tests, regression gates,
VST3 hosting smoke test, pluginval) but **have not been tried on a real PC
yet**. If you have one, please run this short list and report as above
(plus your Windows version and audio interface / driver: ASIO, WASAPI…).
Setup: [ableton-setup.md → Installing (Windows)](ableton-setup.md#installing-windows).

Get the build: latest CI run → *Artifacts* → **MICtoMIDI-windows-x64**, unzip.

### W1. VST3 in Live

- [ ] `MICtoMIDI.vst3` copied to `C:\Program Files\Common Files\VST3\`.
- [ ] After *Preferences → Plug-Ins → Rescan* (with **Use VST3 Plug-In
      System Folders** on), Live lists MICtoMIDI under **VST3** as an
      instrument: yes / no
- [ ] Section A (sidechain routing) works: track 3 plays.
- [ ] Melody (B) and Beatbox (C) behave as on the Mac (spot check:
      a slow scale, a simple beat).
- [ ] Record take: the take folder appears in *Music\MICtoMIDI Takes*;
      **Show in Explorer** opens it.
- [ ] Latency (D): header value ____ ms, measured offset ____ ms.

### W2. Standalone app + loopMIDI

- [ ] `MICtoMIDI.exe` starts (after SmartScreen *More info → Run anyway*).
- [ ] Without a MIDI output picked, the bottom line says to use the VST3
      or loopMIDI.
- [ ] With loopMIDI installed and its port picked in *Options →
      Audio/MIDI Settings → MIDI Output*, the top right says
      **MIDI out: <port name>**.
- [ ] Live receives the notes on the loopMIDI input; Melody and Beatbox
      both play.
- [ ] Quit and reopen: the MIDI output choice and the last mode are kept.
