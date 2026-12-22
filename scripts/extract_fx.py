#!/usr/bin/env python3
"""Render the combat effects (assets/fx/*.swf) to per-frame PNGs for clips.tsv.

They are vector animations, which the bitmap compositor in extract_island_pngs.py
cannot draw (it produced empty 8x8 images). FFDec renders them. Called by
extract_clips.py; the rendered frames are kept in build/fx_frames and reused.
"""
import concurrent.futures as cf
import hashlib
import pathlib
import re
import shutil
import subprocess
from PIL import Image

FFDEC = pathlib.Path(r"D:\Programs\FFDec\ffdec-cli.exe")
CACHE = pathlib.Path(__file__).resolve().parent.parent / "build" / "fx_frames"
STEP = 2         # one picture per 2 frames (15 per second)
MAX_SIDE = 192   # px; keeps a whole effect to a few MB


def ffdec(fmt, src, dst):
    if dst.is_dir():
        return
    tmp = dst.with_suffix(".tmp")
    shutil.rmtree(tmp, ignore_errors=True)
    subprocess.run([str(FFDEC), "-format", f"sprite:{fmt}", "-export", "sprite", str(tmp), str(src)],
                   check=True, capture_output=True, timeout=600)
    tmp.rename(dst)


def render_all(paths):
    """Two FFDec processes per format, each over half of the files."""
    jobs = []
    for half in (0, 1):
        src = CACHE / f"in{half}"
        src.mkdir(parents=True, exist_ok=True)
        for p in paths[half::2]:
            if not (src / p.name).is_file():
                shutil.copy2(p, src / p.name)
        jobs += [("png", src, CACHE / f"png{half}"), ("svg", src, CACHE / f"svg{half}")]
    with cf.ThreadPoolExecutor(2) as ex:
        list(ex.map(lambda j: ffdec(*j), jobs))


def frame_files(kind, stem, cid):
    for half in (0, 1):
        base = CACHE / f"{kind}{half}" / f"{stem}.swf"
        for d in (base.iterdir() if base.is_dir() else ()):
            if re.fullmatch(rf"DefineSprite_{cid}(_.*)?", d.name):
                return sorted(d.glob(f"*.{kind}"), key=lambda f: int(f.stem))
    return []


def extract_one(path, out, Swf, frames_of):
    swf = Swf(path)
    cid, _name, m = swf.first_frame(swf.root)[0]
    count = len(list(frames_of(swf.sprites[cid])))
    pngs, svgs = frame_files("png", path.stem, cid), frame_files("svg", path.stem, cid)
    if len(pngs) != count or not svgs:
        raise RuntimeError(f"{path.name}: {len(pngs)} rendered frames, expected {count}")
    head = svgs[0].read_text(encoding="utf-8", errors="replace")[:2000]
    sh = float(re.search(r'\bheight="([\d.]+)px"', head)[1])
    sw = float(re.search(r'\bwidth="([\d.]+)px"', head)[1])
    tx, ty = map(float, re.search(r'matrix\(1\.0, 0\.0, 0\.0, 1\.0, ([-\d.]+), ([-\d.]+)\)', head).groups())
    lines = [f"S\t{path.stem}\t-",
             "N\t0\t-1\t-\t%.5f\t%.5f\t%.5f\t%.5f\t%.2f\t%.2f\t%d" % (*m, count)]
    last = None
    for k in range(0, count, STEP):
        with Image.open(pngs[k]) as raw:
            im = raw.convert("RGBA")
        # The PNG is the SVG's frame rectangle plus an even margin for filters.
        x0, y0 = -tx - (im.width - sw) / 2, -ty - (im.height - sh) / 2
        box = im.getchannel("A").point(lambda a: 255 if a > 3 else 0).getbbox()
        if box is None:
            key, rec = "blank", "-\t0\t0\t1\t1\t1\t1"
        else:
            im = im.crop(box)
            w, h = im.size
            key = (box, hashlib.sha256(im.tobytes()).digest())
            s = min(1.0, MAX_SIDE / max(w, h))
            small = im if s == 1.0 else im.resize(
                (max(1, round(w * s)), max(1, round(h * s))), Image.Resampling.LANCZOS)
            stem = f"{path.stem}__0_{k + 1}"
            if key != last:
                small.save(out / f"{stem}.png", "PNG")
            rec = f"{stem}\t{x0 + box[0]:.2f}\t{y0 + box[1]:.2f}\t{w}\t{h}\t{small.width}\t{small.height}"
        if key != last:
            lines.append(f"P\t0\t{k + 1}\t{rec}")
        last = key
    return lines


def extract_all(fx_dir, out, Swf, frames_of):
    paths = sorted(fx_dir.glob("*.swf"))
    render_all(paths)
    with cf.ThreadPoolExecutor(4) as ex:
        return [l for ls in ex.map(lambda p: extract_one(p, out, Swf, frames_of), paths) for l in ls]
