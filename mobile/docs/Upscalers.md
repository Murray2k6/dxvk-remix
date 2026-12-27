# Upscalers

Rays are traced in a lower resolution than that of the screen. The upscaler makes the large picture out of the small one. Choose it on the menu's Quality page, or with `mobile.upscaler`.

| Choice | Value | What it does | When to take it |
| :-- | :-- | :-- | :-- |
| Automatic | 0 | Rays draw the surfaces once more in the size of the screen while the GPU has time for that. Otherwise the game's own picture tells where edges and textures are. | The default. It needs the game's own 3D draw when there is no time for the extra rays. |
| Snapdragon GSR 1 | 1 | One pass that enlarges the traced picture and sharpens its edges. It only knows the current frame. | The cheapest one. Details that are smaller than a traced pixel are missing. |
| Snapdragon GSR 2 | 2 | Moves the camera's rays by a part of a pixel in each frame, and collects the results over time. It smooths edges too. | For fine textures at a low resolution. It is softer while the camera moves. It works without the game's own 3D draw, and takes about 24 bytes of memory for each pixel of the screen. |

GSR 2 needs 16 storage images in a shader. On a GPU with fewer, and until its shaders are built, GSR 1 takes its place. OpenGL ES 3.0 has no `textureGather()`, so GSR 1 becomes plain stretching there.

## How it works

`third_party/gsr` holds Qualcomm's shaders from [snapdragon-gsr](https://github.com/SnapdragonGameStudios/snapdragon-gsr) (commit `d926f07`), unmodified. `tools/gsr_shaders.py` gives them bindings for Vulkan while the wrapper is built.

GSR 1 runs where the picture is put onto the screen: in `showPicture()` for OpenGL ES, and in `src/vulkan/overlay.frag` for Vulkan games.

GSR 2 runs after the noise filter, in `src/runtime/upscaler.cpp`:

1. `gsr_input.comp` writes the color with its exposure, the way each pixel has moved, and its depth.
2. Qualcomm's convert and upscale passes, in the version with two compute shaders.
3. `gsr_output.comp` adds bloom and the lens effects, and turns the light into the screen's colors.

The traced pixel `p` lies at `p + 0.5 - jitter`. The motion does not contain the jitter, so a camera that stands still gives a motion of 0.
