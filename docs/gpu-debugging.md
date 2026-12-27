# GPU debugging

For a white or blank screen while the sound plays.

## Log

```
adb logcat -c
adb logcat -s DragonCityStdio
```

- `adapter=... vendor=... driver=...`: the GPU and its driver.
- `gpu mode:` which shader mode is in use.
- `scene draws=... onscreen=...`: printed about once a second, for one frame. `draws` is how
  many shapes the game submitted. `onscreen` is how many of them should land on the screen,
  worked out on the CPU.
- `gpu_errors=`: errors reported by the graphics library, followed by the first one.

If `onscreen` is well above 0 but the screen is blank, the GPU is losing the shapes. If it is
0 or 1, the game is not drawing anything.

## Shader modes

Set a mode, then fully close and reopen the game:

```
adb shell setprop debug.dragoncity.gpu flat
```

| Mode | Effect |
|---|---|
| `compat` | Positions, colours and texture coordinates are worked out on the CPU and each draw uses one texture. Default on Qualcomm GPUs. |
| `unclamped` | The normal shaders without length-based index checks. |
| `checked` | The normal shaders with index checks. Default on all other GPUs. |
| `flat` | The default mode in solid colours: red = plain shapes, green = gradients, blue = pictures. |

With `flat`, coloured shapes mean the fragment stage or textures are at fault. A blank screen
means the vertex stage is.

Restore the default with `adb shell setprop debug.dragoncity.gpu auto`. The setting is also
cleared by a reboot.
