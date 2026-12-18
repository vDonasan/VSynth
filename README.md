# Virtual Synth

A synthesizer written in C that you can play with your **computer keyboard**,
the **on-screen piano**, a **MIDI keyboard/controller** or a
**guitar/microphone**. With a guitar, you can hear the synth, the guitar
through its own amp and pedals, or both together. It runs as a standalone app
and as a CLAP/VST3 plugin.

![Main window, Effects tab](docs/efeitos.png)

> The interface is in Brazilian Portuguese or English (the **PT | EN** switch
> in the top bar). In this README, on-screen labels are shown in Portuguese,
> as in the screenshots, with the English in parentheses, e.g. **Gravar**
> (Record).

## Download

No compiling or terminal needed: download, unzip and open.

| System | Download |
|---|---|
| **Windows** 10/11 (64-bit) | [VirtualSynth-Windows.zip](https://github.com/vDonasan/VSynth/releases/latest/download/VirtualSynth-Windows.zip) |
| **macOS** 11 or newer (Apple Silicon and Intel) | [VirtualSynth-macOS.zip](https://github.com/vDonasan/VSynth/releases/latest/download/VirtualSynth-macOS.zip) |
| **Linux** x86_64 | [VirtualSynth-Linux.tar.gz](https://github.com/vDonasan/VSynth/releases/latest/download/VirtualSynth-Linux.tar.gz) |

All versions: [Releases](https://github.com/vDonasan/VSynth/releases).

- **Windows:** extract the zip (right-click → *Extract All*) and open
  `VirtualSynth.exe`. The first time, if "Windows protected your PC" appears,
  click *More info* → *Run anyway* (the app is not digitally signed).
- **macOS:** drag the app to Applications. The first time, right-click it →
  *Open* → *Open*. Allow microphone access to use a guitar.
- **Linux:** open `VirtualSynth` (needs X11 or XWayland with OpenGL).

Presets, settings and recordings are kept next to the program (on macOS, in
`~/Library/Application Support/Virtual Synth`).

**Updates:** from version 2.1.0 on, the app updates itself. When it opens it
asks GitHub for the latest version; if there is a newer one, the bottom bar
shows **Atualizar** (Update). One click downloads it, checks it against the
SHA-256 that GitHub publishes, replaces the program and the plugins it finds
in the usual folders (on Windows, plugins in *Program Files* ask for
administrator permission), and offers **Reiniciar** (Restart). Presets,
settings and recordings are not touched. Click the version number in the
bottom-right corner to look for a new version at any time; to stop the
automatic check, set `procurar_atualizacoes = 0` in `configuracoes.ini`.
Older versions (and a 2.1.0 downloaded before the updater was added) have
to be replaced by hand once.

### Plugin for REAPER and other DAWs (CLAP and VST3)

Each download also has a `Plugins` folder with **VirtualSynth.clap** and
**VirtualSynth.vst3**: the same engine running inside your DAW.

1. Copy them to the plugin folders:

   | System | CLAP | VST3 |
   |---|---|---|
   | Windows | `C:\Program Files\Common Files\CLAP` | `C:\Program Files\Common Files\VST3` |
   | macOS | `~/Library/Audio/Plug-Ins/CLAP` | `~/Library/Audio/Plug-Ins/VST3` |
   | Linux | `~/.clap` | `~/.vst3` |

2. In REAPER: *Options → Preferences → Plug-ins → CLAP* (or *VST*) → *Re-scan*.
3. On a track with the guitar (record-armed with monitoring on), add the FX
   **Virtual Synth**. The guitar comes in on the left channel (or a mono
   track); MIDI on the track plays the synth too.
4. To record the guitar's notes as MIDI, set **Saída MIDI → Enviar** to
   *Guitarra* and route the FX's MIDI output to another track.

The audio goes through REAPER's own driver (ASIO etc.), so there is no extra
delay or device setup. Every sound parameter can be automated, the project
saves all of them, the tempo comes from the DAW, and several instances can
run side by side. Any sample rate works: at 88.2 kHz and up, the guitar
analysis gets a reduced copy of the input. It is light on the CPU: with the
guitar input at 48 kHz it uses about 3% of one core (measured with
`bench_plugin`, see Tests). The plugins pass the official
checkers (clap-validator and Steinberg's VST3 validator).

**The plugin window is the app's own screen**: the same panels, knobs,
presets, tuner, gate calibration, oscilloscope and clickable piano, inside
the DAW. Only what belongs to the DAW is left out (audio devices, recording,
looper, MIDI learn). It can be resized (16:10), follows the screen scale
(125%, 150%...), and every knob you turn there is sent to the DAW, so
automation recording and the DAW's own controls stay in sync. Only the parts
of the window that change are redrawn, so an open window costs almost
nothing while you play. It takes the
keyboard only while you type in a field (like a preset name), so the DAW's
shortcuts keep working. Presets you save in the plugin go to the user data
folder (`%APPDATA%\VirtualSynth\presets` on Windows,
`~/Library/Application Support/Virtual Synth/presets` on macOS,
`~/.local/share/VirtualSynth/presets` on Linux).

## Features

- **Sound:** 2 oscillators with stereo unison (up to 7 detuned copies per
  note spread between left and right, a real supersaw), resonant filter
  (low-pass 12 or 24 dB, high-pass, band-pass), 2
  envelopes, 2 LFOs (sine, triangle, saw, square, random; free in Hz or
  synced to the BPM, from 4 bars to 1/16, locked to the DAW's grid in the
  plugin, or restarting with each note), 8 voices
- **Modulation:** 6 "patch cables" connecting sources (LFO, LFO 2, filter
  envelope, velocity, mod wheel, guitar level) to destinations (pitch, cutoff,
  volume, oscillator mix)
- **Effects:** distortion, chorus, phaser, delay (free or synced to BPM,
  ping-pong) and reverb, as a pedalboard: switch each pedal on/off and drag to
  reorder
- **Guitar + synth:** hear the guitar together with the synth (or alone),
  with its own pedalboard, separate from the synth's: noise gate and
  compressor, octave/whammy, wah, an overdrive/boost pedal, an amp (Clean, Crunch, Lead, Fuzz) with bass/mid/treble and a
  cabinet simulation, chorus/phaser/tremolo, delay and reverb
- **Arpeggiator:** 5 modes, 1/4 to 1/32, up to 4 octaves, hold
- **Harmonizer:** adds a third, fifth, octave or a chord, following the key and
  scale (or a fixed interval). The extra voice follows guitar bends
- **Guitar, three ways:**
  - **Notes mode** recognizes each note you play. It drives the synth, the
    harmonizer and the arpeggiator, and is sent out as MIDI (with pitch bend)
    to REAPER, Ableton, FL Studio, etc.
  - **Chords mode** (experimental) is Notes mode plus simple chords: when 2 or
    3 notes ring together, the synth (and the arpeggiator and MIDI output)
    plays the whole chord
  - **Direct mode** uses the string's own waveform as the sound source, like
    guitar synth pedals do, and locks to the note once it is recognized. MIDI
    output and the harmonizer work here too; with the arpeggiator on, it plays
    instead of the string
- **Plugin:** CLAP and VST3 for REAPER and other DAWs (see above)
- **Drums for practice:** 22 grooves played by real drummers (rock, pop,
  blues shuffle, funk, soul, disco, hip-hop, reggae, country, jazz, bossa
  nova, samba, baião, ijexá, afrobeat and more) on a recorded acoustic kit,
  at the program's BPM, with fills, locked to the looper
- **Looper:** record, loop, overdub and undo (up to 60 s), with metronome
- **Presets:** 53 factory presets in 8 categories (Lead, Pad, Bass, Keys,
  Pluck, Arpeggio, Guitar, Pedals) plus your own, with a browser and search.
  Pedals presets are guitar sounds (clean, blues, crunch, solo lead, modern
  heavy, fuzz, surf, ambient, funk wah, pedal wah, octave bass, 12-string,
  whammy lead); Guitar presets layer the guitar and the synth
- **More:** WAV recording, full-screen tuner with alternate tunings and
  adjustable A4, oscilloscope, MIDI learn, sustain pedal,
  tap tempo, full screen (F1), undo/redo of knob and preset changes
  (Ctrl+Z, Ctrl+Shift+Z or Ctrl+Y; Cmd on macOS; a whole knob drag or
  preset load is one step; in the macOS plugin, Cmd+Z undoes in the plugin
  while the mouse pointer is over it, otherwise it goes to the DAW),
  tooltips on every control, Portuguese or
  English interface, and settings remembered between sessions
- **Low latency:** buffers from 32 samples, exclusive mode (WASAPI), ASIO
  drivers on Windows and a real round-trip latency meter
- **Clean output:** a limiter at the end keeps everything under -1 dBFS (a
  loud chord through delay and reverb used to clip); below that the sound is
  untouched
- **Diagnostics:** processor use, late blocks, system dropouts, faults in the
  bridge between two devices, guitar clipping at the interface and limiter
  time, with the likely cause in plain words

## How to use

**Language:** the **PT | EN** switch in the top bar changes the whole interface between Portuguese and English, in the app and in the plugin. The first time, it follows your system language. The app remembers the choice in `configuracoes.ini`; the plugin keeps it in `idioma.txt` next to its presets folder, so parameter names in the DAW follow it too (the DAW may need the project reopened to show the new names).

**First time with a guitar?** Open the settings (gear in the top bar) and
click **Assistente** (Setup assistant). It walks through four steps: the
audio output (with a test sound), the guitar input (interface, channel and a
live level meter that says whether the signal is weak or clipping), the gate
(measures the interface's noise with the strings muted) and a note test that
shows each note it recognizes. It never opens by itself.

### 1. Choose the input (left panel)

| Input | What to do |
|---|---|
| **Teclado** (Keyboard) | Play the two rows of letter keys (the on-screen piano shows which). ←/→ change the octave, **Space** is the sustain pedal. The computer keyboard and the on-screen piano work in any mode. |
| **MIDI** | Pick the device from the list. If you plugged it in with the app open, click **Atualizar** (Refresh). Pitch bend, mod wheel and sustain pedal work out of the box. |
| **Guitarra** (Guitar) | Pick the audio input (ideally an audio interface) and the channel. Click **Calibrar** (Calibrate) and leave the guitar still for 2 seconds while the app measures your interface's noise and sets the gate (orange line) 10 dB above it. The level going into the pedals is automatic (see **Ganho** below). You can also set the **Gate** by hand. |

Guitar panel:
- **Gate:** below this level the guitar is ignored by the note detector. It
  is measured on the level coming from the interface, so the **Ganho** knob
  doesn't change it.
- **Ganho** (Gain): the guitar level going into its pedals (Guitar tab). With
  **AUTO** on (the default) it sets itself from how hard you play: strong
  picks reach the level the amps were tuned for, whether your interface comes
  in at -25 or -3 dBFS, so the amps break up and the effects come through
  next to the synth. It follows your playing slowly (a few seconds), so the
  dynamics of a phrase stay, and it doesn't rise in silence. The knob shows
  the gain in use. Click **AUTO** to set it by hand (then **Calibrar** also
  sets it from a few hard picks). It doesn't change which notes are detected.
- **Mistura** (Blend): balance between the synth and the guitar's own sound.
  All the way left is synth only, the middle is both at full level, all the
  way right is guitar only. The Guitar tab has the same three choices as
  buttons.
- **Synth: Notas | Acordes | Direto** (Notes | Chords | Direct): how the
  synth follows the guitar (see below).
- **Oitava** (Octave): plays the synth 1 or 2 octaves up or down (great for
  bass lines).
- **Bends** (Notes mode): the synth follows bends and vibrato. It starts each
  note exactly on pitch, ignores the unsteady readings of the first 90 ms,
  and holds still when you mute the string (muting raises the pitch up to
  half a semitone).
- **Ataque imediato** (Immediate attack, Notes mode): see below.
- **Afinador** (Tuner): turns green when the string is in tune. It follows
  the chosen tuning and shows the nearest string and how many cents it is
  off. The square button (or a click on the tuner) opens it full screen:
  a big note, a wide needle, the strings of the tuning (each turns green
  once it holds within 3 cents) and two settings:
  - **Afinação** (tuning): chromatic, standard, Drop D, DADGAD, half and
    whole step down, Drop C#, Drop C, Open G, Open D, Open E, Open C,
    7-string, 4- and 5-string bass.
  - **Lá (A4)**: the reference pitch, 415 to 466 Hz (440 by default). It
    also retunes the synth and the guitar's note detection, so you can play
    along with a piano or a recording at 442 or 432 Hz.

#### Notes mode

Each note is recognized (pitch detection) and played on the synth. Play
**one note at a time** (detection is monophonic). Strings you let ring are
handled (see below), but muting them still gives the cleanest result; prefer
the neck pickup. A new pick restarts the note; hammer-ons and slides
glide to the next note.

Time from pick to sound, measured with a simulated guitar in the tests (not
counting the sound card):

| Notes | Note recognized | With **Ataque imediato** |
|---|---|---|
| Drop-D low D | 27 ms | sound starts at ~1 ms |
| Low E, A and D strings | 19 ms | sound starts at ~1 ms |
| G string and up | 12 ms | sound starts at ~1 ms |

For comparison, published measurements put Jam Origin MIDI Guitar at about
30 ms on low notes and hexaphonic-pickup systems (Fishman TriplePlay) at about
13 ms on the low E. Nothing that recognizes the note can go much lower: one
cycle of the low E alone lasts 12 ms.

**Ataque imediato** (Immediate attack, on by default): the sound starts as
soon as the pick is detected, muffled and at the previous note's pitch, then
snaps to the right note (filter opens, pitch jumps) when the note is
recognized. Your ear hears the sound start at the pick, so the delay feels much
shorter, especially on the low strings. A hit on the strings that doesn't turn
into a note fades out in ~30 ms. If the "click" at the start bothers you in a
preset, switch it off. It is disabled while the arpeggiator is on.

To cope with a real guitar, the detector:
- recognizes a **pick by the pick's high-frequency click** (not by level
  changes, which on a low string fluctuate all the time), and only if the
  level rises;
- reads the pitch only when the whole analysis window holds sound from after
  the pick (no leftovers of the previous note or of ringing open strings);
- allows 0.7 semitone of tolerance around the sounding note (the string starts
  slightly sharp and settles);
- changes note without a new pick (hammer-on, slide) only after 20 ms of
  consistent readings;
- treats a one-semitone change in the first 80 ms after a pick as the **same
  note being corrected** (a string arriving from a semitone below/above): it
  switches as soon as the reading is nearer the neighbour, and the synth
  glides there in 8 ms without retriggering. In the tests, time on the wrong
  note dropped from 25 ms to 3 ms;
- **starts** a note only after an attack (a pick, or sound coming out of
  silence): steady hum and noise never become notes, even with a low gate;
- **subtracts the strings that are still ringing** (harmonic cancellation):
  when you pick a new note while earlier ones keep sounding, the detector
  checks which of them are really still there, removes them from the signal
  with comb filters tuned to each one, and reads the new note from what is
  left. A new note that is an octave, fifth or two octaves above a ringing
  string (which the comb would also remove) is found by which of the old
  string's harmonics suddenly got louder;
- **ends** a note only when it is really gone: below the gate, the note keeps
  sounding while the detected pitch still matches it (down to 16 dB lower),
  so a high gate doesn't cut notes short.

With strings left ringing, in random phrases from the test suite, notes
recognized correctly went from 754 to 1149 out of 2304, and wrong or extra
notes fell from 594 to 384. Very fast lines over long-ringing strings (under
0.3 s per note) are still the weak spot.

**Chords:** Notes mode recognizes one note at a time. On a chord it holds a
single note without jumping around, but that note is not always part of the
chord. **Acordes** (Chords, experimental) adds a second detector that looks at
a longer window (~85 ms) of the spectrum and finds up to 3 notes, one at a
time: it picks the note whose harmonics are strongest (only if its
fundamental is really there), removes its harmonics and looks again. When it
finds 2 or 3 notes right after a pick, it takes over and the synth plays the
chord, about 90 ms after the pick; when you go back to single notes, Notes
mode takes over again. Notes are tracked by name, so octave doublings don't
count. A string you let ring from an earlier note doesn't turn into a chord:
a chord note has to start (or get louder) at the pick. Bends are not
followed inside a chord. In the tests, 8 strummed chords (power chords,
major, minor) come out with the right notes, and a phrase of open strings
left ringing stays single notes. Direct mode still turns a chord into a
synth fuzz with no delay.

The detector runs inside the audio callback every 64 samples (1.3 ms), with
three YIN analysis windows: short (11 ms) for notes from 180 Hz up, medium
(17 ms) for the low strings, and long (27 ms) only for drop-D. The note
starts at the exact point in the audio block where it was recognized, so the
buffer size doesn't add to this delay.

#### Direct mode

Instead of recognizing the note and then playing it, the synth uses the
string's own waveform as its sound source, like guitar synth pedals (Boss SY).
OSC1 is the string's waveform reshaped: square (the sign of the wave), sine
(the isolated fundamental), saw and triangle (derived from the zero
crossings). So:

- there is no delay beyond the audio buffer (the sound starts at ~1 ms);
- there are no wrong notes for the synth to jump between: with strings ringing
  strongly, the time with an audibly wrong pitch went from ~6% (Notes mode) to
  under 1% in the tests;
- bends and vibrato follow automatically;
- chords turn into a synth fuzz (like the analog guitar synths).

A band-pass filter around the note removes harmonics and lower ringing
strings; it opens on each pick and closes around the note once it is
confirmed. Right after the pick the sound comes from the string's own
crossings (no delay). As soon as the note detector (the same one Notes mode
uses) confirms the note, OSC1 crossfades in 4 ms to an oscillator locked to
that frequency, bends included, and the string's crossings only keep its
phase aligned; OSC2 and the octave shift lock to it too. The gate also
follows the detector: while it holds a note the sound stays open, it closes
when you mute the string or the note ends, and a hammer-on or slide without a
pick reopens it. Steady hum above the gate never plays: if no note is
confirmed within 150 ms, the sound closes. On a real recording, compared with
what Notes mode heard, wrong pitch went from 10.5% to 1% and silence while a
note was sounding from 18% to 9%. Filter, envelopes (triggered by the pick),
LFO and the modulation matrix work as on the synth. MIDI output, harmonizer
and arpeggiator need Notes mode.

#### If the guitar still misbehaves

In Guitar mode, click **Gravar** (Record), play a few single notes and a
chord, and stop. Besides the normal recording, the `gravacoes/` folder gets
`...-guitarra.wav` (left: the raw guitar input; right: what the synth played)
and `...-ajustes.txt` (gate, gain and all other settings). These two files are
enough to reproduce and fix the problem exactly.

#### Lowering the sound card's delay

In the **gear** button on the top bar (audio settings):
- **Buffer size:** 32 to 512 samples. 32 or 64 give the least delay (32 works
  best with ASIO). If you hear clicks, raise it.
- **Exclusive mode (Windows):** the app takes the sound card for itself
  (WASAPI).
- **ASIO (Windows):** with an audio interface, choose the `ASIO: ...` output.
  The guitar input then comes from the same driver, and **Painel do driver**
  (Driver panel) opens the manufacturer's control panel. If the driver refuses
  48000 Hz, change the rate there. Usually the lowest-latency path.
- **Measure the real latency:** connect a cable from the interface's output to
  its input (or hold the mic to the speaker) and click **Medir** (Measure). The
  app plays 5 clicks, listens for each one coming back and shows the median
  round-trip time.

#### Diagnostics

Also in the gear button: if the sound clicks, drops out or distorts, look at
**Diagnóstico** (Diagnostics). It counts since the audio was opened (or since
**Zerar**, Reset):
- **Processador** (Processor): how much of each audio block's time the app
  uses, average and peak. Above 90% the sound breaks up.
- **Blocos atrasados** (Late blocks): blocks that took more than 90% of the
  time available. Raise the buffer.
- **Picotes do sistema** (System dropouts): times the audio fell behind the
  clock (driver, other programs, power saving).
- **Falhas da ponte** (Bridge faults): with input and output on different
  devices, times samples ran out or piled up. Use the same interface for both.
- **Guitarra saturada** (Guitar clipping): the guitar hit the interface's
  maximum, so the distortion comes from there. Lower the gain knob on the
  interface.
- **Limitador** (Limiter): time the output limiter held the volume. Lower the
  master volume.

A line at the bottom says what to do, and the status bar warns when one of
these happens while you play. In the plugin, the status bar shows the
processor use.

If the delay feels much longer than the numbers above, most of it is probably
the audio path, not the note detection: on Windows, shared mode can easily add
20 to 40 ms. Measure it and switch to ASIO or exclusive mode.

**Input and output on different devices** (for example the guitar interface
as input and the PC's headphone jack as output): each device has its own
clock, and with a single duplex connection the small difference between them
shows up as clicks. The app detects this and opens them as two connections
joined by a bridge that slowly resamples the input to the output's clock
(the difference is learned, inaudibly). The audio window shows when the
bridge is on and how much it adds (one block of each side, a few ms). Using
the same interface for both, or ASIO, is still the lowest-latency setup.

### 2. Shape the sound (tabs)

- **Som** (Sound): waveforms, filter, envelopes and the LFOs. **Uníssono**
  (Unison) stacks detuned copies of each note and **Espalhar** (Spread) sets
  how far apart they are in pitch; **Largura** (Width) spreads them between
  left and right (0% = mono). 7 copies with saw waves is the classic
  supersaw. The LFO box switches between **LFO 1** and **LFO 2**; pick a
  shape and a **Tempo** (a note value synced to the BPM) or leave it on
  **Livre** (Free) to use the rate knob in Hz. **Reinicia** (Restart) makes
  the wave start over with each new note, so every note gets the same wobble
  or gate. LFO 2 is used from the Modulation tab.
- **Efeitos** (Effects): the pedalboard. Stomp the big switch to turn a pedal
  on; drag a pedal by its handle to change the order. The "Cadeia de sinal"
  (signal chain) line shows the path. Delay **Tempo** in 1/8, 1/16... follows
  the BPM.
- **Guitarra** (Guitar): choose what you hear: **Só synth** (synth only:
  the guitar just plays the notes), **Synth + guitarra** (both together) or
  **Só guitarra** (guitar only). The guitar's sound goes through its own
  pedals, in this order, while the synth uses the Effects tab. They are on
  two pages (switch at the top right): **Antes do amp** (before the amp) and
  **Amp e efeitos** (amp and effects); the number on each page shows how
  many of its pedals are on. The arrows at the bottom of each pedal move it
  earlier or later: the four before the amp in any order (wah after the
  drive, octave after the wah...), and modulation, delay and reverb in any
  order after the amp. The order is saved in presets and can be undone.
  - **Dinâmica** (Dynamics): noise gate (cuts hiss between notes; off at the
    minimum) and compressor (**Sustain**).
  - **Oitava** (Octave): **Oitavas** mixes one or two octaves below, one
    above and the original string (works with chords too). On single notes
    it uses the detected pitch: grains of just two periods, so the new voice
    comes in about 5 ms after the note, without wobble. **Whammy** shifts the
    pitch by an interval (+2 octaves to -2 octaves) as the **Pedal** knob
    moves; map an expression pedal to it with MIDI learn.
  - **Wah:** a resonant band-pass sweeping 350 Hz to 2.4 kHz. **Auto**
    opens with your picking (envelope filter, with **Sensibilidade**),
    **Ritmo** (rhythm) sways at a set speed, **Pedal** follows the knob or a
    MIDI expression pedal on CC 11 (mapped by default). A bar shows where the
    filter is.
  - **Drive:** **Overdrive** (smooth mid-focused distortion, the classic
    solo pedal) or **Boost** (clean, up to +20 dB, to push the amp into
    distortion), with **Drive**, **Tom** (tone) and **Nível** (level). At
    level 0 dB the overdrive comes out at about the same volume as off.
  - **Amp:** **Limpo** (Clean), **Crunch**, **Lead** or **Fuzz**, with
    **Ganho** (gain), **Volume**, **Graves/Médios/Agudos** (bass/mid/treble)
    and **Caixa** (cabinet; turn it off to feed a real amp). Each type comes
    out at about the clean guitar's volume. The list under the knobs picks
    the cabinet: **Clássica** (filters) or a recording of a real cabinet
    (impulse response): 4x12 (versatile), Twin (clean), AC30 (crunch),
    Bassman (blues), Marshall (rock), Mesa (heavy), 1x12 (lead). All come
    out at the same volume. **Sua IR** (Your IR): click the folder button
    next to the list (in the app or the plugin) or drag a cabinet IR `.wav`
    onto the app window; it is copied to the user data folder
    (`%APPDATA%\VirtualSynth`, `~/Library/Application Support/Virtual
    Synth` or `~/.local/share/VirtualSynth`), so the app and every plugin
    use it; open windows pick up a new one within a second. On Linux the
    file window needs zenity or kdialog.
  - **Modulação** (Modulation): chorus, phaser or tremolo.
  - **Delay** (free or in time with the BPM) and **Reverb**.

  The guitar starts sounding at the pick, with no added delay. The **Pedais**
  (Pedals) presets are ready-made guitar sounds; if they sound weak or the
  distortion barely kicks in, raise **Ganho** in the input panel.
- **Modulação** (Modulation): each row is a cable. Example: source LFO, via
  mod wheel, destination pitch = vibrato that appears when you move the wheel.
- **Arp / Harmonia** (Arp / Harmony): switch on the arpeggiator and hold a
  chord. In the harmonizer, pick the interval, key and scale of the song.
  "Só guitarra" (guitar only) leaves the keyboard alone; "Tudo" (everything)
  harmonizes any input.
- **Looper:** **Gravar** (Record) → play → **Fechar o loop** (Close loop) →
  **Gravar por cima** (Overdub)... The **Enter** key presses the big button, so
  you don't have to let go of the guitar. **Salvar loop** (Save loop) writes what is in the
  looper to `gravacoes/loop-<date>-<time>.wav` (16-bit stereo, without the
  loop volume and without the drums), to keep or take to a DAW.
- **Bateria** (Drums, in the Looper tab): turn it on and pick a style. The
  grooves were played by real drummers (Groove MIDI Dataset) and sound on a
  recorded acoustic kit (MuldjordKit); each hit keeps the drummer's own
  timing and strength, scaled to the **BPM** above. **Viradas** (fills) every
  4 or 8 bars or only with the **Virada** button, followed by a crash. With
  **Junto com o looper** (locked to the looper), starting a recording takes
  the drums back to bar 1 and closing it ends the loop at the end of a bar
  (pressed just after a bar line, it cuts there; otherwise it records to the
  end of the bar). The drums are not recorded into the loop (they keep
  playing under it) but they are in the WAV recording. While the drums play,
  the metronome stays quiet (it comes back when they stop).
  In the **plugin** the drums have their own tab (in place of the looper)
  and follow the DAW: they play only while the transport plays, in the
  project's tempo, from the bar where the song is (bar 1 of the project is
  the start of the groove), and they follow jumps. Their settings are saved
  with the project.
- **Saída MIDI** (MIDI out): in **Enviar** (Send), choose **Guitarra** (only
  the played guitar note, with bends) or **Tudo** (also keyboard, harmony and
  arpeggio). Then choose the destination:
  - **Linux and macOS:** use the virtual port "Sintetizador". It shows up as a
    MIDI input in your DAW.
  - **Windows:** install **loopMIDI** (free), create a port, click **Atualizar**
    (Refresh) and select it here and in the DAW.

  Set the instrument's pitch bend range in the DAW to the same value as here
  (default 2). To hear only the DAW's instrument, set the synth **Nível**
  (Level) to 0, or choose **Só guitarra** in the Guitar tab to keep hearing
  the guitar.

### 3. Top bar

- **Preset:** the ‹ › arrows step through presets. Click the name to open the
  **browser**: categories on the left, search by name or sound ("delay",
  "vibrato"...), click to audition, double-click or Enter to close. The ↑ ↓
  keys also change preset.
- **PT | EN:** interface language.
- **Salvar** (Save): type a name, pick a category and press Enter. The preset
  goes to the `presets/` folder and shows up in the browser. Presets don't
  change the input, the gate or the master volume.
- **MIDI Learn:** switch it on, click a control (it gets an orange outline) and
  turn a knob on your controller; that knob now controls the item.
  Right-click to undo. The map is saved in `midi-learn.txt`.
- **Gravar** (Record): records everything that comes out (without the
  metronome) to `gravacoes/`.
- **Pânico** (Panic): silences all notes and stops the looper.

Hover over any control to see what it does. The app remembers the input,
devices, buffer, preset and all settings in `configuracoes.ini`.

| | |
|---|---|
| ![Guitar tab: the guitar's own pedals](docs/guitarra.png) | ![Preset browser](docs/presets.png) |
| ![Sound tab](docs/som.png) | ![Arpeggiator and harmonizer](docs/arp-harmonia.png) |
| ![Looper](docs/looper.png) | |

## Building

Only needed to work on the code. The project uses CMake. On the first build it
**downloads** raylib (window), miniaudio (audio) and PortMidi (MIDI) and, on
Windows, also PortAudio and the ASIO SDK, so you need an internet connection.
The Inter font is in the repository and gets embedded in the executable.

### Linux (Ubuntu/Debian)
```sh
sudo apt install build-essential cmake git libasound2-dev libx11-dev libxrandr-dev \
                 libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev
cmake -B build
cmake --build build -j
./build/synth
```

### macOS
```sh
xcode-select --install
brew install cmake
cmake -B build
cmake --build build -j
./build/synth
```

### Windows
Use **MSYS2** (https://www.msys2.org). Open the "MSYS2 UCRT64" terminal and
run:
```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake git make
cmake -B build -G "MSYS Makefiles"
cmake --build build -j
./build/synth.exe
```
`synth.exe` comes out with everything embedded: you can copy it to another
computer. Visual Studio (MSVC) is not supported, because the code uses
`pthread` and C11 atomics.

Options:
- Without MIDI: `cmake -B build -DSYNTH_MIDI=OFF`.
- Without ASIO: `-DSYNTH_ASIO=OFF`.
- Cross-compiling from Linux to Windows (how the downloads are built):
  `cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake`.

**ASIO SDK.** The Windows build includes ASIO support. The Steinberg ASIO SDK
2.3 is downloaded during configuration (from the `jcelerier/asio-2` mirror).
To use the official zip, already extracted:
`cmake -B build -DASIOSDK_DIR=C:/path/to/asiosdk`.

**Automatic downloads.** `.github/workflows/release.yml` builds and tests on
all three systems on every push (the tests also run on a real Windows
machine). To publish a new version, on the repository page go to
**Releases → Draft a new release**, create the tag (e.g. `v2.1.0`) and click
**Publish release**. A few minutes later the three downloads are attached
automatically. Before that, update the version number in `CMakeLists.txt`
(macOS and VST3 bundles) and `src/plugin_clap.c` (`VSYNTH_VERSION`).

## Code layout

```
src/
  main.c        program start, command-line options, data folder
  gui.c         screens, dialogs and remembered settings
  ui.c          hand-drawn widgets (knobs, buttons, lists, tooltips)
  audio_asio.c  ASIO drivers on Windows (PortAudio + ASIO SDK)
  engine.c      audio engine: note path (octave -> harmonizer ->
                arpeggiator -> synth/MIDI out), mixing, metronome, devices
  params.c      table of all parameters, tooltips, presets
  synth.c       voices, oscillators, filter, envelopes, modulation matrix
  fx.c          distortion, chorus, phaser, delay, reverb (Freeverb)
  cab_irs.c     bundled guitar cabinet impulse responses (from Guitarix)
  userdir.c     user data folder shared by the app and the plugins
  undo.c        undo/redo snapshots of the sound parameters
  drums.c       practice drums: kit player and groove scheduler
  drum_grooves.c  real drummers' grooves (generated from the Groove MIDI Dataset)
  filedlg.c     system file window (choose an IR .wav)
  gtrfx.c       the guitar's own pedals: gate, compressor, octave/whammy, wah, overdrive/boost, amp (2x
                oversampled) with tone stack and cabinet, modulation,
                delay, reverb
  arp.c         arpeggiator
  looper.c      looper with overdub and undo
  pitch.c       pitch detection (YIN) and note tracker
  guitar.c      guitar input analysis (runs inside the audio callback)
  chord.c       chords (experimental): up to 3 notes from the spectrum
  update.c      the app updating itself from GitHub releases
  version.h     the version number (CMake reads it too)
  gtr_direct.c  Direct mode: the synth made from the string's own waveform
  midi.c        PortMidi: input, output (guitar -> MIDI) and MIDI learn
  drift.c       bridge between two devices with different clocks
  plugin_clap.c the CLAP plugin (the VST3 wraps it with clap-wrapper)
  plugin_gui_*.c the plugin window on Windows, macOS (.m) and Linux (X11)
  rlsoft/       the part of raylib the interface uses, drawn in software,
                so the plugin shows the app's screen inside the DAW
  recorder.c    WAV recording
  i18n.c        interface language; i18n_table.c has the translations
  queue.h       lock-free queues between the threads and the audio
tests/
  test_dsp.c        tests that run without a sound card
  test_midi_out.c   MIDI output bytes, with a fake PortMidi
  test_clap_host.c  loads the plugin like a DAW and checks it
  test_gui_redraw.c the plugin window's partial redraw = full redraw
  bench_plugin.c    the plugin's CPU use (run by hand)
```

Rules that keep the sound click-free:
- The audio callback **never waits**: no mutexes, malloc or disk access.
- **Parameters are smoothed** (~30 ms): turning a knob fast doesn't "zipper".
- **Denormals** (tiny numbers at the end of a reverb tail that can make the
  CPU up to 9x slower) are flushed to zero (FTZ/DAZ).
- The interface, MIDI and guitar talk to it through **lock-free queues**
  (`queue.h`) and **atomic parameters** (`params.c`).
- The guitar analysis (incremental YIN) runs inside the callback at a small,
  constant cost per step: only the new samples enter and leave the sums,
  in 16-sample blocks summed with SIMD (AVX2 when the CPU has it).
- The plugin window is drawn in software, but only the 32x32 blocks whose
  drawing commands changed are redrawn and sent to the screen.

**Translations:** the code is written with the Portuguese text, and `tr()`
(`src/i18n.c`) looks up the English in `src/i18n_table.c`. A text missing from
the table shows in Portuguese; build with `-DI18N_LOG_MISS` to list those.

To add a parameter:
1. Add its name **at the end** of the list in `params.h` (the plugin uses the
   position as the parameter's ID, so DAW projects keep their automation).
2. Describe it in `params.c`.
3. Read it with `param_get()` where the audio needs it.
4. Write its tooltip in the `HELP` table in `params.c`.
5. Draw the control with `ui_knob()` or `ui_param_switch()` in `gui.c`.
6. Add the English for its label and tooltip to `i18n_table.c`.

It then works with presets and MIDI learn automatically.

## Tests

```sh
cmake --build build && ./build/test_dsp && ./build/test_midi_out \
  && ./build/test_clap_host build/VirtualSynth.clap && ./build/test_gui_redraw
```

The tests:
- simulate guitar strings (Karplus-Strong) and check the detected notes: from
  drop-D to the high E, the chromatic scale with 5 kinds of noise, riffs,
  octave jumps and the same note picked repeatedly;
- play a "dirty" simulated guitar (slightly inharmonic overtones, strings
  ringing in sympathy, mains hum): single notes, the same note picked 6 times,
  a fast phrase, vibrato, hammer-ons and chords; strong hum with a low gate
  must not create notes, and a high gate must not cut notes short;
- check Direct mode: sound at the pick, almost no audibly wrong pitch with
  strings ringing strongly, silence between notes, valid output on chords;
- check Immediate attack (sound at the pick, right note afterwards) and that
  hits on the strings without a note don't leave sound hanging;
- check that the effects stay stable, even with every knob at maximum;
- check the guitar's pedals: "synth only" keeps the guitar out, "guitar
  only" with pedals off is the clean guitar with no delay, each amp type is
  level-matched and starts at the pick, everything at maximum stays stable,
  and the noise gate closes on hiss but lets notes through;
- check that the input gain doesn't change which notes are detected (same
  notes at 1x and 6x), and that the synth stays on pitch at the attack and
  while a string is being muted;
- check every factory preset: known keys, category order and valid sound;
- check arpeggiator timing and looper overdub/undo;
- test the harmonizer (including bends) and the sequence sent to the DAW;
- measure knob smoothing and the gain from denormal protection;
- save and load presets;
- measure latency through a simulated cable from the output to the input;
- check the bridge between two devices with clocks up to 1000 ppm apart (no
  dropouts, clean sine) and the automatic gate calibration;
- render `demo.wav` with the full engine;
- load the plugin like a DAW: MIDI and guitar sound at 44.1 to 192 kHz,
  guitar notes out as MIDI, independent instances, state save/load, text
  round trip of every parameter. CI also runs the official clap-validator;
- check that the plugin window's partial redraw gives exactly the same
  pixels as a full redraw, using the interface for 1800 frames at four
  window sizes.

To measure the plugin's CPU use: `./build/bench_plugin ./build/VirtualSynth.clap`
(optional: sample rate, block size, effects on 0/1).

To try the interface without a sound card: `./build/synth --null-audio`.
To take a screenshot: `--screenshot screen.png`, with `--tab N` (0 Sound,
1 Effects, 2 Modulation, 3 Arp/Harmony, 4 Looper, 5 MIDI out, 6 Guitar),
`--mode N` (0 keyboard, 1 MIDI, 2 guitar) and `--preset N` to choose what
shows. The interface follows the system language; set `LANG=pt_BR.UTF-8` or
`LANG=en_US.UTF-8` to pick one.

## License

GPLv3 (see `LICENSE`). ASIO support uses the Steinberg ASIO SDK under its
GPLv3 license option, which requires the whole program to be GPLv3 as well.
ASIO is a registered trademark of Steinberg Media Technologies GmbH.
The Inter font is under the SIL Open Font License
(`assets/fonts/OFL-Inter.txt`). The bundled cabinet impulse responses
(`src/cab_irs.c`) come from [Guitarix](https://github.com/brummer10/guitarix)
(Hermann Meyer, James Warden, Andreas Degert, Pete Shorthose), GPL 2 or
later; here only their volume was evened out.

The drums use the [Groove MIDI Dataset](https://magenta.tensorflow.org/datasets/groove)
by Google Magenta (Jon Gillick, Adam Roberts, Jesse Engel, Douglas Eck and
David Bamman, "Learning to Groove with Inverse Sequence Transformations",
ICML 2019), CC BY 4.0: 2-bar loops and 1-bar fills were cut from the
recordings and mapped to the kit (`src/drum_grooves.c`, made by
`tools/drums_grooves.py`). The kit is the
[MuldjordKit](https://github.com/sfzinstruments/DrumGizmo.MuldjordKit) by
Lars Muldjord / DrumGizmo, CC BY 4.0: its close, overhead and room mics were
mixed to stereo and a few hits per drum were kept
(`assets/drums/drum_kit.flac`, made by `tools/drums_mix.py`). Both licenses
are in `assets/drums/`.
