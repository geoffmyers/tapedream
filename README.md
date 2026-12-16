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
- [Architecture](#architecture)
- [Credits](#credits)
- [Contributing](#contributing)
- [License](#license)

## Description

Tapedream is a polyphonic synthesizer with a warm 80s analog voice, played through a worn-out tape. Two macros do most of the work: **Age** (how worn the tape is) and **Dream** (how washed-out the sound gets), over a chorus, tape echo, reverb and tape-damage chain. One dependency-free C++20 engine renders identical audio in the browser (WebAssembly in an AudioWorklet), in the offline test renderer and, in progress, in a Logic Pro Audio Unit.

## Screenshots

<p align="center">
  <img src="docs/screenshots/tapedream.png" width="100%" alt="The Tapedream browser instrument: a cassette with Age and Dream knobs, the parameter panels and an on-screen keyboard">
</p>

<p align="center"><em>The browser instrument, loaded with the Init preset. The headless browser used for the capture has no Web MIDI, hence the notice; the computer keys and on-screen keyboard play.</em></p>

## Features

- Polyphonic analog-style voice with a single Age macro for tape wear and a Dream macro for wash.
- Chorus, tape echo, reverb and tape damage (wow, flutter, drift, dropouts, high-frequency loss).
- Sample-exact deterministic output: the same notes give the same audio on every host and at any block size.
- Browser instrument with Web MIDI, computer-key and on-screen playing, test phrases and preset load and save.
- Parameter ids are permanent, so presets keep working as the synth grows.

## Requirements

- To play it: a current desktop browser with AudioWorklet and WebAssembly (Web MIDI is optional, Chromium-based browsers).
- To build it: CMake 3.20+, Ninja, a C++20 compiler, Python 3 with PyYAML, Node.js 22 or newer, and Docker (the WebAssembly build runs in the pinned `emscripten/emsdk` image).

## Installation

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

Fixed MIDI map: CC1 mod wheel, CC64 sustain, channel pressure to cutoff, pitch bend, CC80 Tape Stop (held), CC81 Freeze (held), CC82 Tracking, CC83 Age, CC84 Dream, CC120 and CC123 all notes off.

## Architecture

| Path | Role |
|---|---|
| `core/` | The engine: voices, filters, tape effects, macros. C++20, standard library only |
| `params/` | `params.yaml` (the single source of truth) and the append-only id lock |
| `native/` | Tests, the offline renderer and the native/WASM comparison tool |
| `web/` | The browser app: AudioWorklet host, UI, Vite build, WASM build script |
| `tools/` | Parameter codegen, determinism lint, native/WASM parity script |

See [ARCHITECTURE.md](ARCHITECTURE.md) for more detail.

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
