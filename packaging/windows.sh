#!/bin/sh
# Builds dist/EasyCut-windows-x86_64.zip, with Qt, libmpv and ffmpeg inside, in a MSYS2 UCRT64 shell.
# Needs: pacman -S zip mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,qt6-base,qt6-svg,mpv,ffmpeg}
set -eu
cd "$(dirname "$0")/.."

[ -d build ] || cmake -B build -G Ninja
cmake --build build

app="dist/Easy Cut"
rm -rf "$app"
mkdir -p "$app/platforms" "$app/iconengines" "$app/imageformats"
cp build/easycut.exe "$app/Easy Cut.exe"
cp /ucrt64/bin/ffmpeg.exe /ucrt64/bin/ffprobe.exe "$app/"
plugins=/ucrt64/share/qt6/plugins
cp "$plugins/platforms/qwindows.dll" "$app/platforms/"
cp "$plugins/iconengines/qsvgicon.dll" "$app/iconengines/"
cp "$plugins/imageformats/qsvg.dll" "$app/imageformats/"

# Every library those need that doesn't come with Windows.
find "$app" -name '*.exe' -o -name '*.dll' | while read -r file; do ldd "$file"; done \
    | awk '$3 ~ /^\/ucrt64\// { print $3 }' | sort -u | while read -r library; do cp "$library" "$app/"; done

cd dist
rm -f EasyCut-windows-x86_64.zip
zip -qr EasyCut-windows-x86_64.zip "Easy Cut"
