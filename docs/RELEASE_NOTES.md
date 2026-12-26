## electropiano v0.86

### One clear way to the instrument
- **Six instruments in one row**: Rhodes, Wurlitzer, Clavinet, Electric Grand, Pianet and Hybrid. The Clavinet, grand and
  Pianet are no longer hidden on the Keys page.
- **Each shows only what it has**: the years and the Dyno switch on the Rhodes, pickups and rockers in plain sight on the
  Clavinet, tine or reed and the two pickups on the Hybrid. Nothing on the panel is dead.
- The **amp** chooses its own circuit, Suitcase or 200A, for every instrument.
- **One note**: a picture of middle C and its overtones that follows the knobs.
- Effects in the order of the signal, and a click on a panel's title opens the page with the rest of it. The Macros page
  is now called **Lab**.

### Presets
- A new browser: groups for favourites, last used, your own and every instrument, with counts; arrow keys, random, rename.
  A click loads and the browser stays open.
- **12 new presets** for the Clavinet, grand, Pianet and Hybrid (51 in all).
- Saving says when it would replace a preset. Deleted presets go to a folder from where you can put them back.
- Projects remember their preset by name.

Projects from before open as they were and sound the same.

---

## electropiano v0.85

### The window
- **See the modulation**: a blue ring on every knob that is being moved, and *Move with LFO 1* and others in its right-click menu.
- **Pictures you can drag** for the pedal, envelope filter, phaser, chorus, microphone, reverb, echo, compressor and LFOs.
- **Type any value**: click the number under a knob or beside a slider.
- **Help** for every control when the mouse rests on it.
- The pitch and modulation wheels follow your keyboard and can be dragged. They were only a drawing before.
- Calmer colours, larger small print, and no more empty corners on the FX, Space and EQ pages.

### New instruments
- **Clavinet** with its pickup and filter rockers and mute, **electric grand** and **Pianet**, on the new
  **Keys** page, and the Rhodes **Mk II** and **Mk V**. Eleven new presets.

### Your own instrument
- **Key by key**: draw level, tuning, decay and tone for every key.
- **Learn my keyboard** fits the hammers to the velocities your keyboard really sends.
- **Dampers**, **Pedal** and **To Amp** beside Thump, for the noise of the action.

### Pedals, cabinets, outputs
- A **pedal** before the amp: overdrive, fuzz or wah.
- **Load your own** cabinet impulse response (`.wav`), saved with the project, with no added latency.
- Two more stereo outputs in VST3 and CLAP: **Direct** (before the amp) and **Mechanics**.

### Fixed
- Clicking the number beside a slider moved the slider to its maximum.
- Turning a knob with the mouse wheel couldn't be undone.
- The EQ's read-out was drawn under its on / off switch, and values just below zero read "-0.0".
- **MIDI controllers did nothing** once mapped to a knob, the factory mappings (CC 71, 74, 91, 92, 93)
  included.

Projects from 0.84 open as before and sound the same. Projects saved with 0.85 can't be opened in 0.84.

---

## electropiano v0.84

A big update: a much faster editor, switches on every effect, deeper effects, one-knob easy
controls and your own tunings.

### Faster editor
- **Windows and Linux**: the editor draws about 6x faster, and meters, keys and the analyser now
  repaint only themselves. The stutter when playing, turning knobs or watching the EQ analyser is gone.
- **macOS**: about 5x faster too. Everything animates at 60 fps.

### Effects
- **On / off switches** on the envelope filter, phaser, tremolo, chorus, echo, reverb, EQ and
  compressor. Switching off keeps the settings.
- New **FX** page with the effects in depth:
  - **Envelope filter**: Freq, Resonance, Release, Mode (Classic, Low-pass, Band-pass, High-pass)
    and Direction (opens or closes as you play harder).
  - **Phaser**: Depth, Center, Feedback (−95 to +95 %), Stereo, 2 – 12 Stages and Tempo Sync.
  - **Chorus**: Rate, Depth, Delay (flanger to doubling) and Width.
  - At their defaults they sound as before.

### Easy controls
- **Decay**, **Tone**, **Drive** and **Mod** beside the keyboard, on every page. Each moves every
  setting behind one idea at once: Tone, for instance, moves bass and treble, chime, hammer
  hardness, the EQ shelves and the cabinet mic. Mod scales the whole modulation matrix and the
  modulation effects (0 = none, up to double).
- Knobs moved by an easy control show a blue ring and the value you hear.
- The keyboard strip shows 49 keys to make room.

### Modulation
- LFOs now run up to **400 Hz** (the first three quarters of the knob are unchanged).
- Each LFO shows its shape with a dot running at its speed, and each matrix slot shows what it is
  doing to its target right now.

### Tuning
- 17 more built-in scales: Kirnberger III, Vallotti, Young, sixth- and third-comma meantone,
  7-limit just intonation, the harmonic series, Maqam Rast and Bayati, Slendro, Pelog, 17-, 22- and
  53-EDO, Bohlen-Pierce and Carlos Alpha.
- **Custom scale**: drag a note's bar on the Play page to retune it in every octave.

### Realism
- **Condition** and **Sympathetic** are much stronger towards the top of their knobs (the presets'
  20 % sounds as before). Sympathetic resonance now also rings lightly without the pedal.

### Audio Unit
- The Audio Unit now passes Apple's validation (`auval`). Its manufacturer code changed, so
  projects that used the old AU need it inserted again (CLAP and VST3 are unaffected).

### Downloads

| File | Contents |
|---|---|
| `electropiano-v0.86-macOS-Universal.zip` | CLAP, VST3, AU, LV2, standalone app (Apple Silicon + Intel) |
| `electropiano-v0.86-Windows-x64.zip` | CLAP, VST3, LV2 |
| `electropiano-v0.86-Linux-x64.tar.gz` | CLAP, VST3, LV2 (X11) |

Installation and every control are explained in the
[user manual](https://github.com/mtyas/electropiano/blob/main/docs/MANUAL.md). The macOS builds are
not notarised yet: see *Installing* in the manual if macOS blocks them.
