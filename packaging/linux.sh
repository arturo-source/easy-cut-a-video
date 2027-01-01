#!/bin/sh
# Builds dist/EasyCut-linux-x86_64.AppImage, with Qt, libmpv and ffmpeg inside, on Debian or Ubuntu.
# It runs on systems as new as the one it is built on, so releases use the oldest one that has all
# that is needed: Debian 12.
set -eu
cd "$(dirname "$0")/.."

[ -d build ] || cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build

tools=build/tools
mkdir -p "$tools" dist
for tool in linuxdeploy/linuxdeploy linuxdeploy/linuxdeploy-plugin-qt; do
    file="$tools/${tool#*/}-x86_64.AppImage"
    [ -f "$file" ] || curl -fsSL "https://github.com/$tool/releases/download/continuous/${tool#*/}-x86_64.AppImage" -o "$file"
    chmod +x "$file"
done

rm -rf build/AppDir
DESTDIR="$PWD/build/AppDir" cmake --install build --prefix /usr
# The file chooser of the desktop.
mkdir -p build/AppDir/usr/plugins/platformthemes
cp "$(qmake6 -query QT_INSTALL_PLUGINS)/platformthemes/libqxdgdesktopportal.so" build/AppDir/usr/plugins/platformthemes/
export APPIMAGE_EXTRACT_AND_RUN=1 NO_STRIP=1 QMAKE=qmake6
export LDAI_OUTPUT=dist/EasyCut-linux-x86_64.AppImage LINUXDEPLOY_OUTPUT_VERSION=
"$tools/linuxdeploy-x86_64.AppImage" --appdir build/AppDir --plugin qt \
    --executable "$(command -v ffmpeg)" --executable "$(command -v ffprobe)" \
    --desktop-file build/AppDir/usr/share/applications/easycut.desktop --output appimage
