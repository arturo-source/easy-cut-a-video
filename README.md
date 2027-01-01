<img src="web/icon.svg" alt="" width="72">

# Easy Cut

Cut a piece out of a finished video, or move it somewhere else, **at any frame and without re-encoding
the rest**. Open the
video, watch it (at ×2 if you like), mark the piece on the sound and save. No clip library, no tracks.

Built with [Blood](https://github.com/anomalyco/blood) and ffmpeg. The window is a page served by the
program itself, on your computer only; nothing leaves it.

## Install

You need [ffmpeg](https://ffmpeg.org) 5.1 or later and a browser that plays H.264, such as Chrome or Edge:

| | |
|---|---|
| Linux (Ubuntu, Debian) | `sudo apt install ffmpeg` |
| macOS | `brew install ffmpeg` |
| Windows | `winget install ffmpeg` |

Download the package for your system from the [latest release](https://github.com/arturo-source/easy-cut-a-video/releases/latest)
and unpack it. Keep the `web` folder beside the program: it is its window.

The program is not signed. On macOS, unblock it with `xattr -dr com.apple.quarantine easycut`; on
Windows, choose "More info" and then "Run anyway".

### Build it yourself

With Clang installed, in the folder of this repository:

```sh
curl -fsSL https://blood-lang.org/install.sh | sh -s -- --version 0.0.30
export PATH="$HOME/.blood/bin:$PATH"
blood build -o easycut
```

## Use

```sh
./easycut               # then choose the video in the window
./easycut final.mp4     # or open it directly
```

1. **Drag over the sound** to mark what you don't want, or press `I` and `O` while you watch.
   Fine-tune each edge with ◀ ▶: the picture shows its exact frame.
2. **Remove piece**, or **Move…** and click where it should go. Playback starts 2 seconds before the change.
3. **Save video** creates `final (cut).mp4` beside the original, which is never touched.

| Key | |
|---|---|
| Space | play / pause |
| `1` `2` | watch at normal / double speed (the saved video doesn't change) |
| `I` `O` | the piece starts / ends here |
| Delete | remove the piece |
| ← → | one frame (with Shift, one second) |
| Ctrl+Z, Ctrl+Shift+Z | undo, redo |
| Ctrl+S | save |
| Ctrl+wheel | zoom the sound |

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
  same file. Saving only gives it a name. (If the browser can't play the format, such as HEVC or
  ProRes, you watch a light copy made from that result.)
- Sound comes in packets of about 21 ms that can't be split. Each piece is aligned to the clock of
  the picture, not to the previous piece, so the error is half a packet (~11 ms) at most and never adds up.
- After writing, the file is read back to check that it holds exactly the planned packets at their
  exact times. If not, it is discarded and you are told.

Only the picture and the sound tracks are kept; subtitles and chapters are not.

## Development

`media.blood` reads the packets and finds the possible cuts, `plan.blood` decides what is copied and
when it plays, `ffmpeg.blood` runs it and checks it, `mp4.blood` lets copied and encoded frames share a
track, `main.blood` is the server and `web/` the interface.

```sh
blood test                # logic
python3 tests/real.py     # real videos: compares every frame and the sound of the result
```

Every push to `main` builds and runs these tests on Linux, macOS and Windows. To publish a release:

```sh
git tag v0.1.0
git push origin v0.1.0
```

`icon.ico` is `web/icon.svg` in the format Windows executables need.
