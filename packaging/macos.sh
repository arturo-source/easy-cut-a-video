#!/bin/sh
# Builds dist/EasyCut-macos-arm64.zip, with Qt, libmpv and ffmpeg inside.
# Needs: brew install cmake ninja qtbase qtsvg mpv ffmpeg
set -eu
cd "$(dirname "$0")/.."

[ -d build ] || cmake -B build -G Ninja
cmake --build build

mkdir -p dist
app="dist/Easy Cut.app"
rm -rf "$app"
cp -R "build/Easy Cut.app" "$app"
bin="$app/Contents/MacOS"
cp "$(command -v ffmpeg)" "$(command -v ffprobe)" "$bin/"
chmod u+w "$bin"/*

macdeployqt "$app" -executable="$bin/ffmpeg" -executable="$bin/ffprobe" -libpath="$(brew --prefix)/lib" -verbose=1

# Everything has to come from the app itself, not from the Homebrew of whoever built it, and be there.
missing=$(find "$app" -type f \( -perm -100 -o -name '*.dylib' \) | while read -r file; do
    otool -L "$file" | awk 'NR > 1 { print $1 }' | while read -r library; do
        [ "${library##*/}" = "${file##*/}" ] && continue
        case $library in
            (/usr/lib/* | /System/*) ;;
            (@*) inside=$(echo "$library" | sed -E 's,^@[a-z_]+/(\.\./)*(Frameworks/)?,,')
                [ -e "$app/Contents/Frameworks/$inside" ] || echo "$library, for $file" ;;
            (*) echo "$library, for $file" ;;
        esac
    done
done)
if [ -n "$missing" ]; then
    echo "The app needs libraries that are not in it:" >&2
    echo "$missing" >&2
    exit 1
fi
codesign --force --deep --sign - "$app"
codesign --verify --deep "$app"
ditto -c -k --keepParent "$app" dist/EasyCut-macos-arm64.zip
