#!/usr/bin/env bash
# Structural checks on the built bundles, run by CI as the runner user (no AudioComponentRegistrar is needed).
# auval itself runs at install (plugin/install.sh), not in CI: the runner is a non-admin LaunchDaemon user with no
# audio component registrar, so auval cannot see a component installed in its home.
# Usage: check-bundle.sh <Tapedream.component> <Tapedream.app>
set -euo pipefail

COMPONENT="${1:?component path}"
APP="${2:?app path}"
fail() { echo "check-bundle: FAIL: $*" >&2; exit 1; }

plist="$COMPONENT/Contents/Info.plist"
[ -f "$plist" ] || fail "no Info.plist in $COMPONENT"
want() { # key expected
  got="$(plutil -extract "AudioComponents.0.$1" raw -o - "$plist" 2>/dev/null || true)"
  [ "$got" = "$2" ] || fail "AudioComponents.0.$1 is '$got', expected '$2'"
}
want type aumu
want subtype Tdrm
want manufacturer Gmye
want name "Geoff Myers: Tapedream"
factory="$(plutil -extract AudioComponents.0.factoryFunction raw -o - "$plist" 2>/dev/null || true)"
[ -n "$factory" ] || fail "AudioComponents.0.factoryFunction is empty"

for bundle in "$COMPONENT" "$APP"; do
  exe_name="$(plutil -extract CFBundleExecutable raw -o - "$bundle/Contents/Info.plist")"
  exe="$bundle/Contents/MacOS/$exe_name"
  [ -x "$exe" ] || fail "$exe is missing or not executable"
  archs="$(lipo -archs "$exe")"
  [ "$archs" = "arm64" ] || fail "$exe archs are '$archs', expected exactly 'arm64'"
  codesign --verify --deep --strict "$bundle" || fail "codesign verification failed for $bundle"
done
echo "check-bundle: OK (aumu/Tdrm/Gmye, factory $factory, arm64, codesign valid)"
