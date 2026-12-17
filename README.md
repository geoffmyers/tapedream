<p align="center">
  <img src="docs/icon.svg" width="256" height="256" alt="Tapedream icon">
</p>

# Tapedream

<!-- BADGES:START -->
![Vite 8.4.0](https://img.shields.io/badge/Vite-8.4.0-646cff?style=flat-square&logo=vite)
[![Licence AGPL-3.0-or-later](https://img.shields.io/badge/licence-AGPL--3.0--or--later-blue?style=flat-square)](LICENSE.md)
[![PRs welcome](https://img.shields.io/badge/PRs-welcome-brightgreen?style=flat-square)](CONTRIBUTING.md)
<!-- BADGES:END -->

## Table of Contents

- [Description](#description)
- [Screenshots](#screenshots)
- [Features](#features)
- [Requirements](#requirements)
- [Installation](#installation)
- [Usage](#usage)
- [Install a release](#install-a-release)
- [Architecture](#architecture)
- [Credits](#credits)
- [Contributing](#contributing)
- [License](#license)

## Description

**Play it now: [tapedream.geoffmyers.com](https://tapedream.geoffmyers.com)** (a current desktop browser; click the page to start the audio).

Tapedream is a polyphonic synthesizer with a warm 80s analog voice, played through a worn-out tape. Two macros do most of the work: **Age** (how worn the tape is) and **Dream** (how washed-out the sound gets), over a chorus, tape echo, reverb and tape-damage chain. One dependency-free C++20 engine renders identical audio in the browser (WebAssembly in an AudioWorklet), in the offline test renderer and in a Logic Pro Audio Unit.

## Screenshots

<p align="center">
  <img src="docs/screenshots/tapedream.png" width="100%" alt="The Tapedream browser instrument: a cassette with Age and Dream knobs, the parameter panels and an on-screen keyboard">
</p>

<p align="center"><em>The browser instrument, loaded with the Init preset. The headless browser used for the capture has no Web MIDI, hence the notice; the computer keys and on-screen keyboard play.</em></p>

## Features

- Polyphonic analog-style voice with a single Age macro for tape wear and a Dream macro for wash.
- Chorus, tape echo, reverb and tape damage (wow, flutter, drift, dropouts, high-frequency loss).
- Sample-exact deterministic output: the same notes give the same audio on every host and at any block size.
- Twenty factory presets, jazz test phrases, tape stop, freeze and VHS-style tracking errors.
- Browser instrument with Web MIDI, computer-key and on-screen playing, test phrases and preset load and save.
- Parameter ids are permanent, so presets keep working as the synth grows.

## Requirements

- To play it: a current desktop browser with AudioWorklet and WebAssembly (Web MIDI is optional, Chromium-based browsers).
- To build it: CMake 3.20+ (3.22+ for the Audio Unit), Ninja, a C++20 compiler, Python 3 with PyYAML, Node.js 22 or newer, and Docker (the WebAssembly build runs in the pinned `emscripten/emsdk` image). The Audio Unit also needs an Apple silicon Mac with Xcode.
- Sample rates: 44.1, 48, 88.2 and 96 kHz. A device at another rate gets a 48 kHz browser context; in a plug-in host at another rate the engine runs at the nearest supported one, so the pitch would be off: use one of the four.

## Installation

Prefer a prebuilt, unsigned download? See [Install a release](#install-a-release). To build from source:

```bash
git clone https://github.com/geoffmyers/tapedream.git
cd tapedream
python3 -m pip install pyyaml
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
bash web/build-wasm.sh
cd web
npm ci
npm run build
```

`web/dist/` is then a static site: serve it with any file server (for example `npx vite preview`) from `localhost` or HTTPS, since AudioWorklet and Web MIDI need a secure context.

## Usage

Open the page and press the start overlay (browsers only allow audio after a click). Play with the on-screen keyboard, the computer keys (Z and X change octave) or a MIDI keyboard chosen in the MIDI list. Turn **Age** and **Dream** to taste, pick a preset from the list or load one from a file.

### The two macros

- **Age** (0 to 100 %) is how worn the tape is. At 0 the sound is clean; as it rises, every wear control scales in together on a smooth curve: wow, flutter, drift, high-frequency loss, tape saturation and print-through, dropouts, noise and extra tape generations. Each wear control also keeps its own amount, which Age multiplies.
- **Dream** (centre = neutral) is how washed-out the sound gets. Above the centre the echo, reverb and chorus mixes, decay and feedback grow; below it they dry out. The mod wheel can be sent to Dream, wow, vibrato, cutoff or tremolo.

**Variation** (the dice) reseeds every random process (wow, dropouts, noise, random LFOs). The same Variation and the same notes always give the same audio, at any buffer size; a render from a stop is bit-identical to the one before.

### MIDI map (fixed, no keyswitches)

| Message | Does |
|---|---|
| CC1 (mod wheel) | the destination chosen by Mod Wheel Dest (wow, vibrato, cutoff, tremolo, Dream) |
| CC64 | sustain pedal |
| Channel pressure | cutoff (Aftertouch Cutoff) |
| Pitch bend | pitch, times Bend Range |
| CC80 (64 or more) | Tape Stop, held: the tape slows to a halt, and spins back up on release |
| CC81 (64 or more) | Reverb Freeze, held |
| CC82 | Tracking (0 to 127 maps to -1 to +1, 64 is centre) |
| CC83 / CC84 | Age / Dream |
| CC120 / CC123 | all sound off / all notes off |

### Factory presets

Init plus 20 presets in two groups, by how the preset plays. The group follows the preset's own voice mode: **Monophonic** is Mono and Unison (one note at a time: Unison starts every voice on the newest key), **Polyphonic** is Poly (chords).

- **Polyphonic (15).** **Ambient** Frozen Lake, Morning Haze. **Dub** Dub Stabs. **Keys** Bright Brass, Dusty Felt, Glass Bell, Iron Bell. **Pads** Glass Horizon, Slow Tide, String Machine, Velvet Hour. **Pulses** Heartbeat Pad, Sliding Gate. **Textures** Basement Tape, Wobbly VHS.
- **Monophonic (5).** **Bass** Acid Squelch, Warm Sub. **Leads** Glide Ghost, Sync Sweep. **Pulses** Data Bleeps.

In the browser the menu lists Init first, then a **Polyphonic** and a **Monophonic** group, each by category and name ("Pads · Slow Tide"). In the Audio Unit they are the plug-in's programs, in the same order (Init, Polyphonic, Monophonic) and named "Poly · Slow Tide" and "Mono · Warm Sub", because hosts show one flat list. A preset is plain JSON of values by permanent parameter id, stored at `presets/factory/<polyphonic|monophonic>/<category>/<name>.json`; `tools/check_presets.py` fails a preset that sits in the wrong group folder for its `poly_mode`.

### Test phrases

The **Test phrase** menu loops a short MIDI file through the instrument (the browser app only): Chord pad, Melody, Bass line, Stabs, Age sweep, Tape stop and Messy playing, and a **Jazz** group at 84 BPM, each a whole number of bars so it loops on the bar line (choosing one sets the tempo field to the phrase's own 84 BPM; the field stays editable): ii-V-I major, ii-V-i minor, I-vi-ii-V turnaround, iii-VI-ii-V-I, Jazz blues in F, Fourths cycle, Tritone substitution and Quartal Dorian vamp (`test-midi/` and `test-midi/jazz/`).

### Performance

Eight held voices with every effect at maximum cost under 10 % of one Apple M1 core (gate in CI; `build/tapedream-bench`, see CLAUDE.md), and a stop-to-play restart costs microseconds even at 96 kHz with a 32-sample buffer.

### Using Tapedream in Logic (the Audio Unit)

The Audio Unit is the same instrument as the browser app, with the same screen. Install a prebuilt release ([Install a release](#install-a-release) below), restart Logic Pro and add the software instrument **Tapedream** (Geoff Myers).

- **Same UI.** The editor is the browser app's page in an embedded web view. Resize the window freely; it keeps its proportions. Tempo, MIDI input and playback come from Logic, so the browser's tempo, MIDI and test-phrase controls are not shown.
- **Programs.** The factory presets are the plug-in's programs (Init first, then the Polyphonic group, then the Monophonic group, named "Poly · Name" and "Mono · Name"): pick them in the plug-in header's preset menu or from the in-plug-in list. Choosing one sets every parameter. It releases a Tape Stop or Freeze held with the on-screen buttons or the host parameter; one held by MIDI CC80 or CC81 stays held until the controller drops.
- **State.** The project stores the sound as the same preset JSON the browser saves. A project saved today opens with the same sound after updates, because parameter ids are permanent; unknown or missing entries are tolerated.
- **Automation.** Every engine parameter is a host parameter with its own lane (named by group, for example "Tape Wow"). Enumerations, integers and switches automate as discrete steps.
- **Bounces are repeatable.** The sound does not depend on the buffer size, and a bounce from a stop is bit-identical to the one before. Age, Dream and Tracking can also be driven by MIDI CC83, CC84 and CC82; at every start from a stop the plug-in goes back to the values in the project.
- **No latency.** The tape's own delay is part of the sound, exactly as in the browser.
- **Bypass and tails.** Bypassing the plug-in releases every held note and stays silent; the plug-in reports a 20 second tail.

The fixed MIDI map above applies in Logic too.

**Build it yourself.** On an Apple silicon Mac with Xcode, CMake and Node:

```bash
cd web && npm ci && npm run build:plugin && cd ..
cmake -S plugin -B build/au -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/au
bash plugin/install.sh build/au/Tapedream_artefacts/Release/AU/Tapedream.component
```

`plugin/install.sh` copies the component to `~/Library/Audio/Plug-Ins/Components/`, clears the Audio Unit cache and runs `auval -v aumu Tdrm Gmye`. `tapedream-plugin-render` (built by the same project) renders a MIDI file through the real plug-in code without a host, which is how the plug-in is checked against the native renderer.

### Verifying an install

`plugin/install.sh` runs `auval -v aumu Tdrm Gmye` after copying the component, so a passing install has already been validated by macOS. In Logic Pro, add the software instrument **Tapedream**, load a few programs and play; bounce a region twice (real time, then offline) and the results are identical from a stop.

## Install a release

Tapedream is built from source (see [Installation](#installation)), or you can download a prebuilt release from the [Releases page](https://github.com/geoffmyers/tapedream/releases). Each release has the Audio Unit, the Standalone app, the browser app as a zip, `install.sh` and `SHA256SUMS`. Replace `<version>` below with the version you downloaded.

**These builds are not signed with an Apple Developer ID and not notarised.** macOS puts a quarantine flag on anything downloaded from the internet and refuses to load an unsigned, un-notarised app or plug-in until you say you trust it. Clearing that flag (steps below) is that statement. Only do it for a download you checked against `SHA256SUMS`.

Requires an Apple silicon Mac (arm64 only), macOS 12 or newer, and Logic Pro or another Audio Unit host.

### Check the download

Download the files from the [latest release](https://github.com/geoffmyers/tapedream/releases/latest) into one folder and check each one on its own. For the Audio Unit:

```bash
grep ' Tapedream-<version>-AU-macOS-arm64.tar.gz$' SHA256SUMS | shasum -a 256 -c -
```

Do the same for the other files (swap the file name). Only an `OK` line counts. Anything else (`FAILED`, or a message that the file could not be read) means do not install it. Do not run `shasum -a 256 -c SHA256SUMS` on its own after a partial download: it prints `FAILED open or read` for every file you skipped, and that hides a real failure.

`SHA256SUMS` comes from the same release as the files, so it proves the download is intact, not who made it. Download only from [github.com/geoffmyers/tapedream/releases](https://github.com/geoffmyers/tapedream/releases), or build from source. Clearing the quarantine flag (below) switches off macOS's malware check (XProtect) for that file, which is why you verify it first.

### Audio Unit, easy way

```bash
bash install.sh Tapedream-<version>-AU-macOS-arm64.tar.gz
```

It copies `Tapedream.component` to `~/Library/Audio/Plug-Ins/Components`, clears the quarantine flag, restarts the Audio Unit registrar and runs `auval`. Then restart Logic Pro.

### Audio Unit, manual way

```bash
tar -xzf Tapedream-<version>-AU-macOS-arm64.tar.gz
mkdir -p ~/Library/Audio/Plug-Ins/Components
cp -R Tapedream.component ~/Library/Audio/Plug-Ins/Components/
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/Tapedream.component
killall AudioComponentRegistrar
```

macOS restarts the registrar by itself. If `killall` prints "No matching processes", that is harmless.

Open Logic Pro, choose Logic Pro > Settings > Plug-in Manager, select Tapedream (Geoff Myers) and click Reset & Rescan Selection. If it is not listed, use Full Audio Unit Reset and reopen Logic.

### Standalone app

```bash
tar -xzf Tapedream-<version>-Standalone-macOS-arm64.tar.gz
xattr -dr com.apple.quarantine Tapedream.app
open Tapedream.app
```

Or open it first, let macOS block it, then go to System Settings > Privacy & Security, scroll down and click Open Anyway next to the Tapedream message, and confirm. The Open Anyway button shows for about an hour after the blocked launch. (On recent macOS the old right-click > Open shortcut no longer works.)

### Browser app

Unzip `tapedream-web-<version>.zip` and serve the folder. The audio engine needs a secure context: `localhost` or https.

```bash
unzip tapedream-web-<version>.zip -d tapedream-web
cd tapedream-web
python3 -m http.server 8000
```

Then open http://localhost:8000.

### Uninstall

Delete `~/Library/Audio/Plug-Ins/Components/Tapedream.component` and `Tapedream.app`, then restart Logic.

## Architecture

| Path | Role |
|---|---|
| `core/` | The engine: voices, filters, tape effects, macros. C++20, standard library only |
| `params/` | `params.yaml` (the single source of truth) and the append-only id lock |
| `native/` | Tests, the offline renderer and the native/WASM comparison tool |
| `web/` | The browser app: AudioWorklet host, UI, Vite build, WASM build script |
| `plugin/` | The JUCE Audio Unit and Standalone app, the offline plug-in renderer |
| `tools/` | Parameter codegen, determinism lint, native/WASM parity script, release scripts |

See [ARCHITECTURE.md](ARCHITECTURE.md) for more detail, and [ROADMAP.md](ROADMAP.md) for planned features (next: an arpeggiator).

## Credits

Written by Geoff Myers. The web app is built with [Vite](https://vite.dev/); the tests use [doctest](https://github.com/doctest/doctest) and [nlohmann/json](https://github.com/nlohmann/json), fetched at configure time. The WebAssembly build uses [Emscripten](https://emscripten.org/). Tapedream is not affiliated with any hardware maker, and no product names of other makers are used in its interface.

## Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md)
for setup, checks and how this repository is published.

## License

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU Affero General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option) any
later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See [LICENSE.md](LICENSE.md) for the full text of the GNU
Affero General Public License.

SPDX-License-Identifier: `AGPL-3.0-or-later`
