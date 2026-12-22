#!/usr/bin/env python3
"""Package, 16KB-align, sign, and verify DragonCity-Offline-universal.apk."""
import pathlib
import shutil
import subprocess
import sys
import zipfile
from PIL import Image

DC_ROOT = pathlib.Path(r"D:\Documents\ports\Dragon City")
PORTS_ROOT = DC_ROOT.parent
SDK = pathlib.Path(r"D:\Programs\android-sdk")
BT = SDK / "build-tools" / "35.0.0"
JAR = SDK / "platforms" / "android-35" / "android.jar"
JDK = pathlib.Path(r"D:\Programs\Java" ) / "jdk-21" / "bin"
KEYSTORE = PORTS_ROOT / ".offline-port-test.jks"

def run(*args):
    print("RUN", pathlib.Path(str(args[0])).name, flush=True)
    subprocess.run([str(a) for a in args], check=True)

def main():
    build = DC_ROOT / "build" / "apk_stage"
    out_dir = DC_ROOT / "build" / "apk"
    for d in (build, out_dir):
        d.mkdir(parents=True, exist_ok=True)

    # Java sources (SDL3 + DragonCityActivity)
    src = build / "src"
    if src.exists():
        shutil.rmtree(src)
    shutil.copytree(DC_ROOT / "runtime" / "java", src)
    pkg_dir = src / "org" / "preservation" / "dragoncity" / "offline"
    pkg_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(DC_ROOT / "src" / "android" / "DragonCityActivity.java", pkg_dir / "DragonCityActivity.java")

    # Launcher icons from vurzk-dev/dragon-city/archivos/dc_icon1.png
    res = build / "res"
    if res.exists():
        shutil.rmtree(res)
    res.mkdir(parents=True, exist_ok=True)
    icon_src = DC_ROOT / "vendor" / "vurzk-dragon-city" / "archivos" / "dc_icon1.png"
    img = Image.open(icon_src).convert("RGBA")
    for density, size in [("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)]:
        d = res / f"mipmap-{density}"
        d.mkdir(parents=True, exist_ok=True)
        img.resize((size, size), Image.Resampling.LANCZOS).save(d / "ic_launcher.png")

    manifest = build / "AndroidManifest.xml"
    manifest.write_text('''<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.preservation.dragoncity.offline"
    android:versionCode="1"
    android:versionName="0.6.7c-offline">
    <uses-sdk android:minSdkVersion="28" android:targetSdkVersion="35"/>
    <uses-feature android:name="android.hardware.vulkan.level" android:required="true" android:version="1"/>
    <application
        android:label="Dragon City Offline"
        android:icon="@mipmap/ic_launcher"
        android:allowBackup="false"
        android:extractNativeLibs="true"
        android:theme="@android:style/Theme.Material.NoActionBar.Fullscreen">
        <activity
            android:name=".DragonCityActivity"
            android:exported="true"
            android:screenOrientation="landscape"
            android:configChanges="keyboard|keyboardHidden|orientation|screenSize|screenLayout|smallestScreenSize|uiMode|density|navigation"
            android:windowSoftInputMode="adjustNothing">
            <intent-filter>
                <action android:name="android.intent.action.MAIN"/>
                <category android:name="android.intent.category.LAUNCHER"/>
            </intent-filter>
        </activity>
    </application>
</manifest>''', encoding="utf-8")

    # Ensure test keystore exists
    if not KEYSTORE.exists():
        run(JDK / "keytool.exe", "-genkeypair", "-keystore", KEYSTORE,
            "-storepass", "android", "-keypass", "android", "-alias", "offline-test",
            "-dname", "CN=Offline Port Test,O=Local Development,C=PH",
            "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000", "-storetype", "JKS")

    classes = build / "classes"
    dex = build / "dex"
    for d in (classes, dex):
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True, exist_ok=True)

    run(JDK / "javac.exe", "-encoding", "UTF-8", "-source", "8", "-target", "8",
        "-classpath", JAR, "-d", classes, *src.rglob("*.java"))
    run(BT / "d8.bat", "--min-api", "28", "--lib", JAR, "--output", dex, *classes.rglob("*.class"))

    base_apk = build / "base.apk"
    run(BT / "aapt.exe", "package", "-f", "-M", manifest, "-S", res, "-I", JAR, "-F", base_apk)

    abis = ["arm64-v8a", "armeabi-v7a"]
    print("Packing DEX, dual-ABI native libs, and offline assets...", flush=True)
    with zipfile.ZipFile(base_apk, "a", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for f in dex.glob("*.dex"):
            z.write(f, f.name)

        for abi in abis:
            prebuilt = DC_ROOT / "runtime" / "prebuilt" / abi
            native = DC_ROOT / "build" / "native" / abi
            libs = [
                prebuilt / "libSDL3.so",
                prebuilt / "lib" / "libwgpu_native.so",
                native / "libdragoncity.so",
            ]
            for lf in libs:
                if not lf.exists():
                    raise FileNotFoundError(f"Missing native lib: {lf}")
                z.write(lf, f"lib/{abi}/{lf.name}", compress_type=zipfile.ZIP_STORED)

        # Offline data (seed JSONs + base bitmap blob)
        bm = DC_ROOT / "build" / "assets_stage" / "dc_base_bitmap_data.bin"
        z.write(bm, "assets/data/dc_base_bitmap_data.bin", compress_type=zipfile.ZIP_DEFLATED)
        for jf in (DC_ROOT / "src" / "data").glob("*.json"):
            z.write(jf, f"assets/data/{jf.name}", compress_type=zipfile.ZIP_DEFLATED)

        # Extracted SWF bitmaps (islands, characters, buildings, dragons)
        swf_bm_dir = DC_ROOT / "build" / "assets_stage" / "swf_bitmaps"
        if swf_bm_dir.is_dir():
            mf = swf_bm_dir / "manifest.tsv"
            if mf.is_file():
                z.write(mf, "assets/swf_bitmaps/manifest.tsv", compress_type=zipfile.ZIP_DEFLATED)
            for pf in swf_bm_dir.glob("*.png"):
                z.write(pf, f"assets/swf_bitmaps/{pf.name}", compress_type=zipfile.ZIP_STORED)

        # Child-clip trees of those sprites (scripts/extract_clips.py). Without
        # them the game throws while placing land and never leaves the loader.
        clip_dir = DC_ROOT / "build" / "assets_stage" / "swf_clips"
        z.write(clip_dir / "clips.tsv", "assets/swf_clips/clips.tsv", compress_type=zipfile.ZIP_DEFLATED)
        for pf in sorted(clip_dir.glob("*.png")):
            z.write(pf, f"assets/swf_clips/{pf.name}", compress_type=zipfile.ZIP_STORED)

        # Domains (translations, crossdomain, avatars)
        dom_root = DC_ROOT / "vendor" / "dc-legacy-private-server" / "domains"
        for f in dom_root.rglob("*"):
            if f.is_file():
                rel = f.relative_to(dom_root).as_posix()
                z.write(f, f"assets/domains/{rel}", compress_type=zipfile.ZIP_DEFLATED)

        # Assets (images, thumbs, sounds)
        assets_root = DC_ROOT / "vendor" / "dc-legacy-private-server" / "assets"
        for sub in ("images", "thumbs", "sounds"):
            sd = assets_root / sub
            if not sd.is_dir():
                continue
            for f in sd.rglob("*"):
                if f.is_file():
                    rel = f.relative_to(assets_root).as_posix()
                    comp = zipfile.ZIP_STORED if f.suffix.lower() in (".mp3", ".png", ".jpg", ".jpeg") else zipfile.ZIP_DEFLATED
                    z.write(f, f"assets/assets/{rel}", compress_type=comp)

    aligned = build / "aligned.apk"
    run(BT / "zipalign.exe", "-f", "-P", "16", "4", base_apk, aligned)

    final_apk = out_dir / "DragonCity-Offline-universal.apk"
    run(BT / "apksigner.bat", "sign",
        "--ks", KEYSTORE, "--ks-key-alias", "offline-test",
        "--ks-pass", "pass:android", "--key-pass", "pass:android",
        "--out", final_apk, aligned)
    run(BT / "apksigner.bat", "verify", "--verbose", final_apk)
    print(f"APK READY: {final_apk} ({final_apk.stat().st_size / (1024*1024):.2f} MiB)", flush=True)

if __name__ == "__main__":
    main()
