#!/usr/bin/env bash
# The CI steps that run inside a node:24 container: codegen --check, libm lint, native build and ctest,
# native/WASM parity (the wasm is built beforehand by web/build-wasm.sh, which needs Docker), then the
# web app's tests and production build. Run from anywhere; exits non-zero on the first failure.
# Usage (what .github/workflows/tapedream-linux.yml does):
#   docker run --rm -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" -v "$PWD:$PWD" -w "$PWD/music/tapedream" node:24-trixie bash tools/ci-container.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# The container runs as root (apt-get); hand everything it created back to the host user on every exit,
# so the runner's next checkout (git clean) and build-wasm.sh, which run as that user, never hit root-owned files.
if [[ -n "${HOST_UID:-}" ]]; then
    trap 'chown -R "$HOST_UID:${HOST_GID:-$HOST_UID}" build web/node_modules web/dist web/public 2>/dev/null || true' EXIT
fi

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends cmake ninja-build g++ git ca-certificates python3 python3-yaml >/dev/null

python3 tools/codegen.py --check
python3 -m unittest
python3 tools/check_no_libm.py core

cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure

bash tools/parity.sh

cd web
npm ci
npm test
npm run build
