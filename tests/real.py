#!/usr/bin/env python3
"""End-to-end test with real files: makes videos, edits them through the app and checks that the
saved file holds exactly the expected frames, with the sound in its place.

    blood build -o easycut && python3 tests/real.py [name ...]

Set EASYCUT to test another executable, such as the packaged one.

Every second of each video has its own tone and every frame is different, so any drift and any
missing or extra frame shows.
"""
import array, hashlib, json, math, os, random, re, subprocess, sys, tempfile, time, urllib.error, urllib.request
from concurrent.futures import ThreadPoolExecutor

APP = os.environ.get("EASYCUT") or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "easycut")
SECONDS = 20
# Videos where any frame can be an edge; the others only have some marks.
EXACT = {"mp4", "ntsc", "60fps-44k", "vfr", "mov-pcm", "baseline", "main-long-gop", "open-gop", "no-sound", "two-tracks"}
TONE = lambda second: 400 + 40 * (second % 40)
H264 = ["-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", "yuv420p"]
# name: (fps, options, file)
VIDEOS = {
    "mp4": ("30", H264 + ["-g", "30", "-bf", "3", "-c:a", "aac"], "a.mp4"),
    "ntsc": ("30000/1001", H264 + ["-g", "60", "-bf", "3", "-c:a", "aac"], "it's a vídeo ñ.mp4"),
    "60fps-44k": ("60", H264 + ["-g", "60", "-bf", "2", "-c:a", "aac", "-ar", "44100"], "a.mp4"),
    "vfr": ("30", H264 + ["-vf", "select='not(eq(mod(n,7),3))'", "-fps_mode", "vfr", "-g", "25", "-c:a", "aac"], "a.mp4"),
    "hevc": ("25", ["-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=error:keyint=25:open-gop=0", "-pix_fmt", "yuv420p", "-tag:v", "hvc1", "-c:a", "aac"], "a.mp4"),
    "open-gop": ("30", H264 + ["-x264-params", "open-gop=1:keyint=30:bframes=3:scenecut=0", "-c:a", "aac"], "a.mp4"),
    "hevc-open-gop": ("25", ["-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=error:keyint=25:open-gop=1:bframes=3", "-pix_fmt", "yuv420p", "-tag:v", "hvc1", "-c:a", "aac"], "a.mp4"),
    "mov-pcm": ("25", H264 + ["-g", "25", "-c:a", "pcm_s16le"], "a.mov"),
    "baseline": ("30", H264 + ["-profile:v", "baseline", "-g", "60", "-c:a", "aac"], "a.mp4"),
    "main-long-gop": ("24", H264 + ["-profile:v", "main", "-bf", "1", "-g", "240", "-sc_threshold", "0", "-c:a", "aac"], "a.mov"),
    "sound-first": ("30", H264 + ["-g", "45", "-map", "1:a", "-map", "0:v", "-c:a", "aac"], "a.mp4"),
    "mkv": ("30", H264 + ["-g", "30", "-c:a", "aac"], "a.mkv"),
    "webm": ("30", ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-g", "30", "-c:a", "libopus"], "a.webm"),
    "no-sound": ("30", H264 + ["-g", "30", "-an"], "a.mp4"),
    "two-tracks": ("30", H264 + ["-g", "30", "-map", "0:v", "-map", "1:a", "-map", "1:a", "-c:a", "aac"], "a.mp4"),
}


def sh(*args):
    r = subprocess.run(args, capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode()[-600:])
    return r.stdout


def frames(path):
    """(second, hash) of every frame, in the order shown."""
    out = sh("ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0", "-fps_mode", "passthrough", "-f", "framemd5", "-").decode()
    num, den = map(int, re.search(r"#tb 0: (\d+)/(\d+)", out).groups())
    rows = [l.split(",") for l in out.splitlines() if l and l[0] != "#"]
    first = int(rows[0][2])
    return [((int(r[2]) - first) * num / den, r[5].strip()) for r in rows]


def picture(path, n):
    """Frame `n` as shown, in grey."""
    return sh("ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0", "-fps_mode", "passthrough", "-vf", f"select=eq(n\\,{n}),format=gray", "-frames:v", "1", "-f", "rawvideo", "-")


def resets(path):
    """The seconds of the keyframes. In open GOPs only the first one is a true reset."""
    rows = sh("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts_time,flags", "-of", "csv=p=0", path).decode().split()
    first = min(float(r.split(",")[0]) for r in rows)
    return [float(r.split(",")[0]) - first for r in rows if ",K" in r]


def first_time(path, track):
    """When a track really starts: in MKV the sound begins slightly before the picture."""
    return float(sh("ffprobe", "-v", "error", "-select_streams", track, "-read_intervals", "%+#5", "-show_entries", "frame=pts_time", "-of", "csv=p=0", path).decode().split()[0].strip(","))


def tone_at(pcm, second):
    """Which second's tone is heard around `second` (40 ms window)."""
    at = int(second * 48000)
    w = pcm[at - 960:at + 960]
    best = lambda f: math.hypot(sum(x * math.cos(2 * math.pi * f * i / 48000) for i, x in enumerate(w)),
                                sum(x * math.sin(2 * math.pi * f * i / 48000) for i, x in enumerate(w)))
    return max(range(SECONDS), key=lambda s: best(TONE(s)))


class App:
    def __init__(self, path):
        self.p = subprocess.Popen([APP, "--no-browser", path], stderr=subprocess.PIPE, encoding="utf-8")
        self.url = re.search(r"http\S+/", self.p.stderr.readline()).group()
        self.post("hello")

    def call(self, name, data=None, **headers):
        return urllib.request.urlopen(urllib.request.Request(self.url + name, data, headers), timeout=100).read()

    def post(self, name, body=None):
        try:
            return self.call(name, json.dumps(body or {}).encode())
        except urllib.error.HTTPError as e:
            raise RuntimeError(json.loads(e.read())["message"])


def check(name, pieces, info, source, path, out, has_sound):
    """Compares `out` with what those pieces of the source should give."""
    when = info["time"]
    spans, total = [], 0.0
    for a, b in pieces:
        spans.append((when[a], when[b], total))
        total += when[b] - when[a]
    want, place = [], []
    for a, b, o in spans:
        # Only what comes before the first keyframe, or a few frames at the end, may be encoded again.
        copied = min([k for k in resets(path) if k > a - 1e-3 and (name != "open-gop" or k == 0)] + [b])
        inside = [(n, t, h) for n, (t, h) in enumerate(source) if a - 1e-3 <= t < b - 1e-3]
        for i, (n, t, h) in enumerate(inside):
            want.append((t - a + o, h))
            place.append((n, info["exact"] and (t < copied - 1e-3 or i >= len(inside) - 4)))
    got = frames(out)
    assert len(got) == len(want), f"{len(got)} frames instead of {len(want)}"
    for i, ((t, h), (u, g)) in enumerate(zip(want, got)):
        assert h == g or place[i][1], f"frame {i} is not the expected one"
        assert abs(t - u) < 0.003, f"frame {i} is shown at {u:.3f} instead of {t:.3f}"
    # Encoded frames aren't identical, but they have to be the right ones and look the same.
    encoded = [i for i in range(len(want)) if want[i][1] != got[i][1]]
    for i in random.Random(1).sample(encoded, min(6, len(encoded))):
        shown, n = picture(out, i), place[i][0]
        far = lambda m: sum((x - y) ** 2 for x, y in zip(shown[::5], picture(path, m)[::5])) / len(shown[::5])
        near = far(n)
        assert near < 12, f"frame {i} looks different ({near:.1f})"
        assert near < min(far(m) for m in (n - 1, n + 1) if 0 <= m < len(source)), f"frame {i} is not the expected one"
    if has_sound:
        pcm = array.array("h", sh("ffmpeg", "-v", "error", "-i", out, "-map", "0:a:0", "-ac", "1", "-ar", "48000", "-f", "s16le", "-"))
        lead = first_time(out, "v:0") - first_time(out, "a:0")
        for a, b, o in spans:
            # Every change of tone inside the piece must be heard in its place, ±35 ms.
            for s in range(math.ceil(a + 0.15), math.floor(b - 0.15) + 1):
                if s == 0 or s >= SECONDS:
                    continue
                before, after = tone_at(pcm, s - a + o + lead - 0.035), tone_at(pcm, s - a + o + lead + 0.035)
                assert (before, after) == (s - 1, s), f"sound out of sync at {s - a + o:.2f} s: {before},{after} instead of {s - 1},{s}"


def scenarios(info, rng):
    keys, end = info["keys"], len(info["time"]) - 1
    cuts = list(range(1, end))
    yield "remove the start", [(keys[len(keys) // 4], end)]
    yield "remove the end", [(0, cuts[len(cuts) * 2 // 3])]
    k = len(keys) // 3
    if len(keys) > 3:
        yield "move", [(0, keys[k]), (keys[2 * k], keys[2 * k + 1]), (keys[k], keys[2 * k]), (keys[2 * k + 1], end)]
    many, start = [], 0
    while start < end:
        stop = rng.choice([c for c in cuts if c > start][:60] or [end])
        many.append((start, stop))
        start = next((x for x in keys if x > stop + (rng.randrange(40) if info["exact"] else 0)), end)
    yield f"{len(many) - 1} cuts in a row", many
    rng.shuffle(many)
    yield "shuffled", many


def test(name):
    fps, options, file = VIDEOS[name]
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, file)
        tone = f"aevalsrc='0.5*sin(2*PI*(400+40*mod(floor(t),40))*t)':s=48000:d={SECONDS}"
        sh("ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"testsrc2=s=320x180:r={fps}:d={SECONDS}", "-f", "lavfi", "-i", tone, *options, path)
        before = hashlib.md5(open(path, "rb").read()).digest()
        app, done = App(path), []
        try:
            info = json.loads(app.call("info"))
            assert info["exact"] == (name in EXACT), f"{name}: exact is {info['exact']}"
            source = frames(path)
            for title, pieces in scenarios(info, random.Random(7)):
                try:
                    app.post("build", {"pieces": [{"start": a, "end": b} for a, b in pieces]})
                    preview = app.call("video", Range="bytes=0-65535")
                    out = json.loads(app.post("save"))["path"]
                    if not info["light_preview"]:
                        assert open(out, "rb").read(65536) == preview, "the saved file is not the previewed one"
                    check(name, pieces, info, source, path, out, "-an" not in options)
                    done.append(title)
                except (AssertionError, RuntimeError) as e:
                    raise AssertionError(f"{name} · {title}: {e}")
            assert hashlib.md5(open(path, "rb").read()).digest() == before, "the original was modified"
        finally:
            app.post("bye")
            try:
                app.p.wait(15)
            except subprocess.TimeoutExpired:
                app.p.kill()
                raise AssertionError(f"{name}: the app does not quit")
        left = [f for f in os.listdir(d) if f.startswith(".")]
        assert not left, f"{name}: temporary files left {left}"
        return f"{name} ({len(info['keys'])} marks): {', '.join(done)}"


if __name__ == "__main__":
    names, failed = sys.argv[1:] or list(VIDEOS), 0
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for job in [pool.submit(test, n) for n in names]:
            try:
                print("ok  ", job.result())
            except Exception as e:
                failed += 1
                print("FAIL", e)
    sys.exit(1 if failed else 0)
