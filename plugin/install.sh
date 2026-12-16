#!/usr/bin/env bash
# Installs Tapedream.component for the current user (from the CI tarball or an unpacked bundle), clears the Audio Unit
# cache and runs the real validation: auval runs HERE, in your login, not in CI (the CI runner has no registrar).
# Usage: bash install.sh [Tapedream.component.tar.gz | path/to/Tapedream.component]   (default: ./Tapedream.component.tar.gz)
set -euo pipefail

SRC="${1:-./Tapedream.component.tar.gz}"
DEST="$HOME/Library/Audio/Plug-Ins/Components"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [ -f "$SRC" ]; then
  tar -xzf "$SRC" -C "$WORK"
  BUNDLE="$WORK/Tapedream.component"
elif [ -d "$SRC" ]; then
  cp -R "$SRC" "$WORK/Tapedream.component"
  BUNDLE="$WORK/Tapedream.component"
else
  echo "no component or tarball at $SRC" >&2; exit 1
fi
[ -d "$BUNDLE" ] || { echo "the tarball has no Tapedream.component" >&2; exit 1; }

# An unzipped artifact may have lost modes; downloads carry the quarantine flag.
chmod -R u+x "$BUNDLE/Contents/MacOS"
xattr -dr com.apple.quarantine "$BUNDLE" 2>/dev/null || true

mkdir -p "$DEST"
rm -rf "$DEST/Tapedream.component"
cp -R "$BUNDLE" "$DEST/Tapedream.component"

killall -9 AudioComponentRegistrar 2>/dev/null || true
sleep 1
auval -v aumu Tdrm Gmye
echo "Installed to $DEST. Restart Logic (Preferences > Plug-in Manager > Reset & Rescan Selection if it is not listed)."
