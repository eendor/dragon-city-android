#!/bin/bash
set -euo pipefail
DC="/mnt/d/Documents/ports/Dragon City"
SR="/mnt/d/Documents/ports/static-recomp"
rm -rf "$DC/runtime"
mkdir -p "$DC/runtime/src/memory" "$DC/runtime/include" "$DC/runtime/lib/SDL3" "$DC/runtime/prebuilt/arm64-v8a" "$DC/runtime/prebuilt/armeabi-v7a" "$DC/runtime/java"

cp -r "$SR/android-render-source/include/"* "$DC/runtime/include/"
cp -r "$SR/runtime-headers/lib/c-hashmap" "$DC/runtime/lib/"
cp -r "$SR/android-render-source/lib/sdl3webgpu" "$DC/runtime/lib/"
cp -r "$SR/android-render-source/lib/SDL3/include" "$DC/runtime/lib/SDL3/"
cp -r "$SR/android-render-source/lib/SDL3/android-project/app/src/main/java/"* "$DC/runtime/java/"

for f in "$SR/stickrun-native-source/"*; do
  [ -d "$f" ] && continue
  bn=$(basename "$f")
  case "$bn" in
    abc0_*|abc_gen.h|abc_registry.c|abc_timeline.c|constants.c|constants.h|data_registry.c|draws.c|draws.h|root_swf_bytes.c|script_decls.h|script_defs.c|sprite_frame_scripts.c|tagMain.c|.extracted|swf_core.c)
      continue ;;
    *)
      cp "$f" "$DC/runtime/src/$bn" ;;
  esac
done
if [ -d "$SR/stickrun-native-source/memory" ]; then
  cp -r "$SR/stickrun-native-source/memory/"* "$DC/runtime/src/memory/" 2>/dev/null || true
fi

cp "$SR/android-render-source/src/avm2/avm2_display.c" "$DC/runtime/src/avm2_display.c"
cp "$SR/android-render-source/src/avm2/avm2_main.c" "$DC/runtime/src/avm2_main.c"
cp "$SR/android-render-source/src/libswf/swf.c" "$DC/runtime/src/swf.c"
cp "$SR/android-render-source/src/libswf/graphics_stubs.c" "$DC/runtime/src/graphics_stubs.c"
cp "$SR/android-render-source/src/audio/audio.c" "$DC/runtime/src/audio.c"
cp "$SR/android-render-source/src/rendering/render_webgpu.c" "$DC/runtime/src/rendering_webgpu.c"
cp "$SR/android-render-source/lib/sdl3webgpu/sdl3webgpu.c" "$DC/runtime/src/sdl3webgpu.c"

cp "$SR/sdl-arm64/libSDL3.so" "$DC/runtime/prebuilt/arm64-v8a/"
cp -r "$SR/wgpu/arm64-v8a/"* "$DC/runtime/prebuilt/arm64-v8a/"
cp "$SR/sdl-armv7/libSDL3.so" "$DC/runtime/prebuilt/armeabi-v7a/"
cp -r "$SR/wgpu/armeabi-v7a/"* "$DC/runtime/prebuilt/armeabi-v7a/"

echo "Runtime C files: $(ls "$DC/runtime/src/"*.c | wc -l)"
echo "Runtime headers in include: $(find "$DC/runtime/include" -type f | wc -l)"
ls -la "$DC/runtime/prebuilt/arm64-v8a/lib" "$DC/runtime/prebuilt/armeabi-v7a/lib"
