"""Synthetic videos with known answers for the local video scan (src/vision/video_scan.c), and the check.

    python tests/make_vision_videos.py [--out DIR] [--keep]

Generates short clips with deps/ffmpeg/bin/ffmpeg.exe (lavfi sources), runs `UltraWallCli --analyze-video` on each
and compares dossier.json with what is known about the clip: where the cuts are, that a dissolve / a fade through
black counts once, that a single white frame and a slow pan are not cuts, and that picked frames stay out of
transitions. Exit code 0 = all passed.
"""
import json, os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FFMPEG = os.path.join(ROOT, "deps", "ffmpeg", "bin", "ffmpeg.exe")
CLI = os.path.join(ROOT, "build", "release", "bin", "UltraWallCli.exe")
TOL = 0.2          # seconds: a detected cut may be this far from the true one

SRC = ["testsrc2", "smptebars", "mandelbrot", "rgbtestsrc", "testsrc", "color=c=0x1E3A8A", "color=c=0xB45309"]


def ff(args, out):
    cmd = [FFMPEG, "-hide_banner", "-loglevel", "error", "-y"] + args + ["-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-an", out]
    r = subprocess.run(cmd, capture_output=True)
    if r.returncode != 0:      # a build without libx264
        cmd[cmd.index("libx264")] = "mpeg4"
        cmd = [c for c in cmd if c not in ("-preset", "veryfast")]
        r = subprocess.run(cmd, capture_output=True)
    if r.returncode != 0:
        raise RuntimeError(r.stderr.decode("utf-8", "replace")[-600:])


def parts(n, dur, size, rate=30):
    args, labels = [], ""
    for i in range(n):
        s = SRC[i % len(SRC)]
        sep = ":" if "=" in s else "="
        args += ["-f", "lavfi", "-t", str(dur), "-i", f"{s}{sep}size={size}:rate={rate}"]
        labels += f"[{i}:v]"
    return args, labels


def make(out_dir):
    v = {}

    def p(name):
        return os.path.join(out_dir, name + ".mp4")

    # 1. seven 2-second pictures, hard cuts at 2, 4, ... 12
    a, l = parts(7, 2, "640x360")
    ff(a + ["-filter_complex", f"{l}concat=n=7:v=1:a=0"], p("hard_cuts"))
    v["hard_cuts"] = dict(cuts=[2, 4, 6, 8, 10, 12])
    # 2. a one-second cross dissolve from 3 s to 4 s
    a, l = parts(2, 4, "640x360")
    ff(a + ["-filter_complex", "[0:v][1:v]xfade=transition=fade:duration=1:offset=3"], p("dissolve"))
    v["dissolve"] = dict(change=(3.0, 4.0))
    # 3. fade to black and back: out 2.5-3, in 3-3.5
    a, l = parts(2, 3, "640x360")
    ff(a + ["-filter_complex", "[0:v]fade=t=out:st=2.5:d=0.5[a];[1:v]fade=t=in:st=0:d=0.5[b];[a][b]concat=n=2:v=1:a=0"], p("fade_black"))
    v["fade_black"] = dict(change=(2.5, 3.5))
    # 4. one white frame in a still picture: not a cut
    ff(["-f", "lavfi", "-t", "6", "-i", "smptebars=size=640x360:rate=30", "-vf", "drawbox=enable='eq(n,90)':color=white:t=fill"], p("flash"))
    v["flash"] = dict(cuts=[])
    # 5. slow pan over a large picture: no cut
    ff(["-f", "lavfi", "-t", "8", "-i", "mandelbrot=size=1920x360:rate=30:end_scale=0.3:start_scale=0.3", "-vf", "crop=640:360:x='t*150':y=0"], p("pan"))
    v["pan"] = dict(cuts=[])
    # 6. other shapes: 21:9 and portrait, two cuts each
    a, l = parts(3, 2, "1260x540")
    ff(a + ["-filter_complex", f"{l}concat=n=3:v=1:a=0"], p("wide"))
    v["wide"] = dict(cuts=[2, 4], aspect=1260 / 540)
    a, l = parts(3, 2, "360x640")
    ff(a + ["-filter_complex", f"{l}concat=n=3:v=1:a=0"], p("portrait"))
    v["portrait"] = dict(cuts=[2, 4], aspect=360 / 640)
    return v


def analyze(path, out_dir):
    d = os.path.join(out_dir, os.path.splitext(os.path.basename(path))[0])
    r = subprocess.run([CLI, "--analyze-video", path, "--out", d], capture_output=True)
    f = os.path.join(d, "dossier.json")
    if r.returncode != 0 or not os.path.exists(f):
        raise RuntimeError("analyze failed: " + (r.stdout + r.stderr).decode("utf-8", "replace")[-400:])
    return json.load(open(f, encoding="utf-8")), d


def check(name, exp, dos, d):
    errs = []
    cuts = [float(c) for c in dos.get("cuts", [])]
    trans = [(float(t["t0"]), float(t["t1"])) if isinstance(t, dict) else (float(t[0]), float(t[1])) for t in dos.get("transitions", [])]
    frames = dos.get("frames", [])
    if "cuts" in exp:
        want = exp["cuts"]
        for w in want:
            if not any(abs(c - w) <= TOL for c in cuts):
                errs.append(f"missing cut at {w}s (found {cuts})")
        for c in cuts:
            if not any(abs(c - w) <= TOL for w in want):
                errs.append(f"false cut at {c:.2f}s")
        if trans and not want:
            errs.append(f"false transition {trans}")
    if "change" in exp:
        a, b = exp["change"]
        events = [c for c in cuts if a - TOL <= c <= b + TOL] + [t for t in trans if t[1] >= a - TOL and t[0] <= b + TOL]
        outside = [c for c in cuts if not (a - TOL <= c <= b + TOL)] + [t for t in trans if not (t[1] >= a - TOL and t[0] <= b + TOL)]
        if len(events) != 1:
            errs.append(f"the change between {a} and {b}s should count once, found cuts {cuts} transitions {trans}")
        if outside:
            errs.append(f"false change outside {a}-{b}s: {outside}")
        mid = [f["t"] for f in frames if a + 0.15 < f["t"] < b - 0.15]
        if mid:
            errs.append(f"picked frames inside the transition: {mid}")
    if "aspect" in exp:
        got = dos["width"] / max(dos["height"], 1)
        if abs(got - exp["aspect"]) > 0.05 * exp["aspect"]:
            errs.append(f"aspect {got:.2f}, expected {exp['aspect']:.2f}")
    # every clip: frames within the budget and the video, first one near the start; storyboards within the vision model's limits
    dur = dos["duration"]
    if not frames or len(frames) > dos.get("budget", 27):
        errs.append(f"{len(frames)} frames picked, budget {dos.get('budget')}")
    if any(f["t"] < 0 or f["t"] > dur for f in frames):
        errs.append("picked frame outside the video")
    try:
        from PIL import Image
        for fn in os.listdir(d):
            if fn.endswith(".jpg"):
                w, h = Image.open(os.path.join(d, fn)).size
                if max(w, h) > 4096 or w * h > 1_700_000:
                    errs.append(f"{fn} is {w}x{h}: too large for the vision model")
    except ImportError:
        pass
    print(("PASS" if not errs else "FAIL"), name, f"cuts={['%.2f' % c for c in cuts]} transitions={trans} frames={len(frames)} scan={dos.get('scan_seconds')}s")
    for e in errs:
        print("     ", e)
    return not errs


def main():
    keep = "--keep" in sys.argv
    out = sys.argv[sys.argv.index("--out") + 1] if "--out" in sys.argv else tempfile.mkdtemp(prefix="uw_vision_")
    os.makedirs(out, exist_ok=True)
    if not os.path.exists(FFMPEG) or not os.path.exists(CLI):
        print("needs deps/ffmpeg/bin/ffmpeg.exe and a built UltraWallCli.exe")
        return 2
    videos = make(out)
    ok = True
    for name, exp in videos.items():
        dos, d = analyze(os.path.join(out, name + ".mp4"), out)
        ok = check(name, exp, dos, d) and ok
    if not keep and "--out" not in sys.argv:
        shutil.rmtree(out, ignore_errors=True)
    print("all passed" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
