#!/bin/bash
set -euo pipefail

CMAKE_VERSION=3.31.6
APP="$HOME/Applications/Undertow Rack.app"

if [ "$(uname)" != "Darwin" ]; then
    echo "This builds the Mac app, so run it on a Mac."
    exit 1
fi
if ! xcode-select -p >/dev/null 2>&1; then
    echo "Apple's command line tools are needed first. Run: xcode-select --install"
    exit 1
fi
if pgrep -x "Undertow Rack" >/dev/null 2>&1; then
    echo "Please quit Undertow Rack first, then run this again."
    exit 1
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cd "$TMP"

echo "Getting CMake and the latest code..."
curl -fsSL "https://github.com/Kitware/CMake/releases/download/v$CMAKE_VERSION/cmake-$CMAKE_VERSION-macos-universal.tar.gz" | tar xz
CMAKE="$TMP/cmake-$CMAKE_VERSION-macos-universal/CMake.app/Contents/bin/cmake"
git clone -q --depth 1 https://github.com/JSZMoney/Undertow.Public.git src

echo "Building. This takes a few minutes..."
if ! { "$CMAKE" -S src/console -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" \
       && "$CMAKE" --build build --parallel "$(sysctl -n hw.ncpu)"; } > build.log 2>&1; then
    grep -E "error:|Error|ld: " build.log | head -20 || true
    tail -5 build.log
    echo "The build failed, so your current Rack is unchanged."
    exit 1
fi

BUILT="build/UndertowRack_artefacts/Release/Undertow Rack.app"
codesign --force --deep --sign - "$BUILT"
mkdir -p "$HOME/Applications"
rm -rf "$APP"
cp -R "$BUILT" "$HOME/Applications/"
echo "Built and installed $(defaults read "$APP/Contents/Info" CFBundleShortVersionString). Opening it now..."
open "$APP"
