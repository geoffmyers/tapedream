# Contributing to Tapedream

Thanks for taking an interest. This project is developed inside a private
mono repo and published here, which shapes a couple of the rules below:
please read the last section before opening a PR.

## Getting set up

**Stack:** C++20 (CMake and Ninja), Python 3 with PyYAML, Node.js and Vite, and Docker for the WebAssembly build.

```bash
git clone https://github.com/geoffmyers/tapedream.git
cd tapedream
python3 -m pip install pyyaml
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
bash web/build-wasm.sh
bash tools/parity.sh
```

## Checks

<!-- CHECKS:START -->
Every push and pull request runs these checks in GitHub Actions
([`.github/workflows/checks.yml`](.github/workflows/checks.yml)), and every release has passed them.
To run one yourself, use the same commands from the directory shown.

**codegen, libm lint and unit tests** (Python 3.12, from the repository root):

```bash
python -m venv /tmp/venv
/tmp/venv/bin/pip install -q pyyaml
/tmp/venv/bin/python tools/codegen.py --check
/tmp/venv/bin/python tools/check_no_libm.py core
/tmp/venv/bin/python -m unittest
```

**web app** (Node.js 22, from `web/`):

```bash
npm ci
npm test
npm run build
```

<!-- CHECKS:END -->

The checks above cover the generators, the determinism lint and the web app.
The native build, `ctest` and the native/WASM parity run (`bash tools/parity.sh`)
need a compiler and Docker, so run them yourself before a pull request.

## Before you open a pull request

- Keep the change focused: one concern per PR.
- `params/params.yaml` is append-only. Never reorder, rename or remove a parameter; retire one with `deprecated: true`. After editing it run `python3 tools/codegen.py` and commit the generated files.
- `core/` must stay deterministic: no libm transcendentals (use `core/dsp/math.h`), no randomness outside `core/dsp/rng.h`, no allocation in `Engine::process`, and no `-ffast-math`. A parity failure is a real bug: fix the cause, never loosen the tolerance.
- Do not use other makers' product names in the interface, parameter names or presets.
- Explain **why** in the commit message, not just what.

## Reporting a bug

Open an issue with what you did, what you expected and what happened instead. The browser and its version help most.

## Security

Please do **not** open a public issue for a security problem. Report it
privately through GitHub's *Report a vulnerability* button on the Security tab.

## How this repo is published

This project lives in a private mono repo. Each publish adds **one commit** on
top of the history here, so the history grows with every release, but one
commit here can stand for many upstream changes. As a result, pull requests
are reviewed here and applied upstream, then arrive back in the next published
commit, which credits your authorship in its message. The pull request is
closed with a link to that commit rather than merged, because the next publish
is built from the upstream tree and would undo a change made only here.

## Licence

By contributing you agree that your contribution is licensed under the same
terms as this project: see [LICENSE.md](LICENSE.md).
