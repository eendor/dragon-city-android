#!/usr/bin/env python3
"""Cross-compile Dragon City Offline (libdragoncity.so) for arm64-v8a or armeabi-v7a."""
import concurrent.futures
import hashlib
import json
import pathlib
import subprocess
import sys
import threading

DC_ROOT = pathlib.Path(r"D:\Documents\ports\Dragon City")
RUNTIME = DC_ROOT / "runtime"
RT_SRC = RUNTIME / "src"
RECOMP = DC_ROOT / "src" / "recomp"
BASE_ABC = DC_ROOT / "build" / "recomp_c" / "base" / "RecompiledABC"
BASE_TAGS = DC_ROOT / "build" / "recomp_c" / "base" / "RecompiledTags"
BASE_SCRIPTS = DC_ROOT / "build" / "recomp_c" / "base" / "RecompiledScripts"
BASE_FAST = DC_ROOT / "build" / "recomp_c" / "base_fast"

NDK = pathlib.Path(r"D:\Programs\android-sdk\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin")
CLANG = NDK / "clang.exe"

# Both ABIs build side by side but share one compiler-process limit.
JOBS = threading.BoundedSemaphore(6)

def collect_sources():
    srcs = {}
    for f in sorted(RT_SRC.glob("*.c")):
        if f.name in ("main.c", "swf_core.c", "avm2_movie_tables.c"):
            continue
        srcs[f"rt_{f.name}"] = (f, f.name)
    for f in sorted(BASE_ABC.glob("*.c")):
        srcs[f"abc_{f.name}"] = (f, f.name)
    srcs["tags_constants.c"] = (BASE_TAGS / "constants.c", "constants.c")
    srcs["tags_tagMain.c"] = (BASE_TAGS / "tagMain.c", "tagMain.c")
    srcs["tags_draws_meta.c"] = (BASE_FAST / "draws_meta.c", "draws_meta.c")
    srcs["tags_draws_rodata.S"] = (BASE_FAST / "draws_rodata.S", "draws_rodata.S")
    srcs["dc_main_android.c"] = (RECOMP / "main_android.c", "main_android.c")
    srcs["dc_root_swf_bytes.c"] = (RECOMP / "root_swf_bytes.c", "root_swf_bytes.c")
    srcs["dc_sha256.c"] = (RECOMP / "dc_sha256.c", "dc_sha256.c")
    srcs["dc_json.c"] = (RECOMP / "dc_json.c", "dc_json.c")
    srcs["dc_offline_backend.c"] = (RECOMP / "dc_offline_backend.c", "dc_offline_backend.c")
    srcs["dc_clips.c"] = (RECOMP / "dc_clips.c", "dc_clips.c")
    return srcs

def headers_digest():
    """Every header the build can see: struct layouts are shared by all units."""
    h = hashlib.sha256()
    for d in (RUNTIME / "include", RECOMP, RT_SRC, BASE_ABC, BASE_TAGS, BASE_FAST):
        for f in sorted(d.rglob("*.h")):
            h.update(f.as_posix().encode() + b"\0" + f.read_bytes())
    return h.hexdigest()

def build_abi(abi: str):
    target = {
        "arm64-v8a": "aarch64-linux-android28",
        "armeabi-v7a": "armv7a-linux-androideabi28",
    }[abi]
    out_dir = DC_ROOT / "build" / "native" / abi
    out_dir.mkdir(parents=True, exist_ok=True)
    gpu_dir = RUNTIME / "prebuilt" / abi

    inc_dirs = [
        BASE_ABC,
        BASE_FAST,
        BASE_TAGS,
        BASE_SCRIPTS,
        RECOMP,
        RT_SRC,
        RUNTIME / "include",
        RUNTIME / "include" / "actionmodern",
        RUNTIME / "include" / "libswf",
        RUNTIME / "include" / "memory",
        RUNTIME / "include" / "rendering",
        RUNTIME / "include" / "audio",
        RUNTIME / "lib" / "c-hashmap",
        gpu_dir / "include",
        RUNTIME / "lib" / "SDL3" / "include",
        RUNTIME / "lib" / "sdl3webgpu",
    ]

    base_flags = [
        f"--target={target}",
        "-DANDROID_AOT_RENDER",
        "-DUSE_WEBGPU",
        "-DSWF_AVM2",
        "-D_POSIX_C_SOURCE=200809L",
        "-DMOCK_PLATFORM=1",
        "-DSWF_FILE_SIZE=5010465",
        "-DSWF_ONDISK_SIZE=5010465",
        '-DSWF_URL="http://offline.local/flash/versions/Base_sec_0.6.7c.swf"',
        "-DMSAA_SAMPLES=1",
        "-DFRAME_RATE=30",
        "-w",
        "-std=c17",
        # -O1 does no inlining at all, so every property read, value check and
        # coercion in the recompiled scripts was an out-of-line call.
        "-O2",
        # Calls between our own units bind directly instead of through the PLT.
        "-fvisibility=hidden",
        "-fno-strict-aliasing",
        "-fPIC",
        "-g1",
    ] + [f"-I{d}" for d in inc_dirs]

    srcs = collect_sources()
    headers = headers_digest()
    print(f"[{abi}] compiling {len(srcs)} translation units...", flush=True)

    def compile_one(item):
        key, (src_path, orig_name) = item
        obj = out_dir / (key.replace(".", "_") + ".o")
        stamp = obj.with_suffix(".ok")
        if src_path.suffix == ".S":
            cmd = [str(CLANG), f"--target={target}", "-fPIC", "-c", str(src_path), "-o", str(obj)]
            digest = hashlib.sha256(str(src_path).encode() + target.encode()).hexdigest()
        else:
            flags = [("-O0" if fl == "-O2" and abi == "armeabi-v7a" and orig_name == "abc0_methods_0.c" else fl) for fl in base_flags]
            cmd = [str(CLANG), "-c", str(src_path), *flags, "-o", str(obj)]
            st = src_path.stat()
            digest = hashlib.sha256(f"{src_path}:{st.st_size}:{st.st_mtime_ns}:{flags}:{headers}".encode()).hexdigest()
        if obj.is_file() and stamp.is_file() and stamp.read_text() == digest:
            return key, 0, "cached", obj
        with JOBS:
            r = subprocess.run(cmd, cwd=str(BASE_FAST) if src_path.suffix == ".S" else str(DC_ROOT),
                               capture_output=True, text=True, errors="replace", timeout=1200)
        if r.returncode == 0:
            stamp.write_text(digest)
        return key, r.returncode, r.stderr, obj

    objs = []
    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        for key, rc, err, obj in pool.map(compile_one, srcs.items()):
            objs.append(obj)
            if rc != 0:
                failed.append((key, err[:3000]))
                print(f"FAIL [{abi}] {key}:\n{err[:1500]}", flush=True)
            elif key.startswith(("dc_", "tags_", "rt_avm2_display", "rt_avm2_main", "rt_rendering")):
                print(f"OK   [{abi}] {key}", flush=True)

    (out_dir / "compile-errors.json").write_text(json.dumps(failed, indent=2), encoding="utf-8")
    if failed:
        print(f"[{abi}] FAILED {len(failed)} units", flush=True)
        sys.exit(1)

    so_path = out_dir / "libdragoncity.so"
    link_cmd = [
        str(CLANG),
        f"--target={target}",
        "-shared",
        "-o", str(so_path),
        *[str(o) for o in objs],
        str(gpu_dir / "libSDL3.so"),
        f"-L{gpu_dir / 'lib'}",
        "-lwgpu_native",
        "-lm", "-lz", "-llog", "-landroid", "-ldl",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-Wl,--gc-sections",
    ]
    print(f"[{abi}] linking {so_path.name}...", flush=True)
    r = subprocess.run(link_cmd, capture_output=True, text=True, errors="replace", timeout=240)
    (out_dir / "link.log").write_text(r.stderr, encoding="utf-8")
    if r.returncode != 0:
        print(f"LINK FAIL [{abi}]:\n{r.stderr[-4000:]}", flush=True)
        sys.exit(2)
    print(f"SUCCESS [{abi}] {so_path} ({so_path.stat().st_size / (1024*1024):.2f} MiB)", flush=True)

if __name__ == "__main__":
    abis = sys.argv[1:] or ["arm64-v8a", "armeabi-v7a"]
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(abis)) as pool:
        jobs = [pool.submit(build_abi, a) for a in abis]
    # build_abi exits non-zero on failure; surface that once both are done.
    for j in jobs:
        j.result()
