# Using MICtoMIDI with Ableton Live

MICtoMIDI listens to your microphone and plays MIDI notes:

- **Melody** mode: sing, hum or whistle a tune and it plays the notes.
- **Beatbox** mode: make drum sounds with your mouth and it plays a drum kit.

There are two ways to get its MIDI into Live. Pick one.

> **For now, use the standalone app (Option B).** It has been confirmed to
> work with Live on a Mac. In the first real test (before the installer
> existed) the VST3 plugin did not show up in Live's plug-in list; the
> installer now puts it where Live looks, but that still has to be
> confirmed. All Melody and Beatbox features, including Note lock,
> Stability and Record take, are the same in the app.

| | Plugin (inside Live) | Standalone app |
|---|---|---|
| Setup | Three tracks, a little routing | Open the app, pick a MIDI input in Live |
| Works with | Live (and other DAWs that route MIDI from instruments) | Any DAW or MIDI app |
| Latency compensation | Live may compensate for it (see the test checklist) | None (the DAW cannot know the delay) |
| Settings saved with your Live set | Yes, including calibration | Saved by the app itself |

**Use headphones.** If your speakers play into the microphone, MICtoMIDI hears
the synth too and plays extra notes.

---

## Installing (Mac)

1. On GitHub, open the latest **CI** run (Actions tab → CI → the newest run on
   `main`) and download **MICtoMIDI-macOS-installer-unsigned** under *Artifacts*.
   Unzip it if your browser didn't: you get `MICtoMIDI-<version>-macOS-unsigned.pkg`.
2. The installer isn't signed yet, so double-clicking it gives a warning. Instead
   **right-click (or Control-click) the .pkg → Open → Open**. If macOS still
   refuses, open *System Settings → Privacy & Security* and click **Open Anyway**.
3. Follow the installer. It installs the app in **/Applications** and the
   VST3/AU plug-ins for all users (*Customize* lets you leave parts out), and
   removes older copies from your own `~/Library/Audio/Plug-Ins` folders.
   No Terminal commands are needed afterwards.
4. In Live: *Settings → Plug-Ins*, hold **Option** and click **Rescan**.

It works on Apple Silicon and Intel Macs (one universal installer).

To uninstall, delete `/Applications/MICtoMIDI.app`,
`/Library/Audio/Plug-Ins/VST3/MICtoMIDI.vst3` and
`/Library/Audio/Plug-Ins/Components/MICtoMIDI.component`.

## Installing (Windows)

> Windows builds are made and tested automatically (CI), but **nobody has
> tried them on a real PC yet**. Please tell us how it goes.

1. On GitHub, open the latest **CI** run and download
   **MICtoMIDI-windows-x64** under *Artifacts*, then unzip it.
2. **Plugin:** copy the whole `MICtoMIDI.vst3` folder to
   `C:\Program Files\Common Files\VST3\` (Windows asks for administrator
   permission). In Live: *Options → Preferences → Plug-Ins*, switch on
   **Use VST3 Plug-In System Folders** and click **Rescan**. Then follow
   *Option A* below; the routing is the same as on a Mac.
3. **Standalone app:** run `MICtoMIDI.exe`. It isn't signed, so Windows
   SmartScreen may say "Windows protected your PC": click **More info →
   Run anyway**. Windows has no virtual MIDI ports, so the app needs a
   loopback MIDI driver to reach Live:
   1. Install **loopMIDI** (free, by Tobias Erichsen) and add a port.
   2. In MICtoMIDI: *Options → Audio/MIDI Settings*: pick your microphone
      as the input and the loopMIDI port under **MIDI Output**. The top
      right of the window then says **MIDI out: loopMIDI Port** (or your
      port's name).
   3. In Live: *Options → Preferences → Link, Tempo & MIDI*: switch on
      **Track** for the loopMIDI input, then on a MIDI track set
      **MIDI From → loopMIDI Port**, Monitor **In**.

   For Live the plugin route is simpler (nothing extra to install).

To uninstall, delete the `MICtoMIDI.vst3` folder and the `.exe`.

---

## Option A: the plugin

Live only passes on MIDI from plugins that load as instruments, so MICtoMIDI is
an **instrument** that gets the mic through its **sidechain** input.

1. **Install** with the installer (see *Installing* above), then in Live:
   *Settings → Plug-Ins → Rescan*.
2. **Track 1 – audio (the mic).** Input: your microphone. Monitor: **In**.
   You can turn its volume down; it only feeds the plugin.
3. **Track 2 – MIDI (MICtoMIDI).** Drag **MICtoMIDI** onto it from
   *Plug-ins* (it is listed as an instrument). Open the device's **sidechain**
   section (the small triangle at the top-left of the device) and set
   **Audio From → 1-Audio**.
4. **Track 3 – MIDI (the sound you want to hear).** Load any instrument:
   a synth for Melody mode, a **Drum Rack** for Beatbox mode. Set
   **MIDI From → 2-MICtoMIDI**, second box **MICtoMIDI**. Monitor: **In**.
5. Open MICtoMIDI's window, choose **Melody** or **Beatbox** at the top and
   make a sound. The input meter should move and track 3 should play.

To record, arm track 3 and press record: the notes land in a MIDI clip.

If Live offers the plugin's main input instead of a sidechain, that works too:
MICtoMIDI mixes both inputs together.

## Option B: the standalone app

1. Open `MICtoMIDI.app` from Applications and allow microphone access.
2. *Options → Audio/MIDI Settings*: choose your microphone as the input.
3. The top-right of the window should say **MIDI out: virtual port "MICtoMIDI"**.
4. In Live: *Settings → Link, Tempo & MIDI*: switch on **Track** for the
   *MICtoMIDI* input.
5. On a MIDI track with an instrument: **MIDI From → MICtoMIDI**, Monitor **In**.

On Windows the app cannot create a MIDI port by itself: route it through
loopMIDI (see *Installing (Windows)* above) or use the plugin.

---

## Melody mode in 30 seconds

- Sing one steady note. The big note name shows what it hears; the trace on
  the right draws your pitch and the notes that were sent as bars.
- If the input meter stays below the yellow line, notes will not start: raise
  **Gain** or lower **On level**.
- Stray notes on breaths or noise: raise **Confidence** or **On level**.
- Notes jumping around with vibrato or a wobbly voice: turn **Stability**
  up (see below).
- Only want notes from a key: set **Scale** and **Root**.
- **Min freq** decides how low it listens. Lower values make every note a bit
  later (the latency is shown right under it). If you only sing above ~150 Hz,
  raising it saves a few milliseconds (about 18 → 16 ms).

## If it's hard to hold a steady note

Most voices waver a little: the pitch drifts, wobbles, or slides up into a
note. MICtoMIDI can then play extra, unwanted notes. Try these, in order:

1. **Set Scale and Root to the key of your song** (e.g. *Major*, *C*). Notes
   outside the key can no longer be chosen, which removes most of the wrong
   ones.
2. **Turn Stability up** (the *Steady notes* panel above the pitch trace,
   *Loose ↔ Tight*). Tighter means your pitch must move further and longer
   before the note changes. It costs a little delay: the panel shows the
   latency (about 18 ms at the default 40 %, about 28 ms fully Tight;
   with Note lock about 23 ms and 38 ms).
3. **Try Note lock** (*Note lock — one note per syllable*). Each sung
   syllable now gives exactly one note, picked once your pitch has settled.
   While you hold it, wobbling never changes it. To play the next note,
   **start a new syllable**: sing "da-da-da" or "la-la-la" instead of one
   long "aaah". A clear jump of more than a whole tone also changes the
   note, but smaller legato steps (a semitone) need a new syllable. Note lock
   waits until a slide into the note is over, so a scooped note comes a bit
   later instead of starting on the wrong note.

Stability sets several values at once (Hysteresis and Min stable in
**Advanced**, Min note under Notes). While it does, they are greyed out,
say "Set by Stability" and show the values Stability is using. If you
prefer to set them yourself, switch on **Manual** in Advanced: they show
your own values again and Stability is ignored.

## Listen for key: let MICtoMIDI find your key

Scale snap helps most when the scale matches your song. If you are not
sure of the key, press **Listen for key** (Melody page, *Scale & bend*)
and sing a phrase or two of the song. The line below the button shows the
key MICtoMIDI hears, how sure it is and the second guess, e.g. *A minor ·
72 % (or C major)*; it updates while you sing. Press **Apply** to set
Scale and Root to it (a pentatonic, blues or modal scale of the same kind
is kept, only its root moves). Nothing changes until you press Apply, and
listening never changes the notes being sent. A melody that dwells on its
home note gives a clear answer; a plain scale run cannot tell C major from
A minor (it shows a low percentage and the other key as the second guess).

## Pitch bend: let the synth follow your slides and vibrato

Notes are steady on purpose. If you want the synth to follow the finer
movement of your voice too (slides, vibrato, a fall at the end), switch on
**Pitch bend** (Melody page, *Scale & bend*). MICtoMIDI then also sends
pitch-bend messages on the melody channel: the note stays the same, the
bend carries the difference between what you sing and that note.

1. **Match the bend range.** Set **Bend range** to the same number of
   semitones as your synth's pitch-bend range (many synths default to 2;
   in Ableton's Wavetable/Operator/Analog/Drift it is in the synth's pitch
   or global section). If they differ, bends come out too wide or too
   narrow. A range of 2 gives the finest steps; raise both if you slide
   further than a whole tone (anything beyond the range is clipped).
2. **Try it with Note lock.** This is where it shines: Note lock holds one
   note per syllable and the bend follows everything you do while you hold
   it, so a slide or a wide vibrato sounds like your voice instead of
   jumping between notes. With *Follow pitch* the bend still works, but a
   bigger move changes the note (and the bend restarts from that note).
3. **Dead zone** (in **Advanced**, default 15 cents): wobble smaller than
   this is not bent, so held notes stay in tune. Lower it for more
   expression, raise it if steady notes sound wobbly. Above twice the dead
   zone the bend follows your pitch exactly.
4. **Bend mode** (shown once Pitch bend is on): *Follow* (default) bends
   with everything you do. *Hold* keeps the bend centred while you hold a
   note, whatever your vibrato or wobble does, and only bends when you
   slide away on purpose (about half a semitone or more, for a moment);
   sliding back returns it to centre. Use Hold when you want clean held
   notes but still want slides.
5. **Bend vibrato** (in **Advanced**, default 100 %): how much of your
   vibrato goes into the bend. 0 % gives a flat, steady note (slides still
   come through), 50 % a gentler vibrato. It acts once the vibrato has been
   recognised (about one wobble after it starts) and only on regular
   vibrato.

Details: every note starts in tune (a centre bend is sent right before
each note); after a note ends the bend is held for a quarter second, so
the synth's release keeps its pitch, then it returns to centre. Stopping,
bypassing or switching mode also recentres. Bend messages are thinned to
at most 250 per second (typically ~190/s during vibrato, almost none on a
steady note), which any synth or MIDI cable handles. Pitch bend is off by
default and changes nothing about which notes are played. With Scale set,
the bend is relative to the snapped note, so it brings back the exact sung
pitch (use a larger dead zone if you want the scale to "win").

## Beatbox mode in 30 seconds

- Each sound has a lane (Kick, Snare, Clap, Closed Hat, Open Hat). Lanes flash
  and draw a tick for every hit. A dim outline means the hit was heard but not
  accepted.
- Too many or too few of one sound: change that sound's **Sensitivity**.
- Change the note a sound plays with **MIDI note** (default General MIDI on
  channel 10, which matches Live's Drum Rack: kick C1 = 36, snare 38, clap 39,
  closed hat 42, open hat 46).
- Don't use a sound? Switch it off with its toggle; its hits go to the others.

### Calibrating (recommended)

The built-in **Rules** classifier works without setup, but it was designed
around average sounds. Calibration teaches it *your* sounds:

1. In the Calibration panel, pick a sound (e.g. **Kick**) and press **Calibrate**.
2. Perform that sound about 6 times, the way you will use it. The counter
   counts each one. No MIDI is sent while you calibrate.
3. Press **Done** (or **Cancel** to throw the take away).
4. Repeat for every sound you use (at least two sounds, 3+ examples each).
5. Set **Classifier** to **Calibrated**. The panel says when the calibration
   is usable.

Calibration is saved with your Live set. **Export…** writes it to a file
so you can load it into another project with **Import…**.

## Send us a take (when something goes wrong)

When MICtoMIDI gets something wrong, a recording of it is the most useful
thing you can send: it becomes a permanent test that every future version
is checked against.

1. Click **Record take** (top of the window, red dot). It turns red and
   counts up (`REC 0:12 / 5:00`); it stops by itself after 5 minutes.
2. Sing or beatbox the thing that goes wrong. A short take (10–30 seconds)
   of just that part is best.
3. Click it again to stop. A panel says **Saved take: …**.
4. Click **Add note…** and write what you sang and what went wrong
   ("sang C-D-E, the D came out as two notes"), then **Save note**.
5. Click **Show in Finder**, right-click the selected folder →
   **Compress**, and send the zip: drag it into a GitHub issue, or share it
   with a cloud link (iCloud Drive, Dropbox, Google Drive).

Takes are saved in your **Music** folder under **MICtoMIDI Takes** (hover
over the Record take button to see the full path). Each take holds what
MICtoMIDI heard (after the input gain), the MIDI it sent and all your
settings, so we can replay exactly what happened. Starting a take releases
any note that is still sounding. It works in the standalone app and in the
plugin. If a take can't be saved (the folder can't be created, or the disk
is full), a red panel says why.

## Latency

The header shows how long MICtoMIDI waits before it can decide on a note
("Latency … ms"). It is reported to Live. With the default settings:

| | Latency |
|---|---|
| Melody, Follow pitch | about 18 ms |
| Melody, Note lock | about 23 ms |
| Melody, Stability fully Tight | about 28 ms (Note lock: about 38 ms) |
| Melody, Stability fully Loose | about 16 ms |
| Beatbox | about 19 ms |

These don't change with the sample rate or Live's buffer size, but the
buffer adds its own delay on top: use a small audio buffer (64–128
samples) in Live's audio settings. To lower the latency: a looser
**Stability** or a higher **Min freq** (Melody), a shorter **Analysis**
window (Beatbox; 10 ms gives about 11 ms, but sounds are told apart a
little less reliably).
