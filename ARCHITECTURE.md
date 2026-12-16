# Architecture

## One engine, several hosts

`core/` is a dependency-free C++20 library (`tapedream_core`). It never includes JUCE, Emscripten or JSON headers. Hosts wrap it through the C API in `core/include/tapedream/c_api.h`:

- **Browser:** `web/build-wasm.sh` compiles `core/` to a standalone, glue-free `tapedream.wasm` (fixed 64 MiB memory, no growth). An AudioWorklet (`web/src/worklet.js`) instantiates it and calls `td_*` functions; the main thread talks to the worklet through messages.
- **Native:** the offline renderer and comparison tool in `native/` link the same library and run the tests.
- **Audio Unit:** a JUCE host for Logic Pro is planned and not yet in this repository.

## Parameters

`params/params.yaml` defines every parameter once. `python3 tools/codegen.py` generates `core/generated/params.h`, `web/src/generated/params.js` and `presets/init.json`, and records ids in `params/ids.lock`. Ids are permanent: the file is append-only and codegen fails if an existing entry changes. The C++ and JavaScript copies share the same curve maths.

## Determinism

Output is a pure function of the event stream, so native and WebAssembly renders agree and results never depend on host block size:

- no libm transcendentals in `core/` (`tools/check_no_libm.py` enforces it; `core/dsp/math.h` supplies replacements);
- no fused multiply-add contraction and no fast-math in any build;
- randomness only through the counter-based hash in `core/dsp/rng.h`;
- modulation, smoothing and event application run on a 16-sample grid aligned to the absolute sample counter;
- no allocation, locks or I/O inside `Engine::process`.

`tools/parity.sh` renders every test MIDI file natively (512-frame blocks) and through the WebAssembly module in Node (128-frame blocks), then fails if the peak difference exceeds -80 dBFS or the RMS difference exceeds -100 dBFS.

## Macros

Age and Dream are applied in `core/macros.cpp`: Age scales every wear parameter through a smoothstep curve (Age 0 is clean); Dream scales the wash parameters around a neutral midpoint.

## Browser app

`web/src/main.js` builds the UI from `web/src/layout.json` and the generated parameter table; `browser-host.js` owns the AudioContext and the worklet, `midi.js` and `keyboard.js` turn Web MIDI and computer keys into engine events, and `presets.js` loads, saves and lists presets. Vite builds everything, including `tapedream.wasm` and the presets, into `web/dist/`.
