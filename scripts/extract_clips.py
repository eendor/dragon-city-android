#!/usr/bin/env python3
"""Extract the real child-clip tree of every Dragon City sprite SWF -> clips.tsv + PNGs.

The game scripts reach into loaded sprites by name (bmd.hit, routes/route1/beacon,
plants, bigTiles/t52, ...). This records what the original SWFs actually contain, so
the runtime (src/recomp/dc_clips.c + avm2_display.c) never has to guess the hierarchy.

clips.tsv, tab separated, one record per line:
  S sprite art                         art = node index holding the main bitmap, R = root, - = none
  N idx parent name a b c d tx ty frames     parent -1 = the sprite itself, name - = unnamed
  M idx x,y x,y ...                    position of node idx per frame of its PARENT
  F idx rrggbb alpha x,y x,y ...       filled polygon drawn into node idx
  P idx frame stem x y w h pw ph       bitmap in node idx from that frame until the next P;
                                       frame 0 = every frame, stem - = nothing shown
"""
import concurrent.futures as cf
import pathlib
import re
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import extract_fx
import extract_island_pngs as X
from PIL import Image

OUT = X.DC_ROOT / "build" / "assets_stage" / "swf_clips"
WANTED = re.compile(
    r"^(route[A-Za-z]*\d*|routes|beacon\d*|projectilePoint\d+|terrain[A-Za-z]*|plants|hearts|"
    r"elements|element\d+|holder|hit|bigTiles|t\d+|faceArea|island|dragon)$")
FILLED = re.compile(r"^(hit|faceArea|t\d+)$")
PICTURES = re.compile(r"^(terrain[A-Za-z]*|plants|hearts)$")
IDENT = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)


def frames_of(body):
    """Yield the display list [(cid, name, matrix)] at each frame of a DefineSprite."""
    depth = {}
    for t, b in X.parse_tags(body, 4):
        if t == 1:
            yield [depth[d] for d in sorted(depth)]
        elif t in (5, 28):
            depth.pop(struct.unpack_from("<H", b, 0 if t == 28 else 2)[0], None)
        elif t in (26, 70):
            fl, fl2 = b[0], (b[1] if t == 70 else 0)
            off = 1 if t == 26 else 2
            d = struct.unpack_from("<H", b, off)[0]
            off += 2
            if fl2 & 0x08:
                off = b.index(b"\0", off) + 1
            old = depth.get(d) if fl & 1 else None
            cid, name, mtx = old if old else (None, "", IDENT)
            if fl & 2:
                cid = struct.unpack_from("<H", b, off)[0]
                off += 2
            bits = X.Bits(b, off)
            if fl & 4:
                mtx = bits.matrix()
            if fl & 8:
                bits.skip_cxform(True)
            off = bits.p >> 3
            if fl & 0x10:
                off += 2
            if fl & 0x20:
                name = b[off:b.index(b"\0", off)].decode("utf-8", "replace")
            if cid is not None and not fl & 0x40:
                depth[d] = (cid, name, mtx)


def shape_polygons(tid, body):
    """Solid-filled contours [(rgb, alpha, [(x, y)...])] of a DefineShape1-3, in px."""
    if tid == 83:
        return []
    bs = X.Bits(body, 2)
    bs.rect()

    def styles():
        fills = [None]
        n = bs.byte()
        if n == 255 and tid != 2:
            n = bs.u16()
        for _ in range(n):
            kind = bs.byte()
            if kind == 0:
                rgb = (bs.byte() << 16) | (bs.byte() << 8) | bs.byte()
                fills.append((rgb, bs.byte() if tid == 32 else 255))
            elif kind in (0x40, 0x41, 0x42, 0x43):
                bs.u16()
                bs.matrix()
                fills.append(None)
            else:
                raise ValueError("gradient fill")
        n = bs.byte()
        if n == 255:
            n = bs.u16()
        for _ in range(n):
            bs.u16()
            for _ in range(4 if tid == 32 else 3):
                bs.byte()
        return fills, bs.u(4), bs.u(4)

    fills, nf, nl = styles()
    x = y = f0 = f1 = 0
    out, cur = [], []

    def flush():
        style = fills[f1] or fills[f0]
        if style and len(cur) >= 3:
            out.append((style[0], style[1], [(px / 20.0, py / 20.0) for px, py in cur]))

    while bs.p < bs.end:
        if bs.u(1):
            straight, n = bs.u(1), 0
            n = bs.u(4) + 2
            if straight:
                if bs.u(1):
                    x += bs.s(n)
                    y += bs.s(n)
                elif bs.u(1):
                    y += bs.s(n)
                else:
                    x += bs.s(n)
            else:
                x0, y0 = x, y
                cx, cy = x + bs.s(n), y + bs.s(n)
                x, y = cx + bs.s(n), cy + bs.s(n)
                for t in (0.25, 0.5, 0.75):
                    u = 1 - t
                    cur.append((u * u * x0 + 2 * u * t * cx + t * t * x,
                                u * u * y0 + 2 * u * t * cy + t * t * y))
            cur.append((x, y))
        else:
            fl = bs.u(5)
            if fl == 0:
                break
            flush()
            cur = []
            if fl & 1:
                n = bs.u(5)
                x, y = bs.s(n), bs.s(n)
            if fl & 2:
                f0 = bs.u(nf)
            if fl & 4:
                f1 = bs.u(nf)
            if fl & 8:
                bs.u(nl)
            if fl & 16:
                bs.align()
                fills, nf, nl = styles()
            cur = [(x, y)]
    flush()
    return out


class Swf:
    def __init__(self, path):
        raw = X.decomp_swf(path.read_bytes())
        self.stem = path.stem
        self.bitmaps, self.shapes, self.sprites, self.shape_tags = {}, {}, {}, {}
        self.root = None
        first = None
        for t, b in X.parse_tags(raw, 8 + (5 + (raw[8] >> 3) * 4 + 7) // 8 + 4):
            if t in (20, 21, 35, 36, 90):
                self.bitmaps[struct.unpack_from("<H", b)[0]] = (t, b)
            elif t in (2, 22, 32, 83):
                cid = struct.unpack_from("<H", b)[0]
                self.shape_tags[cid] = (t, b)
                try:
                    self.shapes[cid] = X.parse_shape_bitmap_fills(t, b)[2]
                except Exception:
                    self.shapes[cid] = []
            elif t == 39:
                self.sprites[struct.unpack_from("<H", b)[0]] = b
            elif t == 76:
                q = 2
                for _ in range(struct.unpack_from("<H", b)[0]):
                    cid = struct.unpack_from("<H", b, q)[0]
                    e = b.index(b"\0", q + 2)
                    name = b[q + 2:e].decode("utf-8", "replace")
                    q = e + 1
                    if cid and name == self.stem:
                        self.root = cid
                    if cid and first is None and "." not in name:
                        first = cid
        self.root = self.root or first

    def first_frame(self, cid):
        return next(frames_of(self.sprites[cid]), []) if cid in self.sprites else []

    def draws(self, cid, mtx=IDENT, guard=0):
        if guard > 16:
            return []
        if cid in self.shapes:
            res = []
            for bid, fm in self.shapes[cid]:
                tag = self.bitmaps.get(bid)
                if isinstance(tag, tuple):
                    tag = self.bitmaps[bid] = X.decode_bitmap_tag(*tag)
                if tag is not None:
                    res.append((tag, X.mat_mul(mtx, fm)))
            return res
        return [d for c, _n, m in self.first_frame(cid)
                for d in self.draws(c, X.mat_mul(mtx, m), guard + 1)]

    def polygons(self, cid, mtx=IDENT, guard=0):
        if guard > 8:
            return []
        if cid in self.shape_tags:
            try:
                polys = shape_polygons(*self.shape_tags[cid])
            except (ValueError, IndexError):
                polys = []
            return [(rgb, a, [X.mat_pt(mtx, *p) for p in pts]) for rgb, a, pts in polys]
        return [p for c, n, m in self.first_frame(cid) if not n
                for p in self.polygons(c, X.mat_mul(mtx, m), guard + 1)]


def render(draws):
    """Composite (image, matrix) quads -> (cropped RGBA image, x, y) at 1:1 px."""
    pts = [X.mat_pt(m, px, py) for im, m in draws
           for px in (0, im.width) for py in (0, im.height)]
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    w = int(max(p[0] for p in pts) - x0) + 1
    h = int(max(p[1] for p in pts) - y0) + 1
    if w > 2048 or h > 2048:
        return None
    canvas = Image.new("RGBA", (w, h))
    for im, m in draws:
        inv = X.mat_inv(X.mat_mul((1.0, 0.0, 0.0, 1.0, -x0, -y0), m))
        if inv:
            a, b, c, d, tx, ty = inv
            canvas.alpha_composite(im.transform(
                (w, h), Image.Transform.AFFINE, (a, c, tx, b, d, ty), Image.Resampling.BILINEAR))
    box = canvas.getbbox()
    return (canvas.crop(box), x0 + box[0], y0 + box[1]) if box else None


def extract(path):
    swf = Swf(path)
    if swf.root not in swf.sprites:
        return path.stem, []
    nodes, extra = [], []

    def relevant(cid, guard=0):
        return guard < 6 and any(WANTED.match(n) or (not n and relevant(c, guard + 1))
                                 for c, n, _m in swf.first_frame(cid))

    def picture(idx, frame, draws):
        res = render(draws) if draws else None
        if res is None:
            if frame:
                extra.append(f"P\t{idx}\t{frame}\t-\t0\t0\t1\t1\t1\t1")
            return
        im, x, y = res
        stem = f"{path.stem}__{idx}_{frame}"
        w, h = im.size
        if max(w, h) > 255:     # keep inside the renderer's 256px bitmap pool
            s = 255.0 / max(w, h)
            im = im.resize((max(1, int(w * s)), max(1, int(h * s))), Image.Resampling.LANCZOS)
        im.save(OUT / f"{stem}.png", "PNG")
        extra.append(f"P\t{idx}\t{frame}\t{stem}\t{x:.2f}\t{y:.2f}\t{w}\t{h}\t{im.width}\t{im.height}")

    def visit(cid, parent, bake, guard):
        if guard > 7:
            return
        frames = list(frames_of(swf.sprites[cid]))
        seen = set()
        for ch, name, m in (frames[0] if frames else []):
            named = bool(WANTED.match(name))
            if ch not in swf.sprites or not (named or (not name and relevant(ch))):
                continue
            idx = len(nodes)
            m = X.mat_mul(bake, m)
            # The main bitmap is composited in sprite space, so the unnamed wrapper
            # that will hold it must be identity: push its matrix into its children.
            wrapper = parent == -1 and not named
            own = IDENT if wrapper else m
            kids = list(frames_of(swf.sprites[ch]))
            nodes.append((parent, name if named else "-", own, max(1, len(kids))))
            if name.startswith("beacon") and name not in seen and len(frames) > 1:
                pos, last = [], (m[4], m[5])
                for fr in frames:
                    hit = next((q for _c, n, q in fr if n == name), None)
                    last = (hit[4], hit[5]) if hit else last
                    pos.append(f"{last[0]:.1f},{last[1]:.1f}")
                extra.append(f"M\t{idx}\t" + "\t".join(pos))
            seen.add(name)
            if FILLED.match(name):
                for rgb, alpha, pts in swf.polygons(ch):
                    extra.append(f"F\t{idx}\t{rgb:06x}\t{alpha}\t"
                                 + "\t".join(f"{x:.2f},{y:.2f}" for x, y in pts))
            elif PICTURES.match(name):
                if name == "plants":
                    for k, fr in enumerate(kids, 1):
                        picture(idx, k, [d for c, _n, q in fr for d in swf.draws(c, q)])
                else:
                    picture(idx, 0, swf.draws(ch))
            visit(ch, idx, m if wrapper else IDENT, guard + 1)

    visit(swf.root, -1, IDENT, 0)
    if not nodes:
        return path.stem, []
    has_art = bool(swf.bitmaps)
    wrap = next((i for i, n in enumerate(nodes) if n[0] == -1 and n[1] == "-"), None)
    art = "-" if not has_art else ("R" if wrap is None else str(wrap))
    lines = [f"S\t{path.stem}\t{art}"]
    lines += ["N\t%d\t%d\t%s\t%.5f\t%.5f\t%.5f\t%.5f\t%.2f\t%.2f\t%d" % (i, p, n, *m, f)
              for i, (p, n, m, f) in enumerate(nodes)]
    return path.stem, lines + extra


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    root = X.ASSETS_ROOT
    paths = [p for p in sorted((root / "sprites").glob("*.swf")) if "_dragon_" not in p.name]
    paths += sorted((root / "sprites" / "islands").glob("*.swf"))
    paths += sorted((root / "characters").glob("*.swf"))
    out, count = [], 0
    with cf.ProcessPoolExecutor(6) as ex:
        for _stem, lines in ex.map(extract, paths, chunksize=8):
            out += lines
            count += bool(lines)
    fx = extract_fx.extract_all(X.ASSETS_ROOT / "fx", OUT, Swf, frames_of)
    count += sum(l.startswith("S") for l in fx)
    out += fx
    (OUT / "clips.tsv").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(paths)} SWFs -> {count} clip trees, {len(out)} records")


if __name__ == "__main__":
    main()
