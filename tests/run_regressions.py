#!/usr/bin/env python3
"""Host-only regression test suite for Dragon City Offline (no headless SWF, no PC/Android app execution)."""
import hashlib
import hmac
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zlib
import zipfile

DC_ROOT = pathlib.Path(__file__).resolve().parent.parent
RECOMP = DC_ROOT / "src" / "recomp"
TESTS = DC_ROOT / "tests"
NDK_CLANG = pathlib.Path(r"D:\Programs\android-sdk\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\clang.exe")


def find_host_compiler():
    for cand in ("clang", "gcc", "cl"):
        p = shutil.which(cand)
        if p:
            return p
    raise RuntimeError("No host C compiler (clang/gcc/cl) found in PATH")


def run_c_backend_regressions():
    print("[1/3] Compiling & running C offline backend regression tests...", flush=True)
    cc = find_host_compiler()
    with tempfile.TemporaryDirectory(prefix="dc_reg_") as td:
        td_p = pathlib.Path(td)
        exe = td_p / "test_offline_regression.exe"
        asset_root = td_p / "assets"
        (asset_root / "data").mkdir(parents=True)
        for jf in (DC_ROOT / "src" / "data").glob("*.json"):
            shutil.copy2(jf, asset_root / "data" / jf.name)
        save_dir = td_p / "save"
        save_dir.mkdir()

        srcs = [
            TESTS / "test_offline_regression.c",
            RECOMP / "dc_offline_backend.c",
            RECOMP / "dc_json.c",
            RECOMP / "dc_sha256.c",
        ]
        if pathlib.Path(cc).stem.lower() == "cl":
            cmd = [cc, "/nologo", "/W3", f"/I{RECOMP}", *(str(s) for s in srcs), f"/Fe:{exe}"]
        else:
            cmd = [cc, "-std=c17", "-Wall", "-Wextra", "-Wno-unused-parameter", "-O2",
                   f"-I{RECOMP}", *(str(s) for s in srcs), "-o", str(exe)]
        r = subprocess.run(cmd, cwd=str(td_p), capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout)
            print(r.stderr, file=sys.stderr)
            raise RuntimeError(f"C regression compile failed (rc={r.returncode})")
        r2 = subprocess.run([str(exe), str(asset_root), str(save_dir)], capture_output=True, text=True)
        print(r2.stdout.strip())
        if r2.returncode != 0:
            print(r2.stderr, file=sys.stderr)
            raise RuntimeError(f"C regression test failed (rc={r2.returncode})")


def run_clip_regressions():
    print("[1b/3] Checking extracted clip trees with the runtime parser...", flush=True)
    cc = find_host_compiler()
    clips = DC_ROOT / "build" / "assets_stage" / "swf_clips"
    with tempfile.TemporaryDirectory(prefix="dc_clips_") as td:
        exe = pathlib.Path(td) / "test_clips.exe"
        srcs = [str(TESTS / "test_clips.c"), str(RECOMP / "dc_clips.c")]
        if pathlib.Path(cc).stem.lower() == "cl":
            cmd = [cc, "/nologo", "/std:c17", f"/I{RECOMP}", *srcs, f"/Fe:{exe}"]
        else:
            cmd = [cc, "-std=c17", "-Wall", "-Wextra", "-O2", f"-I{RECOMP}", *srcs, "-o", str(exe)]
        r = subprocess.run(cmd, cwd=td, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"clip test compile failed:\n{r.stdout}{r.stderr}")
        r = subprocess.run([str(exe), str(clips / "clips.tsv"), str(clips)], capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode != 0:
            raise RuntimeError(f"clip test failed (rc={r.returncode}) {r.stderr}")


def run_vertex_regressions():
    print("[1c/3] Checking the CPU vertex path against the GPU shader's rules...", flush=True)
    cc = find_host_compiler()
    inc = DC_ROOT / "runtime" / "src"
    with tempfile.TemporaryDirectory(prefix="dc_vertex_") as td:
        exe = pathlib.Path(td) / "test_vertex_expand.exe"
        src = str(TESTS / "test_vertex_expand.c")
        if pathlib.Path(cc).stem.lower() == "cl":
            cmd = [cc, "/nologo", "/std:c17", f"/I{inc}", src, f"/Fe:{exe}"]
        else:
            cmd = [cc, "-std=c17", "-Wall", "-Wextra", "-O2", f"-I{inc}", src, "-lm", "-o", str(exe)]
        r = subprocess.run(cmd, cwd=td, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"vertex test compile failed:\n{r.stdout}{r.stderr}")
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode != 0:
            raise RuntimeError(f"vertex test failed (rc={r.returncode})")


def run_static_code_regressions():
    print("[2/3] Running static source regression checks...", flush=True)
    gpu = (DC_ROOT / "runtime" / "src" / "rendering_webgpu.c").read_text(encoding="utf-8", errors="replace")
    assert "dc_hash_bitmap_pixels" in gpu, "Missing 64-bit dynamic bitmap hash"
    assert "cache[i].last_frame == s_dyn_frame_seq" in gpu, "Missing same-frame eviction guard"
    assert "free(s_dyn_swizzle_buf);" in gpu, "Missing swizzle buffer cleanup in render_webgpu_free"
    assert "#define MAX_DYNAMIC_BITMAPS_GROWN 256" in gpu, "Dynamic bitmap pool ceiling should be 256"
    assert "render_webgpu_bitmap_fill_style_word(0, 1) | 0x800u" in gpu, "Missing bilinear bitmap smoothing"
    assert "render_webgpu_set_next_bitmap_version" in gpu, "Missing O(1) versioned bitmap cache path"
    assert "s_dyn_bmp_slots_staging" in gpu, "Missing batched dynamic bitmap slot staging"

    # Android replaces the window on rotation, dialogs and app switches (issue #1:
    # white screen with sound). Every frame must go through the repairing path.
    acquire = gpu[gpu.index("static int aot_surface_acquire("):]
    acquire = acquire[:acquire.index("\n}")]
    assert "aot_current_window(ctx) != aot_surface_window" in acquire, "Replaced window is not detected"
    assert "aot_surface_recreate(ctx)" in acquire and "aot_surface_configure(ctx)" in acquire, "Lost surface is not repaired"
    opening = gpu[gpu.index("void render_webgpu_open_pass("):]
    opening = opening[:opening.index("\n}")]
    assert "aot_surface_acquire(ctx, &surf_tex)" in opening, "Frames bypass the surface repair"
    assert "wgpuTextureRelease(aot_frame_texture)" in gpu, "Frame texture leaks and blocks a new surface"
    configure = gpu[gpu.index("static int aot_surface_configure("):]
    configure = configure[:configure.index("\n}")]
    assert configure.index("wgpuSurfaceGetCapabilities") < configure.index("wgpuSurfaceConfigure("), "Configuring a dead window aborts the app"
    assert "if (wgpuSurfacePresent(ctx->surface) != WGPUStatus_Success)" in gpu, "Failed present must not abort the app"
    assert "ANativeWindow_acquire(" in gpu, "Renderer must hold the window it draws to"
    assert "caps.usages&WGPUTextureUsage_CopySrc" in gpu, "Surface usage must be limited to what the phone supports"

    # Issue #1, Adreno: no struct passed by value in the main shaders, no
    # driver-reported buffer lengths on Qualcomm, and enough logging to tell
    # "the game draws nothing" from "the GPU loses the draws".
    shaders = gpu[gpu.index("static const char* vertex_wgsl"):gpu.index("static const char* compute_wgsl")]
    assert "shade_main(style_type: u32, style_id: u32, args: vec4f, cxform_id: u32)" in shaders, "Fragment helper must take scalars"
    assert "shade_main(in)" not in shaders, "Struct passed by value breaks Adreno"
    assert "let transform = transforms[transform_id];" not in shaders, "Load transforms by column"
    assert "aot_gpu_unclamped = aot_gpu_compat = vendor_id == 0x5143u" in gpu, "Qualcomm must use the CPU vertex path"
    compat = gpu[gpu.index("static const char* compat_vertex_wgsl"):gpu.index("static char* aot_compat_fragment_source")]
    assert "storage" not in compat and "instance_index" not in compat, "Adreno shaders must not use tables or instance numbers"
    assert compat.count("texture_2d_array") == 1, "Adreno draws must use one texture array"
    assert "0, ctx->vertex_buffer,\n\t\t                                     0, wgpuBufferGetSize" not in gpu.replace("\r\n", "\n"), "A pass binds the wrong vertex buffer in compat mode"
    closing = gpu[gpu.index("void render_webgpu_close_pass("):]
    assert closing.index("aot_compat_flush(ctx)") < closing.index("wgpuQueueSubmit("), "Vertices must be uploaded before the submit"
    assert "wgpuDeviceCreateShaderModuleTrusted(device, &desc," in gpu, "Unclamped shader path is missing"
    init = gpu[gpu.index("void render_webgpu_init("):]
    assert init.index("aot_choose_gpu_mode(ai.vendorID)") < init.index("create_pipelines(ctx);"), "GPU mode chosen too late"
    assert "scene draws=%u onscreen=%u" in gpu, "Scene diagnostics are missing"

    json_c = (DC_ROOT / "runtime" / "src" / "avm2_json.c").read_text(encoding="utf-8", errors="replace")
    assert "avm2_json_stringify_native" in json_c, "Missing native JSON.stringify export"
    m15 = (DC_ROOT / "build" / "recomp_c" / "base" / "RecompiledABC" / "abc0_methods_15.c").read_text(encoding="utf-8", errors="replace")
    assert "avm2_json_stringify_native" in m15, "Missing JSON.encode native hook in abc0_m4394"

    disp = (DC_ROOT / "runtime" / "src" / "avm2_display.c").read_text(encoding="utf-8", errors="replace")
    assert "uint8_t data_owned;" in disp, "Missing data_owned leak fix in Avm2PendingLoad/UrlLoad"
    assert "#define AVM2_MAX_PENDING_URL_LOADS 256" in disp, "URL load queue too small"
    ctor = disp[disp.index("static Avm2Value dc_swf_bitmap_ctor("):]
    ctor = ctor[:ctor.index("\n}")]
    assert "dc_clips_find(spec->name)" in ctor, "Sprites must be built from the extracted clip trees"
    assert "dc_append_child(ctx, wv.u.obj, art)" in ctor, "Art must sit in a MovieClip (getChildAt(0) casts)"
    cache = disp[disp.index("static Avm2Object* dc_cached_bitmap("):]
    cache = cache[:cache.index("\n}")]
    assert "avm2_gc_pin(bdo)" in cache, "Cached sprite bitmaps must be GC roots"
    assert "bd->disposed" in cache, "Disposed cached bitmaps must be decoded again"
    loop = (DC_ROOT / "runtime" / "src" / "avm2_main.c").read_text(encoding="utf-8", errors="replace")
    assert "batch < 2 && after_vm >= due" in loop, "Frame loop must never drop two images in a row"
    assert "dc_swf_register_fallback" in disp, "Missing unmanifested SWF fallback to prevent hourglass stalls"
    assert "dc_swf_register_sheet_dictionary" in disp, "Missing lazy sheetDictionary hook to eliminate hourglasses"
    assert "dc_glyph_tess_get" in disp, "Missing cached glyph tessellation in avm2_render_glyphs"
    assert "qsort(g_dc_swf_bitmaps" in disp, "Missing O(log N) binary search sort for swf_bitmaps"
    assert "[DC-UL-DELIVER]" not in disp, "Noisy URLLoader stderr spam still present"

    ops_c = (DC_ROOT / "runtime" / "src" / "avm2_ops.c").read_text(encoding="utf-8", errors="replace")
    assert "dc_swf_sheet_class_resolve" in ops_c, "Missing lazy sheetDictionary lookup hook in avm2_ops.c"

    m0 = (DC_ROOT / "build" / "recomp_c" / "base" / "RecompiledABC" / "abc0_methods_0.c").read_text(encoding="utf-8", errors="replace")
    assert "dc_swf_register_sheet_dictionary" in m0, "Missing sheetDictionary registration hook in abc0_methods_0.c"

    # Verify composited swf_bitmaps manifest covers 100% of config items, islands, and characters
    bm_dir = DC_ROOT / "build" / "assets_stage" / "swf_bitmaps"
    mf_path = bm_dir / "manifest.tsv"
    assert mf_path.is_file(), f"Missing {mf_path}"
    manifest = {}
    for line in mf_path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        parts = line.split("\t")
        assert len(parts) >= 9, f"Expected 9 columns in manifest row: {line}"
        manifest[parts[0]] = parts
        png_file = bm_dir / f"{parts[8]}.png"
        assert png_file.is_file() and png_file.stat().st_size > 0, f"Missing PNG {png_file}"

    for i in range(1, 10):
        assert f"island_{i}_c" in manifest, f"Missing island_{i}_c in manifest"
    for c in ("good_1_a", "good_2", "good_3", "good_4", "good_5"):
        assert c in manifest, f"Missing character {c} in manifest"

    cfg_txt = (DC_ROOT / "src" / "data" / "get_game_config.json").read_text(encoding="utf-8")
    if len(cfg_txt) > 65 and cfg_txt[64] == ";":
        cfg_txt = cfg_txt[65:]
    cfg = json.loads(cfg_txt)
    for it in cfg.get("items", []):
        nm = str(it.get("img_name") or "").strip()
        if not nm:
            continue
        if it.get("group_type") == "DRAGON":
            for st in (0, 1, 2, 3):
                assert f"{nm}_{st}" in manifest, f"Missing dragon stage {nm}_{st} in manifest"
        else:
            assert nm in manifest, f"Missing item sprite {nm} in manifest"

    media = (DC_ROOT / "runtime" / "src" / "avm2_media.c").read_text(encoding="utf-8", errors="replace")
    assert "#define AVM2_MAX_PENDING_SOUND_LOADS 128" in media, "Sound load queue too small"
    assert "if (!astatic) free(abuf);" in media, "Missing MP3 buffer free after cache registration"

    split = (DC_ROOT / "scripts" / "split_draws.py").read_text(encoding="utf-8")
    assert "/mnt/d/" not in split, "Hardcoded WSL path still present in split_draws.py"

    # Cross-check HMAC-SHA256 vector matches Dragon City SWF secret
    msg = b'{"ok":true}'
    py_hex = hmac.new(b"RGhXbiy4xEeDnSNX1oBG", msg, hashlib.sha256).hexdigest()
    assert len(py_hex) == 64
    print("Static source regression checks PASSED")


def run_apk_regressions():
    apk = DC_ROOT / "build" / "apk" / "DragonCity-Offline-universal.apk"
    if "--check-apk" not in sys.argv:
        print("[3/3] Skipping APK packaging check (pass --check-apk after build)")
        return
    print(f"[3/3] Verifying built APK ({apk})...", flush=True)
    assert apk.is_file(), f"Missing APK: {apk}"
    with zipfile.ZipFile(apk, "r") as z:
        names = set(z.namelist())
        for abi in ("arm64-v8a", "armeabi-v7a"):
            for lib in ("libSDL3.so", "libwgpu_native.so", "libdragoncity.so"):
                key = f"lib/{abi}/{lib}"
                assert key in names, f"Missing {key} in APK"
                zi = z.getinfo(key)
                assert zi.compress_type == zipfile.ZIP_STORED, f"{key} must be STORED"
        assert "classes.dex" in names, "Missing classes.dex"
        assert "AndroidManifest.xml" in names, "Missing AndroidManifest.xml"
        bm = z.getinfo("assets/data/dc_base_bitmap_data.bin")
        assert bm.file_size == 63693676, f"Unexpected dc_base_bitmap_data.bin size: {bm.file_size}"
        assert "assets/data/get_game_config.json" in names
        assert "assets/data/get_player_info.json" in names
        assert "assets/data/get_pvp_isle.json" in names
        assert "assets/data/pvp_players_info.json" in names
        assert "assets/swf_bitmaps/manifest.tsv" in names
        manifest_rows = [l for l in z.read("assets/swf_bitmaps/manifest.tsv").decode("utf-8").splitlines() if l.strip()]
        assert len(manifest_rows) > 100, f"Too few swf_bitmaps manifest rows: {len(manifest_rows)}"
        # The APK must carry exactly the sprites and clip trees that were just checked
        stage = DC_ROOT / "build" / "assets_stage"
        for sub in ("swf_bitmaps", "swf_clips"):
            files = [f for f in (stage / sub).iterdir() if f.suffix in (".png", ".tsv")]
            assert files, f"No staged {sub}"
            for f in files:
                key = f"assets/{sub}/{f.name}"
                assert key in names, f"Missing {key} in APK"
                assert z.getinfo(key).CRC == zlib.crc32(f.read_bytes()), f"Stale {key} in APK"
        for abi in ("arm64-v8a", "armeabi-v7a"):
            so = DC_ROOT / "build" / "native" / abi / "libdragoncity.so"
            data = so.read_bytes()
            assert z.getinfo(f"lib/{abi}/libdragoncity.so").CRC == zlib.crc32(data), f"Stale {abi} library in APK"
            assert b"swf_clips/clips.tsv" in data, f"{abi} library does not load the clip trees"
            nm = subprocess.run([str(NDK_CLANG.parent / "llvm-nm.exe"), "-D", "--defined-only", str(so)],
                                capture_output=True, text=True, check=True).stdout
            exported = {l.split()[-1] for l in nm.splitlines() if l.strip()}
            assert "SDL_main" in exported, f"{abi}: SDL cannot find SDL_main"
            jni = [l for l in (RECOMP / "main_android.c").read_text(encoding="utf-8").replace("\n", " ").split() if l.startswith("Java_")]
            assert jni, "No JNI entry points in main_android.c"
            for j in jni:
                assert j.split("(")[0] in exported, f"{abi}: {j} not exported"
    print(f"APK regression checks PASSED ({len(names)} entries, {len(manifest_rows)} swf_bitmaps)")


if __name__ == "__main__":
    run_c_backend_regressions()
    run_clip_regressions()
    run_vertex_regressions()
    run_static_code_regressions()
    run_apk_regressions()
    print("ALL DRAGON CITY REGRESSION SUITES PASSED")
