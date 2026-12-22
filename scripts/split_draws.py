#!/usr/bin/env python3
"""Split huge SWFRecomp draws.c arrays into raw binary blobs for fast clang builds.

- bitmap_data -> build/assets_stage/dc_base_bitmap_data.bin (loaded once at startup;
  keeps 60.7 MiB out of BOTH arm64-v8a and armeabi-v7a .so files!)
- large geometry/transform/gradient/path/text/stroke tables -> .bin embedded via .incbin
  with exact aligned symbols matching draws.h dimensions so sizeof() stays exact!
"""
import re
import struct
import sys
import pathlib

DC_ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC_DIR = DC_ROOT / "build/recomp_c/base/RecompiledTags"
OUT_DIR = DC_ROOT / "build/recomp_c/base_fast"
ASSET_DIR = DC_ROOT / "build/assets_stage"

BINARY_EXT_ARRAYS = {"bitmap_data"}  # loaded from asset file at startup
INCBIN_ARRAYS = {
    "shape_data": ("u32", 4),
    "transform_data": ("f32", 4),
    "gradient_data": ("u8", 4),
    "path_data": ("f32", 4),
    "stroke_centre_data": ("u32", 4),
    "stroke_snap_data": ("u8", 4),
    "text_data": ("u32", 4),
    "text_char_codes": ("u16", 4),
    "uninv_mat_data": ("f32", 4),
    "cxform_data": ("f32", 4),
}

NUM_RE = re.compile(r"[-+]?(?:0[xX][0-9a-fA-F]+|\d+(?:\.\d*)?(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?)")

def parse_number(tok, kind):
    if kind == "u8":
        v = int(tok, 0) & 0xFF
        return bytes((v,))
    if kind == "u16":
        return struct.pack("<H", int(tok, 0) & 0xFFFF)
    if kind == "u32":
        return struct.pack("<I", int(tok, 0) & 0xFFFFFFFF)
    if kind == "f32":
        if tok.startswith(("0x", "0X")):
            return struct.pack("<I", int(tok, 0) & 0xFFFFFFFF)
        return struct.pack("<f", float(tok))
    raise ValueError(kind)

def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    ASSET_DIR.mkdir(parents=True, exist_ok=True)
    src = SRC_DIR / "draws.c"
    meta_c = OUT_DIR / "draws_meta.c"
    asm_lines = [
        '.section .rodata,"a",%progbits',
    ]
    kept_lines = []
    cur_name = None
    cur_kind = None
    cur_buf = None
    cur_file = None
    extracted_counts = {}

    decl_re = re.compile(r"^(?:u32|u8|u16|float|unsigned\s+char)\s+([a-zA-Z0-9_]+)\[([^\]]+)\](?:\[([^\]]+)\])?\s*=\s*$")
    decl_inline_re = re.compile(r"^(?:u32|u8|u16|float|unsigned\s+char)\s+([a-zA-Z0-9_]+)\[([^\]]+)\](?:\[([^\]]+)\])?\s*=\s*\{")

    total_written = 0
    with open(src, "r", encoding="utf-8") as f:
        for line in f:
            if cur_name is None:
                m = decl_re.match(line.rstrip("\r\n")) or decl_inline_re.match(line)
                if m:
                    name = m.group(1)
                    if name in BINARY_EXT_ARRAYS or name in INCBIN_ARRAYS:
                        cur_name = name
                        if name in BINARY_EXT_ARRAYS:
                            cur_kind = "u8"
                            out_bin = ASSET_DIR / "dc_base_bitmap_data.bin"
                        else:
                            cur_kind, align = INCBIN_ARRAYS[name]
                            out_bin = OUT_DIR / f"{name}.bin"
                            asm_lines.append(f".balign {align * 4}")
                            asm_lines.append(f".globl {name}")
                            asm_lines.append(f".type {name}, %object")
                            asm_lines.append(f"{name}:")
                            asm_lines.append(f'    .incbin "{out_bin.name}"')
                        cur_file = open(out_bin, "wb")
                        cur_buf = bytearray()
                        extracted_counts[name] = 0
                        # handle any numbers on same line after '{'
                        brace = line.find("{")
                        if brace >= 0:
                            rest = line[brace + 1:]
                            for tok in NUM_RE.findall(rest):
                                cur_buf += parse_number(tok, cur_kind)
                                extracted_counts[name] += 1
                            if "};" in rest:
                                cur_file.write(cur_buf)
                                total_written += len(cur_buf)
                                cur_file.close()
                                if name in INCBIN_ARRAYS:
                                    asm_lines.append(f".size {name}, . - {name}")
                                print(f"Extracted {name}: {extracted_counts[name]} elems -> {out_bin.name}", flush=True)
                                cur_name = cur_kind = cur_buf = cur_file = None
                        continue
                kept_lines.append(line)
            else:
                if cur_kind == "u8":
                    for tok in NUM_RE.findall(line):
                        cur_buf.append(int(tok, 0) & 0xFF)
                        extracted_counts[cur_name] += 1
                elif cur_kind == "u16":
                    for tok in NUM_RE.findall(line):
                        cur_buf += struct.pack("<H", int(tok, 0) & 0xFFFF)
                        extracted_counts[cur_name] += 1
                elif cur_kind == "u32":
                    for tok in NUM_RE.findall(line):
                        cur_buf += struct.pack("<I", int(tok, 0) & 0xFFFFFFFF)
                        extracted_counts[cur_name] += 1
                elif cur_kind == "f32":
                    for tok in NUM_RE.findall(line):
                        if tok.startswith(("0x", "0X")):
                            cur_buf += struct.pack("<I", int(tok, 0) & 0xFFFFFFFF)
                        else:
                            cur_buf += struct.pack("<f", float(tok))
                        extracted_counts[cur_name] += 1
                if len(cur_buf) >= 1048576:
                    cur_file.write(cur_buf)
                    total_written += len(cur_buf)
                    cur_buf.clear()
                if "};" in line:
                    if cur_buf:
                        cur_file.write(cur_buf)
                        total_written += len(cur_buf)
                        cur_buf.clear()
                    cur_file.close()
                    if cur_name in INCBIN_ARRAYS:
                        asm_lines.append(f".size {cur_name}, . - {cur_name}")
                    print(f"Extracted {cur_name}: {extracted_counts[cur_name]} elems", flush=True)
                    cur_name = cur_kind = cur_buf = cur_file = None

    meta_c.write_text("".join(kept_lines), encoding="utf-8")
    (OUT_DIR / "draws_rodata.S").write_text("\n".join(asm_lines) + "\n", encoding="utf-8")

    # Patch draws.h copy so bitmap_data is a runtime-loaded pointer + length (keeping others exact!)
    hdr = (SRC_DIR / "draws.h").read_text(encoding="utf-8")
    m_bm = re.search(r"extern u8 bitmap_data\[(\d+)\];", hdr)
    bm_len = int(m_bm.group(1))
    assert extracted_counts.get("bitmap_data") == bm_len, f"bitmap_data count mismatch: {extracted_counts.get('bitmap_data')} vs {bm_len}"
    hdr_fast = re.sub(r"extern u8 bitmap_data\[\d+\];", f"/* bitmap_data[{bm_len}] loaded from dc_base_bitmap_data.bin */", hdr)
    (OUT_DIR / "draws.h").write_text(hdr_fast, encoding="utf-8")

    # Verify all extracted sizes match draws.h!
    expected = {
        "shape_data": 655170 * 4,
        "transform_data": 46078 * 16,
        "gradient_data": 139520 * 4,
        "path_data": 134389 * 3,
        "stroke_centre_data": 162798 * 2,
        "stroke_snap_data": 162798,
        "text_data": 38148,
        "text_char_codes": 38148,
        "uninv_mat_data": 26528,
        "cxform_data": 33240,
        "bitmap_data": 63693676,
    }
    for k, exp in expected.items():
        got = extracted_counts.get(k, -1)
        if got != exp:
            print(f"ERROR MISMATCH {k}: got {got}, expected {exp}", file=sys.stderr)
            sys.exit(1)
    print(f"OK! All arrays matched exactly. meta_c={meta_c.stat().st_size/1024:.1f} KB, total_bin={total_written/1048576:.2f} MB")

if __name__ == "__main__":
    main()
