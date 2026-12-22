#!/usr/bin/env python3
"""Composite Frame-1 display lists of Dragon City SWF assets into RGBA PNGs + manifest.tsv.

Handles:
- DefineBitsJPEG2 (21), DefineBitsJPEG3 (35), DefineBitsJPEG4 (90),
  DefineBitsLossless (20), DefineBitsLossless2 (36)
- DefineShape / DefineShape2 / DefineShape3 / DefineShape4 bitmap fills & fill matrices
- DefineSprite (39) + PlaceObject2 (26) / PlaceObject3 (70) affine transforms & depth order
- Skips non-visual guide/hit/route clips (terrain, routes, beacon, projectilePoint*, bigTiles, faceArea, hit)
- Covers sprites/, sprites/islands/, sprites/icons/**, sprites/starterPack/, characters/, fx/
- Generates aliases for symbol mismatches (null.swf -> island_9_c) and missing config sprites
  so no building or dragon ever stalls on the hourglass placeholder.
"""
import concurrent.futures
import io
import json
import lzma
import math
import pathlib
import struct
import zlib
from PIL import Image

DC_ROOT = pathlib.Path(__file__).resolve().parent.parent
ASSETS_ROOT = DC_ROOT / "vendor" / "dc-legacy-private-server" / "assets"
CONFIG_PATH = DC_ROOT / "src" / "data" / "get_game_config.json"
OUT_ROOT = DC_ROOT / "build" / "assets_stage" / "swf_bitmaps"

SKIP_CLIP_PREFIXES = (
    "route", "beacon", "projectilePoint", "bigTiles", "faceArea",
)
SKIP_CLIP_NAMES = {
    "terrain", "terrainWater", "routes", "hit", "hitArea", "buildingArea",
    "mask", "shadowMask",
    "hearts",  # shown by the game only while dragons breed
}


def decomp_swf(b: bytes) -> bytes:
    sig = b[:3]
    if sig == b"FWS":
        return b
    if sig == b"CWS":
        return b"FWS" + b[3:8] + zlib.decompress(b[8:])
    if sig == b"ZWS":
        props = b[12:17]
        uncomp_len = struct.unpack_from("<I", b, 4)[0] - 8
        d = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
        return (
            b"FWS"
            + b[3:8]
            + d.decompress(props + struct.pack("<Q", 0xFFFFFFFFFFFFFFFF) + b[17:], max_length=uncomp_len)
        )
    raise ValueError(f"Unknown SWF signature: {sig!r}")


class Bits:
    __slots__ = ("d", "p", "end")

    def __init__(self, data: bytes, pos: int = 0):
        self.d = data
        self.p = pos * 8
        self.end = len(data) * 8

    def u(self, n: int) -> int:
        if n <= 0:
            return 0
        v = 0
        d = self.d
        p = self.p
        if p + n > self.end:
            self.p = self.end
            return 0
        for _ in range(n):
            v = (v << 1) | ((d[p >> 3] >> (7 - (p & 7))) & 1)
            p += 1
        self.p = p
        return v

    def s(self, n: int) -> int:
        v = self.u(n)
        return v - (1 << n) if (n and (v >> (n - 1))) else v

    def fb(self, n: int) -> float:
        return self.s(n) / 65536.0

    def align(self):
        self.p = (self.p + 7) & ~7

    def byte(self) -> int:
        self.align()
        idx = self.p >> 3
        if idx >= len(self.d):
            return 0
        self.p += 8
        return self.d[idx]

    def u16(self) -> int:
        self.align()
        idx = self.p >> 3
        if idx + 2 > len(self.d):
            self.p = self.end
            return 0
        self.p += 16
        return struct.unpack_from("<H", self.d, idx)[0]

    def rect(self):
        n = self.u(5)
        x0, x1, y0, y1 = self.s(n), self.s(n), self.s(n), self.s(n)
        self.align()
        return (x0 / 20.0, y0 / 20.0, x1 / 20.0, y1 / 20.0)

    def matrix(self):
        # Flash matrix: x' = a*x + c*y + tx, y' = b*x + d*y + ty (tx,ty in px)
        a = d = 1.0
        b = c = tx = ty = 0.0
        if self.u(1):
            n = self.u(5)
            a = self.fb(n)
            d = self.fb(n)
        if self.u(1):
            n = self.u(5)
            b = self.fb(n)
            c = self.fb(n)
        n = self.u(5)
        tx = self.s(n) / 20.0
        ty = self.s(n) / 20.0
        self.align()
        return (a, b, c, d, tx, ty)

    def skip_cxform(self, with_alpha: bool):
        has_add = self.u(1)
        has_mul = self.u(1)
        nb = self.u(4)
        ch = 4 if with_alpha else 3
        if has_mul:
            self.p += ch * nb
        if has_add:
            self.p += ch * nb
        self.align()


def mat_mul(m1, m2):
    # Apply m2 then m1: M = M1 * M2
    a1, b1, c1, d1, tx1, ty1 = m1
    a2, b2, c2, d2, tx2, ty2 = m2
    return (
        a1 * a2 + c1 * b2,
        b1 * a2 + d1 * b2,
        a1 * c2 + c1 * d2,
        b1 * c2 + d1 * d2,
        a1 * tx2 + c1 * ty2 + tx1,
        b1 * tx2 + d1 * ty2 + ty1,
    )


def mat_inv(m):
    a, b, c, d, tx, ty = m
    det = a * d - b * c
    if abs(det) < 1e-9:
        return None
    inv_d = 1.0 / det
    ia = d * inv_d
    ib = -b * inv_d
    ic = -c * inv_d
    id_ = a * inv_d
    itx = -(ia * tx + ic * ty)
    ity = -(ib * tx + id_ * ty)
    return (ia, ib, ic, id_, itx, ity)


def mat_pt(m, x, y):
    a, b, c, d, tx, ty = m
    return (a * x + c * y + tx, b * x + d * y + ty)


def parse_tags(raw: bytes, start: int):
    pos = start
    end = len(raw)
    out = []
    while pos + 2 <= end:
        h = struct.unpack_from("<H", raw, pos)[0]
        pos += 2
        tid = h >> 6
        tlen = h & 0x3F
        if tlen == 0x3F:
            if pos + 4 > end:
                break
            tlen = struct.unpack_from("<I", raw, pos)[0]
            pos += 4
        if pos + tlen > end:
            break
        out.append((tid, raw[pos : pos + tlen]))
        pos += tlen
        if tid == 0:
            break
    return out


def strip_swf_jpeg_prefix(data: bytes) -> bytes:
    # SWF JPEG2/3 sometimes begins with stray 0xFF 0xD9 0xFF 0xD8 header
    if len(data) >= 4 and data[:4] == b"\xff\xd9\xff\xd8":
        return data[4:]
    return data


def decode_lossless(body: bytes, has_alpha: bool):
    if len(body) < 8:
        return None
    _cid, fmt, w, h = struct.unpack_from("<HBHH", body, 0)
    if w <= 0 or h <= 0 or w > 4096 or h > 4096:
        return None
    if fmt == 3:
        color_cnt = body[7] + 1
        zdata = zlib.decompress(body[8:])
        psize = color_cnt * (4 if has_alpha else 3)
        pal = zdata[:psize]
        pix = zdata[psize:]
        stride = (w + 3) & ~3
        out = bytearray(w * h * 4)
        for y in range(h):
            row_off = y * stride
            for x in range(w):
                idx = pix[row_off + x] if row_off + x < len(pix) else 0
                poff = idx * (4 if has_alpha else 3)
                o = (y * w + x) * 4
                if has_alpha and poff + 4 <= len(pal):
                    a = pal[poff + 3]
                    r, g, b = pal[poff], pal[poff + 1], pal[poff + 2]
                    if a > 0 and a < 255:
                        r = min(255, r * 255 // a)
                        g = min(255, g * 255 // a)
                        b = min(255, b * 255 // a)
                    out[o : o + 4] = bytes((r, g, b, a))
                elif not has_alpha and poff + 3 <= len(pal):
                    out[o : o + 4] = bytes((pal[poff], pal[poff + 1], pal[poff + 2], 255))
        return Image.frombytes("RGBA", (w, h), bytes(out))
    if fmt == 5:
        zdata = zlib.decompress(body[7:])
        if len(zdata) < w * h * 4:
            return None
        out = bytearray(w * h * 4)
        for i in range(w * h):
            a = zdata[i * 4] if has_alpha else 255
            r, g, b = zdata[i * 4 + 1], zdata[i * 4 + 2], zdata[i * 4 + 3]
            if has_alpha and 0 < a < 255:
                r = min(255, r * 255 // a)
                g = min(255, g * 255 // a)
                b = min(255, b * 255 // a)
            out[i * 4 : i * 4 + 4] = bytes((r, g, b, a))
        return Image.frombytes("RGBA", (w, h), bytes(out))
    return None


def decode_bitmap_tag(tid: int, body: bytes):
    try:
        if tid == 21 and len(body) >= 4:  # DefineBitsJPEG2
            img = Image.open(io.BytesIO(strip_swf_jpeg_prefix(body[2:]))).convert("RGBA")
            return img
        if tid in (35, 90) and len(body) >= 6:  # DefineBitsJPEG3 / JPEG4
            hdr_off = 6 if tid == 35 else 8
            aoff = struct.unpack_from("<I", body, 2)[0]
            if hdr_off + aoff > len(body):
                return None
            jpeg_bytes = strip_swf_jpeg_prefix(body[hdr_off : hdr_off + aoff])
            alpha_z = body[hdr_off + aoff :]
            rgb = Image.open(io.BytesIO(jpeg_bytes)).convert("RGBA")
            if alpha_z:
                try:
                    alpha_raw = zlib.decompress(alpha_z)
                    if len(alpha_raw) == rgb.size[0] * rgb.size[1]:
                        rgb.putalpha(Image.frombytes("L", rgb.size, alpha_raw))
                except Exception:
                    pass
            return rgb
        if tid in (20, 36):
            return decode_lossless(body, tid == 36)
    except Exception:
        return None
    return None


def parse_shape_bitmap_fills(tid: int, body: bytes):
    """Return (cid, bounds, [(bmp_cid, fill_matrix_px), ...])."""
    cid = struct.unpack_from("<H", body, 0)[0]
    bs = Bits(body, 2)
    bounds = bs.rect()
    if tid == 83:
        bs.rect()
        bs.byte()
    cnt = bs.byte()
    if cnt == 0xFF and tid in (22, 32, 83):
        cnt = bs.u16()
    has_rgba = tid in (32, 83)
    bmps = []
    for _ in range(cnt):
        ftype = bs.byte()
        if ftype == 0x00:
            bs.byte(); bs.byte(); bs.byte()
            if has_rgba:
                bs.byte()
        elif ftype in (0x10, 0x12, 0x13):
            bs.matrix()
            gcnt = bs.byte() & 0x0F
            for _ in range(gcnt):
                bs.byte(); bs.byte(); bs.byte(); bs.byte()
                if has_rgba:
                    bs.byte()
            if ftype == 0x13:
                bs.u16()
        elif ftype in (0x40, 0x41, 0x42, 0x43):
            bcid = bs.u16()
            a, b, c, d, tx, ty = bs.matrix()
            # SWF bitmap fill matrices scale in twips (20x), convert to pixel->pixel
            if bcid != 65535:
                bmps.append((bcid, (a / 20.0, b / 20.0, c / 20.0, d / 20.0, tx, ty)))
        else:
            break
    return cid, bounds, bmps


def parse_sprite_frame1_places(body: bytes):
    """Parse Frame 1 display list of a DefineSprite tag (up to first ShowFrame)."""
    if len(body) < 4:
        return []
    stags = parse_tags(body, 4)
    by_depth = {}
    for stid, sbody in stags:
        if stid == 1:  # ShowFrame
            break
        if stid in (5, 28) and len(sbody) >= 2:  # RemoveObject / RemoveObject2
            depth = struct.unpack_from("<H", sbody, 0 if stid == 28 else 2)[0]
            by_depth.pop(depth, None)
        elif stid in (26, 70) and len(sbody) >= 4:  # PlaceObject2 / PlaceObject3
            fl = sbody[0]
            fl2 = sbody[1] if stid == 70 else 0
            off = 1 if stid == 26 else 2
            depth = struct.unpack_from("<H", sbody, off)[0]
            off += 2
            if stid == 70 and (fl2 & 0x08):  # HasClassName
                e = sbody.find(b"\x00", off)
                if e < 0:
                    continue
                off = e + 1
            cid = None
            if fl & 0x02:
                if off + 2 > len(sbody):
                    continue
                cid = struct.unpack_from("<H", sbody, off)[0]
                off += 2
            bs = Bits(sbody, off)
            mtx = bs.matrix() if (fl & 0x04) else (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            if fl & 0x08:
                bs.skip_cxform(True)
            off2 = bs.p >> 3
            if fl & 0x10:  # HasRatio
                off2 += 2
            name = ""
            if fl & 0x20:  # HasName
                e = sbody.find(b"\x00", off2)
                if e >= 0:
                    name = sbody[off2:e].decode("utf-8", "replace")
                    off2 = e + 1
            if fl & 0x40:  # HasClipDepth (mask layer — skip mask itself)
                continue
            if cid is not None:
                by_depth[depth] = (depth, cid, name, mtx)
            elif depth in by_depth:
                od, oc, on, _om = by_depth[depth]
                by_depth[depth] = (od, oc, name or on, mtx)
    return [by_depth[d] for d in sorted(by_depth.keys())]


def should_skip_clip(name: str) -> bool:
    if not name:
        return False
    if name in SKIP_CLIP_NAMES:
        return True
    for pfx in SKIP_CLIP_PREFIXES:
        if name.startswith(pfx):
            return True
    return False


def composite_swf_frame1(raw: bytes, stem: str, flags: int):
    nbits = raw[8] >> 3
    start = 8 + (5 + nbits * 4 + 7) // 8 + 4
    tags = parse_tags(raw, start)

    bitmaps = {}       # cid -> PIL RGBA Image
    shapes = {}        # cid -> (bounds, [(bmp_cid, mat_px), ...])
    sprites = {}       # cid -> [(depth, cid, name, mtx), ...]
    symbols = []       # [(cid, sym_name), ...]
    root_places = {}

    for tid, body in tags:
        if tid in (20, 21, 35, 36, 90) and len(body) >= 4:
            cid = struct.unpack_from("<H", body, 0)[0]
            img = decode_bitmap_tag(tid, body)
            if img is not None:
                bitmaps[cid] = img
        elif tid in (2, 22, 32, 83) and len(body) >= 6:
            try:
                cid, bounds, bmps = parse_shape_bitmap_fills(tid, body)
                shapes[cid] = (bounds, bmps)
            except Exception:
                pass
        elif tid == 39 and len(body) >= 4:
            cid = struct.unpack_from("<H", body, 0)[0]
            sprites[cid] = parse_sprite_frame1_places(body)
        elif tid == 76 and len(body) >= 4:
            cnt = struct.unpack_from("<H", body, 0)[0]
            q = 2
            for _ in range(cnt):
                if q + 2 > len(body):
                    break
                cid = struct.unpack_from("<H", body, q)[0]
                q += 2
                e = body.find(b"\x00", q)
                if e < 0:
                    break
                s = body[q:e].decode("utf-8", "replace")
                if s:
                    symbols.append((cid, s))
                q = e + 1

    # Also capture main timeline frame 1 places in case symbol cid==0
    main_places = parse_sprite_frame1_places(b"\x00\x00\x01\x00" + raw[start:])

    # Find exported root character matching stem (or first exported symbol)
    root_cid = None
    exported_names = []
    for cid, sname in symbols:
        if "." not in sname:
            exported_names.append(sname)
        if sname == stem and cid != 0:
            root_cid = cid
    if root_cid is None:
        for cid, sname in symbols:
            if cid != 0 and "." not in sname:
                root_cid = cid
                break
    if root_cid is None and sprites:
        root_cid = max(sprites.keys())

    # Collect draw ops: (bmp_img, total_matrix_px, shape_bounds_local)
    draws = []

    def walk(cid, cur_mat, depth_guard=0):
        if depth_guard > 16:
            return
        if cid in shapes:
            _bounds, bmps = shapes[cid]
            for bcid, fmat in bmps:
                img = bitmaps.get(bcid)
                if img is not None:
                    draws.append((img, mat_mul(cur_mat, fmat)))
            return
        if cid in sprites:
            for _d, child_cid, cname, cmtx in sprites[cid]:
                if should_skip_clip(cname):
                    continue
                walk(child_cid, mat_mul(cur_mat, cmtx), depth_guard + 1)

    ident = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
    if root_cid is not None:
        walk(root_cid, ident)
    if not draws and main_places:
        for _d, child_cid, cname, cmtx in main_places:
            if should_skip_clip(cname):
                continue
            walk(child_cid, cmtx)

    # Fallback: if display list had no bitmap fills (e.g. only DefineBits in SWF), pick largest bitmap
    if not draws and bitmaps:
        best_cid = max(bitmaps.keys(), key=lambda c: bitmaps[c].size[0] * bitmaps[c].size[1])
        img = bitmaps[best_cid]
        bounds = shapes.get(best_cid + 1, (None, None))[0]
        if bounds is None and flags == 1:
            bounds = shapes.get(2, (None, None))[0]
        if bounds is None:
            bounds = (0.0, 0.0, float(img.size[0]), float(img.size[1]))
        x0, y0, x1, y1 = bounds
        sx = max(0.01, (x1 - x0) / float(img.size[0]))
        sy = max(0.01, (y1 - y0) / float(img.size[1]))
        draws.append((img, (sx, 0.0, 0.0, sy, x0, y0)))

    if not draws:
        return None, None, exported_names

    # Compute tight world-space bounding box of all composited bitmap quads
    min_x = min_y = 1e18
    max_x = max_y = -1e18
    for img, m in draws:
        iw, ih = img.size
        for px, py in ((0.0, 0.0), (float(iw), 0.0), (0.0, float(ih)), (float(iw), float(ih))):
            wx, wy = mat_pt(m, px, py)
            if wx < min_x: min_x = wx
            if wx > max_x: max_x = wx
            if wy < min_y: min_y = wy
            if wy > max_y: max_y = wy

    bw = max(1.0, max_x - min_x)
    bh = max(1.0, max_y - min_y)
    # Clamp crazy outlier bounds
    if bw > 4096.0 or bh > 4096.0:
        return None, None, exported_names

    # Target canvas dimensions:
    # - Islands (1024px) & characters (384px) stay high-detail (only a few loaded at once).
    # - Buildings/obstacles (<=255px) & dragons (<=224px) fit 100% in WebGPU Pool 0 (257x257),
    #   cutting decoded RAM & GPU VRAM 4x while staying crisp under bilinear smoothing.
    max_dim = 1024 if flags == 1 else (384 if flags == 2 else (224 if "_dragon_" in stem else 255))
    scale = 1.0
    if max(bw, bh) > max_dim:
        scale = max_dim / max(bw, bh)
    elif "_dragon_" in stem and max(bw, bh) < 96:
        scale = min(2.0, 144.0 / max(bw, bh))

    cw = max(1, int(math.ceil(bw * scale)))
    ch = max(1, int(math.ceil(bh * scale)))
    canvas = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))

    # World -> Canvas transform: cx = (wx - min_x) * scale, cy = (wy - min_y) * scale
    w2c = (scale, 0.0, 0.0, scale, -min_x * scale, -min_y * scale)

    for img, m in draws:
        total = mat_mul(w2c, m)  # img_px -> canvas_px
        inv = mat_inv(total)
        if inv is None:
            continue
        # PIL AFFINE expects (a, c, tx, b, d, ty) mapping output(canvas) -> input(img)
        ia, ib, ic, id_, itx, ity = inv
        # Compute transformed bbox in canvas space to avoid full-canvas transform cost
        iw, ih = img.size
        xs = []
        ys = []
        for px, py in ((0.0, 0.0), (float(iw), 0.0), (0.0, float(ih)), (float(iw), float(ih))):
            cx, cy = mat_pt(total, px, py)
            xs.append(cx)
            ys.append(cy)
        rx0 = max(0, int(math.floor(min(xs))) - 1)
        ry0 = max(0, int(math.floor(min(ys))) - 1)
        rx1 = min(cw, int(math.ceil(max(xs))) + 1)
        ry1 = min(ch, int(math.ceil(max(ys))) + 1)
        rw = rx1 - rx0
        rh = ry1 - ry0
        if rw <= 0 or rh <= 0:
            continue
        # Shift inverse matrix to operate on cropped canvas origin (rx0, ry0)
        sub_tx = ia * rx0 + ic * ry0 + itx
        sub_ty = ib * rx0 + id_ * ry0 + ity
        warped = img.transform(
            (rw, rh),
            Image.Transform.AFFINE,
            (ia, ic, sub_tx, ib, id_, sub_ty),
            resample=Image.Resampling.BILINEAR,
        )
        canvas.alpha_composite(warped, (rx0, ry0))

    # Trim fully transparent padding while preserving exact SWF anchor coordinates!
    bbox = canvas.getbbox()
    if bbox is None:
        return None, None, exported_names
    tx0, ty0, tx1, ty1 = bbox
    if tx0 > 0 or ty0 > 0 or tx1 < cw or ty1 < ch:
        canvas = canvas.crop(bbox)
        out_bounds = (
            min_x + tx0 / scale,
            min_y + ty0 / scale,
            max(1.0, (tx1 - tx0) / scale),
            max(1.0, (ty1 - ty0) / scale),
        )
    else:
        out_bounds = (min_x, min_y, bw, bh)

    # Guard against SWFs whose Frame-1 display list only draws a tiny shadow/placeholder
    # while the main building art lives in another frame or masked clip (e.g. 0159_habitat_viking,
    # 0164_habitat_aztec, 0034_habitat_electric_a_1, 0104_gold_tree, 0130_dragonarium).
    if flags != 3 and bitmaps:
        a_band = canvas.getdata(3)
        opaque_cnt = sum(1 for v in a_band if v > 128)
        opaque_frac = opaque_cnt / float(max(1, canvas.size[0] * canvas.size[1]))
        if opaque_frac < 0.12 or opaque_cnt < 128:
            best_cid = None
            best_opaque = opaque_cnt
            for bcid, bimg in bitmaps.items():
                ba = bimg.getdata(3)
                bo = sum(1 for v in ba if v > 128)
                if bo > best_opaque:
                    best_opaque = bo
                    best_cid = bcid
            if best_cid is not None:
                bimg = bitmaps[best_cid]
                if "_dragon_" in stem and max(bimg.size) < 72:
                    return None, None, exported_names
                bb = bimg.getbbox()
                sb = shapes.get(best_cid + 1, (None, None))[0]
                if sb is None:
                    sb = (0.0, 0.0, float(bimg.size[0]), float(bimg.size[1]))
                sx0, sy0, sx1, sy1 = sb
                sbw = max(1.0, sx1 - sx0)
                sbh = max(1.0, sy1 - sy0)
                ow, oh = bimg.size
                if bb is not None and (bb[0] > 0 or bb[1] > 0 or bb[2] < ow or bb[3] < oh):
                    sx0 = sx0 + (bb[0] / float(ow)) * sbw
                    sy0 = sy0 + (bb[1] / float(oh)) * sbh
                    sbw = max(1.0, ((bb[2] - bb[0]) / float(ow)) * sbw)
                    sbh = max(1.0, ((bb[3] - bb[1]) / float(oh)) * sbh)
                    bimg = bimg.crop(bb)
                if max(bimg.size) > max_dim:
                    sc2 = max_dim / float(max(bimg.size))
                    bimg = bimg.resize(
                        (max(1, int(bimg.size[0] * sc2)), max(1, int(bimg.size[1] * sc2))),
                        Image.Resampling.LANCZOS,
                    )
                return bimg, (sx0, sy0, sbw, sbh), exported_names
            elif "_dragon_" in stem and opaque_frac < 0.12:
                return None, None, exported_names

    return canvas, out_bounds, exported_names


def thumb_to_rgba(thumb_path: pathlib.Path, max_dim: int):
    img = Image.open(thumb_path).convert("RGBA")
    # Convert near-white opaque JPEG background (common in dragon thumbs) to transparent via border flood
    w, h = img.size
    px = img.load()
    corners = [px[0, 0], px[w - 1, 0], px[0, h - 1], px[w - 1, h - 1]]
    if all(r > 238 and g > 238 and b > 238 for (r, g, b, _a) in corners):
        visited = bytearray(w * h)
        stack = [(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)]
        while stack:
            x, y = stack.pop()
            idx = y * w + x
            if visited[idx]:
                continue
            visited[idx] = 1
            r, g, b, _a = px[x, y]
            if r > 232 and g > 232 and b > 232:
                px[x, y] = (0, 0, 0, 0)
                if x > 0: stack.append((x - 1, y))
                if x + 1 < w: stack.append((x + 1, y))
                if y > 0: stack.append((x, y - 1))
                if y + 1 < h: stack.append((x, y + 1))
        bb = img.getbbox()
        if bb:
            img = img.crop(bb)
    w, h = img.size
    if max(w, h) > max_dim:
        sc = max_dim / float(max(w, h))
        img = img.resize((max(1, int(w * sc)), max(1, int(h * sc))), Image.Resampling.LANCZOS)
    tw, th = img.size
    return img, (-tw * 0.5, -th * 0.85, float(tw), float(th))


def extract_one(args):
    swf_path, flags = args
    stem = swf_path.stem
    out_png = OUT_ROOT / f"{stem}.png"
    rgba = None
    bounds = None
    exported = []

    try:
        raw = decomp_swf(swf_path.read_bytes())
        rgba, bounds, exported = composite_swf_frame1(raw, stem, flags)
    except Exception:
        rgba = None

    if rgba is None:
        thumb = ASSETS_ROOT / "thumbs" / f"{stem}.jpg"
        if thumb.exists():
            try:
                rgba, bounds = thumb_to_rgba(thumb, 256)
            except Exception:
                rgba = None

    if rgba is None:
        # Vector-only SWFs (e.g. terreno.swf, fx/*.swf): emit a tiny transparent anchor so
        # Loader.load + getDefinition() always succeed without stalling the asset queue.
        rgba = Image.new("RGBA", (8, 8), (0, 0, 0, 0))
        bounds = (-4.0, -4.0, 8.0, 8.0)

    rgba.save(out_png, "PNG", optimize=True)
    x0, y0, bw, bh = bounds
    pw, ph = rgba.size
    sz = out_png.stat().st_size
    aliases = [s for s in exported if s != stem and "." not in s]
    return (stem, x0, y0, bw, bh, pw, ph, flags, stem, sz, aliases)


def add_missing_config_aliases(rows_by_name: dict):
    """Ensure every img_name referenced in get_game_config.json has a manifest row."""
    if not CONFIG_PATH.is_file():
        return 0
    txt = CONFIG_PATH.read_text(encoding="utf-8")
    if len(txt) > 65 and txt[64] == ";":
        txt = txt[65:]
    cfg = json.loads(txt)

    added = 0
    for it in cfg.get("items", []):
        raw_nm = str(it.get("img_name") or "")
        nm = raw_nm.strip()
        if not nm:
            continue
        gt = it.get("group_type", "")
        if gt == "DRAGON":
            for stage in (0, 1, 2, 3):
                key = f"{nm}_{stage}"
                if key in rows_by_name:
                    continue
                # Pick nearest available stage of same dragon, or Terra dragon fallback
                fb = None
                for alt_stage in (stage - 1, stage + 1, 1, 0, 2, 3):
                    cand = f"{nm}_{alt_stage}"
                    if cand in rows_by_name:
                        fb = rows_by_name[cand]
                        break
                if fb is None:
                    fb = rows_by_name.get(f"1011_dragon_earth_a_{stage}") or rows_by_name.get("1011_dragon_earth_a_1")
                if fb is not None:
                    rows_by_name[key] = (key, fb[1], fb[2], fb[3], fb[4], fb[5], fb[6], 0, fb[8])
                    added += 1
        else:
            candidates = [nm]
            if raw_nm != nm:
                candidates.append(raw_nm)
            for key in candidates:
                if key in rows_by_name:
                    continue
                fb = None
                if gt == "HABITAT":
                    fb = rows_by_name.get("0024_habitat_plant_1")
                elif gt == "MISTERY_EGG":
                    fb = rows_by_name.get("1011_dragon_earth_a_0")
                elif "island" in nm.lower():
                    fb = rows_by_name.get("0126_treasure_island") or rows_by_name.get("0121_american_island")
                elif "cross" in nm.lower():
                    fb = rows_by_name.get("0151_cross_mlf") or rows_by_name.get("0132_cross_dci")
                else:
                    fb = rows_by_name.get("0021_deus_statue")
                if fb is not None:
                    rows_by_name[key] = (key, fb[1], fb[2], fb[3], fb[4], fb[5], fb[6], 0, fb[8])
                    added += 1
    return added


def main():
    if OUT_ROOT.exists():
        for old in OUT_ROOT.glob("*.png"):
            old.unlink()
    OUT_ROOT.mkdir(parents=True, exist_ok=True)

    tasks = []
    # Islands (flags=1 -> needs bigTiles child)
    for p in sorted((ASSETS_ROOT / "sprites" / "islands").glob("*.swf")):
        tasks.append((p, 1))
    # Characters (flags=2 -> needs faceArea child)
    for p in sorted((ASSETS_ROOT / "characters").glob("*.swf")):
        tasks.append((p, 2))
    # All top-level sprites (buildings, habitats, stones, trees, dragons, obstacles)
    for p in sorted((ASSETS_ROOT / "sprites").glob("*.swf")):
        tasks.append((p, 0))
    # Nested icon / starterPack sprites
    for sub in ("icons", "starterPack"):
        sd = ASSETS_ROOT / "sprites" / sub
        if sd.is_dir():
            for p in sorted(sd.rglob("*.swf")):
                tasks.append((p, 0))
    # Combat FX SWFs (flags=3 -> bare Sprite/MC without building wrapper)
    fx_dir = ASSETS_ROOT / "fx"
    if fx_dir.is_dir():
        for p in sorted(fx_dir.glob("*.swf")):
            tasks.append((p, 3))

    rows_by_name = {}
    total_bytes = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
        for res in ex.map(extract_one, tasks):
            if res is None:
                continue
            stem, x0, y0, bw, bh, pw, ph, flags, png_stem, sz, aliases = res
            total_bytes += sz
            rows_by_name[stem] = (stem, x0, y0, bw, bh, pw, ph, flags, png_stem)
            for al in aliases:
                if al not in rows_by_name:
                    rows_by_name[al] = (al, x0, y0, bw, bh, pw, ph, flags, png_stem)

    added_cfg = add_missing_config_aliases(rows_by_name)

    manifest = OUT_ROOT / "manifest.tsv"
    lines = [
        f"{name}\t{x0:.2f}\t{y0:.2f}\t{bw:.2f}\t{bh:.2f}\t{pw}\t{ph}\t{flags}\t{png_stem}"
        for name, (_n, x0, y0, bw, bh, pw, ph, flags, png_stem) in sorted(rows_by_name.items())
    ]
    manifest.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(
        f"Composited {len(tasks)} SWFs -> {len(lines)} manifest rows "
        f"(+{added_cfg} config aliases), {total_bytes/(1024*1024):.2f} MiB",
        flush=True,
    )


if __name__ == "__main__":
    main()
