#!/usr/bin/env python3
"""Prueba completa con vídeos reales: genera vídeos, los edita a través de la app y comprueba que
el archivo guardado contiene exactamente los fotogramas esperados y el sonido en su sitio.

    blood build -o easycut && python3 tests/real.py [nombre ...]

La variable EASYCUT permite probar otro ejecutable, como el ya empaquetado.

Cada vídeo lleva un tono distinto cada segundo y su imagen cambia en cada fotograma, así que
cualquier desfase o fotograma de más o de menos se nota.
"""
import array, hashlib, json, math, os, random, re, subprocess, sys, tempfile, time, urllib.error, urllib.request
from concurrent.futures import ThreadPoolExecutor

APP = os.environ.get("EASYCUT") or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "easycut")
SECONDS = 20
TONE = lambda second: 400 + 40 * (second % 40)
H264 = ["-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", "yuv420p"]
# nombre: (fps, opciones, archivo)
VIDEOS = {
    "mp4": ("30", H264 + ["-g", "30", "-bf", "3", "-c:a", "aac"], "a.mp4"),
    "ntsc": ("30000/1001", H264 + ["-g", "60", "-bf", "3", "-c:a", "aac"], "it's un vídeo ñ.mp4"),
    "60fps-44k": ("60", H264 + ["-g", "60", "-bf", "2", "-c:a", "aac", "-ar", "44100"], "a.mp4"),
    "vfr": ("30", H264 + ["-vf", "select='not(eq(mod(n,7),3))'", "-fps_mode", "vfr", "-g", "25", "-c:a", "aac"], "a.mp4"),
    "hevc": ("25", ["-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=error:keyint=25:open-gop=0", "-pix_fmt", "yuv420p", "-tag:v", "hvc1", "-c:a", "aac"], "a.mp4"),
    "open-gop": ("30", H264 + ["-x264-params", "open-gop=1:keyint=30:bframes=3:scenecut=0", "-c:a", "aac"], "a.mp4"),
    "hevc-open-gop": ("25", ["-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=error:keyint=25:open-gop=1:bframes=3", "-pix_fmt", "yuv420p", "-tag:v", "hvc1", "-c:a", "aac"], "a.mp4"),
    "mov-pcm": ("25", H264 + ["-g", "25", "-c:a", "pcm_s16le"], "a.mov"),
    "mkv": ("30", H264 + ["-g", "30", "-c:a", "aac"], "a.mkv"),
    "webm": ("30", ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-g", "30", "-c:a", "libopus"], "a.webm"),
    "sin-sonido": ("30", H264 + ["-g", "30", "-an"], "a.mp4"),
    "dos-pistas": ("30", H264 + ["-g", "30", "-map", "0:v", "-map", "1:a", "-map", "1:a", "-c:a", "aac"], "a.mp4"),
}


def sh(*args):
    r = subprocess.run(args, capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode()[-600:])
    return r.stdout


def frames(path):
    """(segundo, huella) de cada fotograma tal y como se ve."""
    out = sh("ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0", "-fps_mode", "passthrough", "-f", "framemd5", "-").decode()
    num, den = map(int, re.search(r"#tb 0: (\d+)/(\d+)", out).groups())
    rows = [l.split(",") for l in out.splitlines() if l and l[0] != "#"]
    first = int(rows[0][2])
    return [((int(r[2]) - first) * num / den, r[5].strip()) for r in rows]


def first_time(path, track):
    """Cuándo empieza de verdad una pista: en MKV el sonido arranca un poco antes que la imagen."""
    return float(sh("ffprobe", "-v", "error", "-select_streams", track, "-read_intervals", "%+#5", "-show_entries", "frame=pts_time", "-of", "csv=p=0", path).decode().split()[0].strip(","))


def tone_at(pcm, second):
    """Frecuencia del tono alrededor de `second` (ventana de 40 ms)."""
    at = int(second * 48000)
    w = pcm[at - 960:at + 960]
    best = lambda f: math.hypot(sum(x * math.cos(2 * math.pi * f * i / 48000) for i, x in enumerate(w)),
                                sum(x * math.sin(2 * math.pi * f * i / 48000) for i, x in enumerate(w)))
    return max(range(SECONDS), key=lambda s: best(TONE(s)))


class App:
    def __init__(self, path):
        self.p = subprocess.Popen([APP, "--sin-navegador", path], stderr=subprocess.PIPE, encoding="utf-8")
        self.url = re.search(r"http\S+/", self.p.stderr.readline()).group()
        self.post("hello")

    def call(self, name, data=None, **headers):
        return urllib.request.urlopen(urllib.request.Request(self.url + name, data, headers), timeout=100).read()

    def post(self, name, body=None):
        try:
            return self.call(name, json.dumps(body or {}).encode())
        except urllib.error.HTTPError as e:
            raise RuntimeError(json.loads(e.read())["message"])


def check(name, pieces, info, source, out, has_sound):
    """Compara `out` con lo que deberían dar esos trozos del original."""
    when = dict(zip(info["at"], info["time"]))
    spans, total = [], 0.0
    for a, b in pieces:
        spans.append((when[a], when[b], total))
        total += when[b] - when[a]
    want = [(t - a + o, h) for a, b, o in spans for t, h in source if a - 1e-3 <= t < b - 1e-3]
    got = frames(out)
    assert len(got) == len(want), f"{len(got)} fotogramas en vez de {len(want)}"
    for i, ((t, h), (u, g)) in enumerate(zip(want, got)):
        assert h == g, f"el fotograma {i} no es el esperado"
        assert abs(t - u) < 0.003, f"el fotograma {i} sale en {u:.3f} en vez de {t:.3f}"
    if has_sound:
        pcm = array.array("h", sh("ffmpeg", "-v", "error", "-i", out, "-map", "0:a:0", "-ac", "1", "-ar", "48000", "-f", "s16le", "-"))
        lead = first_time(out, "v:0") - first_time(out, "a:0")
        for a, b, o in spans:
            # Cada cambio de tono dentro del trozo tiene que oírse en su sitio, ±35 ms.
            for s in range(math.ceil(a + 0.15), math.floor(b - 0.15) + 1):
                if s == 0 or s >= SECONDS:
                    continue
                before, after = tone_at(pcm, s - a + o + lead - 0.035), tone_at(pcm, s - a + o + lead + 0.035)
                assert (before, after) == (s - 1, s), f"sonido desfasado en {s - a + o:.2f} s: {before},{after} y no {s - 1},{s}"


def scenarios(info, rng):
    at, keys = info["at"], [info["at"][k] for k in info["keys"]]
    end = at[-1]
    cuts = [c for c in at if 0 < c < end]
    yield "quitar el principio", [(keys[len(keys) // 4], end)]
    yield "quitar el final", [(0, cuts[len(cuts) * 2 // 3])]
    k = len(keys) // 3
    if len(keys) > 3:
        yield "mover", [(0, keys[k]), (keys[2 * k], keys[2 * k + 1]), (keys[k], keys[2 * k]), (keys[2 * k + 1], end)]
    many, start = [], 0
    while start < end:
        stop = rng.choice([c for c in cuts if c > start][:40] or [end])
        many.append((start, stop))
        start = next((x for x in keys if x > stop), end)
    yield f"{len(many) - 1} cortes seguidos", many
    rng.shuffle(many)
    yield "todo desordenado", many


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
            source = frames(path)
            for title, pieces in scenarios(info, random.Random(7)):
                try:
                    app.post("build", {"pieces": [{"start": a, "end": b} for a, b in pieces]})
                    preview = app.call("video", Range="bytes=0-65535")
                    out = json.loads(app.post("save"))["path"]
                    if not info["light_preview"]:
                        assert open(out, "rb").read(65536) == preview, "lo guardado no es lo previsualizado"
                    check(name, pieces, info, source, out, "-an" not in options)
                    done.append(title)
                except (AssertionError, RuntimeError) as e:
                    raise AssertionError(f"{name} · {title}: {e}")
            assert hashlib.md5(open(path, "rb").read()).digest() == before, "se ha tocado el original"
        finally:
            app.post("bye")
            try:
                app.p.wait(15)
            except subprocess.TimeoutExpired:
                app.p.kill()
                raise AssertionError(f"{name}: la app no se cierra")
        left = [f for f in os.listdir(d) if f.startswith(".")]
        assert not left, f"{name}: quedan temporales {left}"
        return f"{name} ({len(info['keys'])} marcas): {', '.join(done)}"


if __name__ == "__main__":
    names, failed = sys.argv[1:] or list(VIDEOS), 0
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for job in [pool.submit(test, n) for n in names]:
            try:
                print("bien ", job.result())
            except Exception as e:
                failed += 1
                print("MAL  ", e)
    sys.exit(1 if failed else 0)
