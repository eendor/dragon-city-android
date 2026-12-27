# Dragon City Offline for Android

An unofficial Android port of the original Flash version of Dragon City (0.6.7c). The game's ActionScript is statically recompiled to C and built for ARM, it draws through Vulkan, and a small built-in server replaces the online one, so it plays without a connection.

## Install

[Download the APK](https://github.com/eendor/dragon-city-android/releases/latest)

- Android 9 or later with Vulkan
- One APK for 64-bit (arm64-v8a) and 32-bit (armeabi-v7a) phones, about 335 MB
- Signed with a test key

To update, install the new APK over the old one. Uninstalling removes your saved game.

## Status

Tested on one phone, a Redmi Note 10S (arm64, Mali-G76), at an average of 29.7 FPS; the game itself is capped at 30. The 32-bit build has not been run on a device.

Known limitations:

- Dragons use one still picture per growth stage instead of their original animations.
- Combat effects play at 15 pictures per second.
- White screen with sound on some Adreno phones ([#1](https://github.com/eendor/dragon-city-android/issues/1)). v1.0.1 did not fix it. v1.0.2 avoids two known Adreno driver bugs, not yet confirmed on those phones. See [GPU debugging](docs/gpu-debugging.md).
- Earlier builds aborted while being swiped away from recent apps. This has not been investigated yet.

[Report a problem](https://github.com/eendor/dragon-city-android/issues/new) with your phone model, Android version and what you were doing.

## Source

This repository does not build the APK on its own. The game files, and the C code generated from them, are not included.

| Path | Contents |
| --- | --- |
| `runtime` | Flash (AVM2) runtime, WebGPU renderer and prebuilt SDL3 and wgpu libraries |
| `src/recomp` | Android entry point, offline server and sprite structure loader |
| `src/android` | Android activity |
| `scripts` | Sprite extraction, native build and APK packaging |
| `tests` | Regression tests that run on the PC |
| `docs` | Hand edits made to the generated code |

With the game files and generated code in place, the steps are:

```bash
python scripts/extract_island_pngs.py
python scripts/extract_clips.py      # needs FFDec for the combat effects
python scripts/build_android.py
python scripts/package_apk.py
python tests/run_regressions.py --check-apk
```

The scripts expect Windows, NDK 28.2, build tools 35.0.0 and JDK 21; tool paths are set at the top of each script. `CMakeLists.txt` and `pipeline.py` are left over from an early prototype and are not used.

See [NOTICE.md](NOTICE.md) for credits.
