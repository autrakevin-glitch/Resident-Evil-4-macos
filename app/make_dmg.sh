#!/bin/zsh
# make_dmg.sh [folder]: builds the app that makes the game on the player's own Mac, and its .dmg. By default in _port_build_app/.
# Needs CMake and Apple's Command Line Tools. What goes in is the engine of this repository, compiled, its headers and the licences:
# nothing from a disc, and no code translated from the game.
set -e
VERSION=0.1.0 TEST=1
A=${0:A:h}; R=${A:h}; T=${${1:-$R/_port_build_app}:A}; B=$T/build; N="$T/Hey, Stranger.app"; DMG="$T/Hey-Stranger-$VERSION-test.$TEST.dmg"; mkdir -p "$T"
[[ -e "$N" ]] && mv "$N" "$T/before-$(date +%Y%m%d-%H%M%S).app"
# The paths of this Mac stay out of the programs.
MAP="-ffile-prefix-map=$T=. -ffile-prefix-map=$R=."
cmake -S "$R" -B "$B" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 "-DCMAKE_C_FLAGS=$MAP" "-DCMAKE_CXX_FLAGS=$MAP" "-DCMAKE_OBJC_FLAGS=$MAP" "-DCMAKE_OBJCXX_FLAGS=$MAP" ${=CMAKE_EXTRA} > "$T/cmake.txt"
cmake --build "$B" -j ${JOBS:-4} --target njruntime nj_imgui SDL2-static glad NativeMainCheck > "$T/build.txt"
D=$B/_deps; src() { sed -n "s/^$1_SOURCE_DIR:STATIC=//p" "$B/CMakeCache.txt"; }
C="$N/Contents"; M="$C/Resources/motor"; mkdir -p "$C/MacOS" "$M/lib" "$M/recomp/src" "$M/licencias"
F=(${=MAP} -Wno-deprecated-declarations -O2 -std=gnu++20 -arch arm64 -mmacosx-version-min=13.0)
TOML=$(src tomlplusplus) SDL=$(src SDL2) GLAD=$(src GLAD) Z=$R/runtime/third_party/zstd
clang++ $F -DNDEBUG -I"$R/runtime/include" -I"$TOML/include" "$R"/recomp/src/nj_{main,image,config,emit,gen}.cpp -o "$M/njrecomp"
clang ${=MAP} -O2 -arch arm64 -mmacosx-version-min=13.0 -DZSTD_DISABLE_ASM -I"$Z" -c "$Z/zstddeclib.c" -o "$T/zstd.o"
clang++ $F -fobjc-arc -framework Cocoa -I"$R/runtime/include" -I"$Z" "$A/main.mm" "$R/runtime/src/core/disc_image.cpp" "$T/zstd.o" -o "$C/MacOS/HeyStranger"
cp "$B"/runtime/{libnjruntime,libnj_imgui}.a "$D/sdl2-build/libSDL2.a" "$D/glad-build/libglad.a" "$M/lib/"
cp "$B/runtime/CMakeFiles/NativeMainCheck.dir/src/core/main.cpp.o" "$M/lib/main.o"
strip -S "$M"/lib/*.a "$M/lib/main.o" "$M/njrecomp" "$C/MacOS/HeyStranger" 2>/dev/null
(cd "$R/runtime" && find include src -name "*.h" | cpio -pdm --quiet "$M/runtime"); cp -R "$R/runtime/assets" "$M/assets"; cp "$R/recomp/src/nj_ops.h" "$M/recomp/src/"
{ print -l lib/main.o lib/libnjruntime.a lib/libnj_imgui.a lib/libSDL2.a lib/libglad.a -lm -liconv
  for f in CoreVideo Cocoa IOKit ForceFeedback Carbon CoreAudio AudioToolbox AVFoundation Foundation AppKit UniformTypeIdentifiers; do print -l -- -framework $f; done
  for f in GameController Metal QuartzCore CoreHaptics; do print -l -- -weak_framework $f; done } > "$M/enlazar.txt"
clang -O2 -fobjc-arc -framework Cocoa "$A/icon.m" -o "$T/icon"; "$T/icon" "$T/icon.iconset"; iconutil -c icns "$T/icon.iconset" -o "$M/icono.icns"; cp "$M/icono.icns" "$C/Resources/"
L="$M/licencias"; cp "$R/LICENSE" "$L/Hey-Stranger.txt"; cp "$R/runtime/third_party/imgui/LICENSE.txt" "$L/imgui.txt"; cp "$Z/LICENSE" "$L/zstd.txt"; cp "$GLAD/LICENSE" "$L/glad.txt"
cp "$R/runtime/third_party/gamecontrollerdb/LICENSE" "$L/gamecontrollerdb.txt"; cp "$SDL/LICENSE.txt" "$L/SDL2.txt"; cp "$TOML/LICENSE" "$L/tomlplusplus.txt"
plist() { cat <<Q
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Hey, Stranger</string><key>CFBundleDisplayName</key><string>Hey, Stranger</string>
<key>CFBundleIdentifier</key><string>io.github.autrakevin-glitch.hey-stranger$1</string><key>CFBundleExecutable</key><string>$2</string>
<key>CFBundleIconFile</key><string>icono</string><key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$VERSION</string><key>CFBundleVersion</key><string>$TEST</string>
<key>LSMinimumSystemVersion</key><string>13.0</string><key>LSApplicationCategoryType</key><string>public.app-category.games</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSDocumentsFolderUsageDescription</key><string>Para leer la imagen de tu disco. To read your disc image.</string>
<key>NSDesktopFolderUsageDescription</key><string>Para leer la imagen de tu disco. To read your disc image.</string>
<key>NSDownloadsFolderUsageDescription</key><string>Para leer la imagen de tu disco. To read your disc image.</string>
</dict></plist>
Q
}
plist .maker HeyStranger > "$C/Info.plist"; plist "" juego > "$M/juego.plist"; plutil -lint -s "$C/Info.plist" "$M/juego.plist"
# A game made with another engine is made again: this is how the app knows.
(cd "$M" && find . -type f ! -name version.txt | sort | while read -r f; do shasum "$f"; done | shasum | cut -c1-16) > "$M/version.txt"
if grep -rlaF -e "$HOME" -e "$R" "$N"; then echo "a path of this Mac is inside: not packed"; exit 1; fi
codesign -f -s - "$M/njrecomp"; codesign -f -s - "$N"; codesign --verify --deep --strict "$N"
S=$T/dmg-$(date +%Y%m%d-%H%M%S); mkdir "$S"; cp -Rc "$N" "$S/"; ln -s /Applications "$S/Applications"
hdiutil create -quiet -ov -volname "Hey, Stranger" -srcfolder "$S" -format UDZO "$DMG"
du -h "$DMG"; (cd "$T" && shasum -a 256 "${DMG:t}" | tee "${DMG:t}.sha256")
