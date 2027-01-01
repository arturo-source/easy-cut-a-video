<img src="assets/icon.svg" alt="" width="72">

# Easy Cut

Cut a piece out of a finished video, or move it somewhere else, **at any frame and without re-encoding
the rest**. Open the
video, watch it (at ×2 if you like), mark the piece on the sound and save. No clip library, no tracks.

![The window: the video, and below it the sound with a piece selected](docs/screenshot.png)

A desktop app in C++ and Qt. It plays the video with libmpv and cuts it with ffmpeg, both included.

## Install

Download the package for your system from the [latest release](https://github.com/arturo-source/easy-cut-a-video/releases/latest).
There is nothing else to install.

| | |
|---|---|
| Windows | Unpack the `.zip` and open `Easy Cut.exe`. It is not signed: choose "More info" and then "Run anyway" |
| macOS (Apple Silicon) | Unpack the `.zip`. It is not signed: unblock it once with `xattr -dr com.apple.quarantine "Easy Cut.app"` |
| Linux | `chmod +x EasyCut-linux-x86_64.AppImage` and open it. For Debian 12, Ubuntu 22.10 or anything newer |

## Use

Open the video, or drop it on the window.

1. **Drag over the sound** to select what you don't want, or press `I` and `O` while you watch.
   Fine-tune each edge with ◀ ▶: the picture shows the frame that will stay beside the cut.
2. **Remove piece**, or **drag its blue handle** to wherever it should go. Playback starts 2 seconds
   before the change.
   To drop it at an exact frame, go there first and press `M`: what you drag snaps to your marks, to
   earlier cuts and to where the video was. While you drag, the picture shows the frame it will go after.
3. **Save video** creates `final (cut).mp4` beside the original, which is never touched.
   If there is one already, it creates `final (cut 2).mp4`, and so on.

| Key | |
|---|---|
| Space | play / pause |
| `1` `2` | watch at normal / double speed (the saved video doesn't change) |
| `I` `O` | the piece starts / ends here |
| `M` | mark this frame, or remove its mark |
| Delete | remove the piece |
| ← → | one frame (with Shift, one second) |
| Ctrl+Z, Ctrl+Shift+Z | undo, redo |
| Ctrl+S | save |
| Wheel, Ctrl+wheel | go along the sound, zoom it |

On a Mac, Ctrl is ⌘.

## How a cut works

A compressed video only holds a whole picture now and then (a keyframe); the frames in between just say
what changes. After a cut, the picture can't simply resume between two keyframes, so the frames **from
your cut to the next keyframe are encoded again**, at high quality and with the settings of the
original. Everything else is copied bit by bit.

This needs an MP4 or MOV with ordinary H.264 picture (8-bit 4:2:0, progressive), which is what nearly
every export is. With other videos (HEVC, ProRes, VP9, MKV, or 30 seconds without a keyframe) nothing is
encoded: pieces can only end at the ▲ marks that appear under the sound, and to be moved they also have to
start at one. If the marks are far apart, ask for an export with a **keyframe every second or less** and
**closed GOPs**.

## Why it stays in sync

- The preview **is** the final file: every change writes the real result and the player opens that
  same file. Saving only gives it a name.
- Sound comes in packets of about 21 ms that can't be split. Each piece is aligned to the clock of
  the picture, not to the previous piece, so the error is half a packet (~11 ms) at most and never adds up.
- After writing, the file is read back to check that it holds exactly the planned packets at their
  exact times. If not, it is discarded and you are told.

Only the picture and the sound tracks are kept; subtitles and chapters are not.

## Development

In `src`, `source` reads the video and writes results, `media` finds the possible cuts, `plan` decides
what is copied and when it plays, and `mp4` lets copied and encoded frames share a track. `edit` is
what the person does with the pieces, `project` the files that come out of it, and `player`, `timeline`
and `window` the interface.

It needs CMake, Ninja, Qt 6.4, libmpv and ffmpeg 5.1 with libx264, and the usual compiler of each system:
GCC on Linux, Apple Clang on macOS and GCC from [MSYS2](https://www.msys2.org) (UCRT64) on Windows.

```sh
# Debian, Ubuntu
sudo apt install g++ cmake ninja-build qt6-base-dev qt6-xdgdesktopportal-platformtheme libqt6svg6-dev libmpv-dev ffmpeg
# macOS
brew install cmake ninja qtbase qtsvg mpv ffmpeg
# Windows, in the UCRT64 shell
pacman -S zip mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base,qt6-svg,mpv,ffmpeg}
```

```sh
cmake -B build -G Ninja && cmake --build build
build/test_logic          # the rules of cutting
build/test_window         # uses the window as a person would, checking the frame on screen
python3 tests/real.py     # real videos: compares every frame and the sound of the result
packaging/linux.sh        # or macos.sh, windows.sh: the package, in dist
```

Every push to `main` builds and runs these tests on Linux, macOS and Windows. To publish a release:

```sh
git tag v0.2.0
git push origin v0.2.0
```

`icon.ico` and `icon.icns` are `icon.svg` in the formats of Windows and macOS.
