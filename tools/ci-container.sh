#!/usr/bin/env bash
# The CI steps that run inside a node:24 container: codegen --check, libm lint, native build and ctest,
# native/WASM parity (the wasm is built beforehand by web/build-wasm.sh, which needs Docker), then the
# web app's tests and production build. Run from anywhere; exits non-zero on the first failure.
# Usage (what .github/workflows/tapedream-linux.yml does):
#   docker run --rm -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" -v "$PWD:$PWD" -w "$PWD/music/tapedream" node:24-trixie bash tools/ci-container.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# No __pycache__ (the container is root: a root-owned tools/__pycache__ wedges the shared runner's next checkout).
export PYTHONDONTWRITEBYTECODE=1

# The container runs as root (apt-get); hand everything it created back to the host user on every exit, so the runner's
# next checkout (git clean) and build-wasm.sh, which run as that user, never hit root-owned files. The whole workspace
# (the repository root, two levels up), not a list of directories: anything root made anywhere in it is handed back.
if [[ -n "${HOST_UID:-}" ]]; then
    WORKSPACE_ROOT="$(cd ../.. && pwd)"
    trap 'find "$WORKSPACE_ROOT" -xdev -user 0 -print0 2>/dev/null | xargs -0 -r chown -h "$HOST_UID:${HOST_GID:-$HOST_UID}" 2>/dev/null || true' EXIT
fi

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends cmake ninja-build g++ git ca-certificates python3 python3-yaml >/dev/null

python3 tools/codegen.py --check
python3 -m unittest
python3 tools/check_no_libm.py core

cmake -S . -B build -G Ninja
cmake --build build
# The slow label holds the timing guards (bench, 10 minute run): they flake on the loaded shared runner, so they run
# locally (ctest -L slow) and in the Mac mini job of tapedream-au.yml, which builds tapedream_tests for them.
ctest --test-dir build --output-on-failure -LE slow

bash tools/parity.sh

cd web
npm ci
npm test
npm run build
