#!/bin/sh
# Builds dist/EasyCut-macos-arm64.zip, with Qt, libmpv and ffmpeg inside.
# Needs: brew install cmake ninja pkgconf qt mpv ffmpeg
set -eu
cd "$(dirname "$0")/.."

[ -d build ] || cmake -B build -G Ninja -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build

mkdir -p dist
app="dist/Easy Cut.app"
rm -rf "$app"
cp -R "build/Easy Cut.app" "$app"
bin="$app/Contents/MacOS"
cp "$(command -v ffmpeg)" "$(command -v ffprobe)" "$bin/"
chmod u+w "$bin"/*

macdeployqt "$app" -executable="$bin/ffmpeg" -executable="$bin/ffprobe" -verbose=1

# Everything has to come from the app itself, not from the Homebrew of whoever built it.
if find "$app" -type f \( -perm -100 -o -name '*.dylib' \) -exec otool -L {} + | grep -E '^\s+(/opt/homebrew|/usr/local)'; then
    echo "The app still needs the libraries above." >&2
    exit 1
fi
codesign --force --deep --sign - "$app"
codesign --verify --deep "$app"
ditto -c -k --keepParent "$app" dist/EasyCut-macos-arm64.zip
