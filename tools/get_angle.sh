#!/bin/bash
# Downloads ANGLE (the OpenGL ES to Metal layer by Google) from an official Electron release, for the Metal option.
# Usage: tools/get_angle.sh <folder of the Nightjar executable>
set -e
DEST="${1:?usage: tools/get_angle.sh <folder of the Nightjar executable>}/angle"
V=39.2.0
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
curl -fL --progress-bar -o "$TMP/e.zip" "https://github.com/electron/electron/releases/download/v$V/electron-v$V-darwin-arm64.zip"
unzip -qj "$TMP/e.zip" "*/Libraries/libEGL.dylib" "*/Libraries/libGLESv2.dylib" -d "$TMP"
(cd "$TMP" && shasum -a 256 -c - <<S
373f9445ef1b5ed7ec369a081792413c25edd12624211a11cbd415d4d1dd92c1  libEGL.dylib
f29d7ef8f921fd2c6b79361c27d8f5c302081c017f733e8db3d53fe219e0c557  libGLESv2.dylib
S
)
mkdir -p "$DEST"
cp "$TMP/libEGL.dylib" "$TMP/libGLESv2.dylib" "$DEST/"
echo "ANGLE ready in $DEST"
