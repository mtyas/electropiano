# electropiano

**Physically modelled Rhodes, Wurlitzer, Clavinet, electric grand and Pianet — and hybrids you put together yourself.**

[![Builds](https://github.com/mtyas/electropiano/actions/workflows/build.yml/badge.svg)](https://github.com/mtyas/electropiano/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/mtyas/electropiano?include_prereleases)](https://github.com/mtyas/electropiano/releases)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
![Platforms](https://img.shields.io/badge/platforms-macOS%20%7C%20Windows%20%7C%20Linux-informational)
![Formats](https://img.shields.io/badge/formats-CLAP%20%7C%20VST3%20%7C%20AU%20%7C%20LV2%20%7C%20Standalone-informational)

![electropiano](docs/images/editor_rhodes.png)

electropiano doesn't play back recordings. Every note is computed from the mechanics and
electronics of the instrument: a felt hammer hitting a steel tine or reed, the vibration
passing a magnetic or electrostatic pickup, and an amplifier. Because the instrument is
simulated part by part, you can rebuild it — put a **Rhodes tine through a Wurlitzer 200A
amplifier**, or a **Wurlitzer reed on a Rhodes pickup**.

**[Download](https://github.com/mtyas/electropiano/releases)** ·
**[User manual](docs/MANUAL.md)** ·
[mtyas.com](https://mtyas.com) ·
[Support on Ko-fi](https://ko-fi.com/mtyas)

---

## Highlights

- **Six instruments in one row**: click one and the window shows only what that instrument has
  - **Fender Rhodes** (Mk I and Dyno voicings): a port-Hamiltonian hammer, tine and tone bar
    after Falaize & Hélie and [PyPHS](https://github.com/pyphs/pyphs), solved with an
    energy-conserving scheme, and their magnetic pickup law.
  - **Wurlitzer 200A**: a C++ port of [OpenWurli](https://github.com/hal0zer0/openwurli) —
    reed, electrostatic pickup and the 200A's amplifier simulated component by component.
  - **Clavinet, electric grand and Pianet**: struck and plucked string and reed models with the
    Clavinet's pickup and filter rockers and a mute; and the Rhodes through the years, Mk I, Mk II and Mk V.
- **Every key voiced by itself** — level, tuning, decay and tone drawn across the keyboard, velocity
  calibration that learns what your keyboard sends, and key, damper and pedal noise with their own output.
- **Hybrids** — a tine or a reed, on a magnetic or an electrostatic pickup, into the Suitcase amp or the
  200A circuit, mixed freely; and either amp for every instrument.
- **100+ controls** across nine pages, with labels and read-outs that follow the instrument you
  choose: hammer, tine/reed, pickup geometry, amp, envelope filter, phaser, chorus, tape echo, reverb.
- **Knobs that show what happens** — rings for the modulation, pictures you can drag, values you can
  type, help for every control, and pitch and mod wheels beside the keyboard.
- **Easy controls** — **Decay**, **Tone**, **Drive** and **Mod** knobs beside the keyboard, each
  moving every setting behind one idea at once; the knobs they move show where they've been taken.
- **Effects in depth** — an FX page with an overdrive, fuzz or wah pedal, a multi-mode envelope filter (resonance, release,
  direction), a 2 – 12-stage phaser with feedback and stereo spread, and a chorus with rate, depth,
  delay and width; every effect, the EQ and the compressor has an **on / off** switch.
- **MPE and per-note expression** — per-note pitch bend (tines and reeds, even while they ring),
  pressure and slide; CLAP note expressions.
- **Modulation matrix** — two LFOs (five shapes, up to 400 Hz, tempo sync), six slots, nine
  sources, 39 targets, with live views of each LFO and of what every slot is doing.
- **A lab for the impossible instrument** — tine material (steel → glass → carbon), up to four pickups,
  audio-rate gap FM, and a tine ⇄ reed **morph** inside a held note.
- **A mastering section** — four-band parametric EQ with an interactive curve and live spectrum,
  a full compressor and output limiter, nine miked cabinets with mic position, distance and room or your own impulse response,
  spring or hall reverb, tempo-synced tremolo / phaser / echo, oversampled preamp.
- **Played like the real thing** — repeated notes strike the still-ringing tine, half-pedalling,
  sostenuto, soft pedal and release velocity, sympathetic resonance, and a **Condition** control
  that gives every key its own imperfections, from subtle to well-worn.
- **Microtuning** — Scala `.scl` / `.kbm` files, 24 built-in tunings (historical temperaments,
  just and harmonic scales, maqams, gamelan, EDOs, Bohlen-Pierce), a **custom scale** you draw by
  dragging each note, and MIDI Tuning Standard; saved with the project. Master tune, transpose,
  8 – 64 voices.
- **Studio hall and plate reverbs** with pre-delay, a tri-chorus, keyboard stereo spread.
- **51 factory presets** in a browser with a group for each instrument, favourites, last used, search and random, including OpenWurli's calibrated 200A and cross-instrument hybrids.
- **One resizable editor on every platform** (75 – 200 %), MIDI learn, undo/redo, A/B compare,
  a CPU meter and a playable keyboard.
- **CLAP, VST3 and LV2** on macOS, Windows and Linux, plus **Audio Unit** and a **standalone app**
  on macOS. Notes and automation are sample-accurate in every format; an idle instance uses
  next to no CPU.

<table>
<tr>
<td><img src="docs/images/editor_wurlitzer.png" alt="Wurlitzer 200A"></td>
<td><img src="docs/images/editor_hybrid.png" alt="Hybrid: Rhodes tine through the 200A circuit"></td>
</tr>
<tr>
<td align="center">Wurlitzer 200A (OpenWurli)</td>
<td align="center">Hybrid: Rhodes tine through the 200A circuit</td>
</tr>
</table>

## One window, nine pages

<table>
<tr>
<td><img src="docs/images/editor_mod.png" alt="Modulation matrix"></td>
<td><img src="docs/images/editor_eq.png" alt="Mastering EQ"></td>
</tr>
<tr>
<td align="center">Modulation: live LFOs and matrix, MPE, tempo sync</td>
<td align="center">Four-band mastering EQ with live spectrum</td>
</tr>
<tr>
<td><img src="docs/images/editor_dynamics.png" alt="Compressor and limiter"></td>
<td><img src="docs/images/editor_lab.png" alt="Lab"></td>
</tr>
<tr>
<td align="center">Compressor and limiter</td>
<td align="center">Lab: material, pickups, gap FM, morph</td>
</tr>
<tr>
<td><img src="docs/images/editor_fx.png" alt="FX page"></td>
<td><img src="docs/images/editor_easy.png" alt="Easy controls"></td>
</tr>
<tr>
<td align="center">FX: envelope filter, phaser and chorus in depth</td>
<td align="center">Easy Tone and Drive: the knobs they move show where they've been taken</td>
</tr>
<tr>
<td><img src="docs/images/editor_play.png" alt="Play page"></td>
<td><img src="docs/images/editor_space.png" alt="Space page"></td>
</tr>
<tr>
<td align="center">Play: tunings and a custom scale, pedals and realism, A/B, zoom</td>
<td align="center">Space: cabinets, studio hall / plate / spring reverb, echo, chorus</td>
</tr>
<tr>
<td><img src="docs/images/editor_keys.png" alt="Keys page"></td>
<td><img src="docs/images/editor_clavinet.png" alt="Clavinet"></td>
</tr>
<tr>
<td align="center">Keys: touch, action noise, and a voicing for every key</td>
<td align="center">The Clavinet, with its pickups and rockers</td>
</tr>
</table>

## The instruments

![The six instruments](docs/images/section_instruments.png)

The Rhodes and the Wurlitzer are built from stages, and a hybrid mixes them:

| Stage | Options |
|---|---|
| **Resonator** | **Rhodes Tine** — felt hammer, cantilever tine and tone bar (port-Hamiltonian). **Wurli Reed** — OpenWurli's modal reed, calibrated per key. |
| **Pickup** | **Magnetic** — Falaize & Hélie's flux law: the tine tip's horizontal and vertical offsets set bark and bell. **Electrostatic** — OpenWurli's field-solved reed-to-comb capacitance. |
| **Amp** | **Suitcase** — Rhodes preamp saturation and stereo auto-pan. **200A Circuit** — the 200A's two-transistor preamp with the LDR vibrato inside its feedback loop, volume network and power amp. |

The Clavinet, Electric Grand and Pianet bring strings, reeds and pickups of their own. The
[manual](docs/MANUAL.md) explains every control.

## Install

Grab the archive for your system from
[Releases](https://github.com/mtyas/electropiano/releases):

| System | Copy | To |
|---|---|---|
| macOS (Universal) | `electropiano.clap` / `.vst3` / `.component` / `.lv2` | `~/Library/Audio/Plug-Ins/CLAP` / `VST3` / `Components` / `LV2` |
| Windows (x64) | `electropiano.clap` / `electropiano.vst3` / `electropiano.lv2` | `C:\Program Files\Common Files\CLAP` / `VST3`, `%APPDATA%\LV2` |
| Linux (x64) | `electropiano.clap` / `electropiano.vst3` / `electropiano.lv2` | `~/.clap` / `~/.vst3` / `~/.lv2` |

The macOS builds aren't notarised: if macOS blocks them, see
[Installing](docs/MANUAL.md#1-installing).

## Build from source

CMake builds everything on every platform (macOS: Xcode command-line tools and CMake;
Windows: Visual Studio 2022; Linux: `libx11-dev`):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On macOS the `Makefile` wraps the same build:

```bash
make                          # every format and the tests
make test                     # energy conservation, OpenWurli port, plugin-load and playing tests
make ARCHS="arm64;x86_64"     # universal binaries
make bench                    # CPU per preset; --save / --compare DIR to check a change's sound
```

No external SDKs are needed: the CLAP, VST3 and LV2 interfaces are in `include/`.

### Layout

| Path | |
|---|---|
| `src/dsp/` | Engine, Rhodes voice (`PhsVoice.hpp`), Clavinet / grand / Pianet (`PhsStringPiano.hpp`), effects, cabinets (`PhsCabinet.hpp`), parameters, presets |
| `src/dsp/wurli/` | Wurlitzer 200A model (OpenWurli port) |
| `src/gui/` | Shared editor (`PhsEditor`), CoreGraphics / Win32 / X11 hosts, software renderer |
| `src/formats/` | CLAP, VST3, AU, LV2 and standalone wrappers |
| `tools/` | Tests, screenshot and font-atlas generators |

## Verification

`make test` checks, among other things:

- **Energy conservation** of the Rhodes model: the discrete power balance holds on every
  sample to ~10⁻¹⁵ of the stored energy, including through hammer contact.
- **The OpenWurli port** against OpenWurli's SPICE-derived acceptance targets: preamp DC
  operating point within 0.1 mV, 15.56 dB gain at 1 kHz, 880.5 Hz pickup corner, field-solved
  pickup tables to 10⁻¹², and the Twin-T vibrato oscillator's rate and LED current.
- **MPE:** per-note bend reads within a fraction of a percent of the target pitch on tines and reeds,
  and one channel's bend never reaches another's.
- **Modulation, macros, tempo sync and oversampling** each have a measured test (LFO depth, morph =
  the other resonator exactly, echo lands on the beat, aliasing drops about 18 dB).
- **The curves you see are the audio you hear:** the EQ and cabinet responses drawn in the editor are
  checked against measured sine sweeps through the real processing; the compressor's slope against
  its ratio.
- **Playing:** a restruck tine keeps ringing, voice steals don't click, half-pedalling sits between
  pedal up and down, sostenuto holds only its notes, master tune / transpose / Scala / MIDI Tuning
  Standard land within a few cents of the target.
- That the CLAP, VST3, AU and LV2 builds load and render, place notes at the exact sample, and
  that a saved state comes back exactly. Pull requests are also checked for unintended sound changes
  (`tools/bench_engine.cpp`).

## Credits

- **electropiano** by Matthew Tyas (mtyas).
- **Rhodes model** after Antoine Falaize & Thomas Hélie, *"Passive simulation of the nonlinear
  port-Hamiltonian modeling of a Rhodes piano"*, J. Sound Vib. 390 (2017), and
  [PyPHS](https://github.com/pyphs/pyphs). No PyPHS code is included; the published equations
  are implemented independently.
- **Wurlitzer 200A model**: [OpenWurli](https://github.com/hal0zer0/openwurli) by hal0zer0 and
  contributors, ported from Rust to C++. Please consider supporting the project.
- **Inter** typeface by The Inter Project Authors (SIL OFL 1.1), used in the Windows / Linux
  editor.

If you use electropiano in research, please cite:

```bibtex
@article{falaize2017passive,
  title   = {Passive simulation of the nonlinear port-Hamiltonian modeling of a Rhodes piano},
  author  = {Falaize, Antoine and H{\'e}lie, Thomas},
  journal = {Journal of Sound and Vibration},
  volume  = {390},
  pages   = {289--309},
  year    = {2017}
}
```

## Licence

electropiano is free software under the **GNU General Public License v3.0 or later** — see
[LICENSE](LICENSE). It is GPL because it incorporates OpenWurli (GPL-3.0).
