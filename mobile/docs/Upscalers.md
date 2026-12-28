# Upscalers

Rays are traced in a lower resolution than that of the screen. The upscaler makes the large picture out of the small one. Choose it on the menu's Quality page, or with `mobile.upscaler`.

| Choice | Value | What it does | When to take it |
| :-- | :-- | :-- | :-- |
| Automatic | 0 | Rays draw the surfaces once more in the size of the screen while the GPU has time for that. Otherwise the game's own picture tells where edges and textures are. | The default. It needs the game's own 3D draw when there is no time for the extra rays. |
| Snapdragon GSR 1 | 1 | One pass that enlarges the picture and sharpens its edges. It only knows the current frame. | When Automatic is too slow on a large screen: the extra rays draw less than half of the pixels. |
| Remix Plus SR | 3 | Our own. Collects samples over several frames, reads textures as finely as in a picture of 2160 lines, and sharpens what is fine more than what is already hard. | For the crispest picture. Of the three, it came closest to a picture in four times the size. |
| Snapdragon GSR 2 | 2 | Moves the camera's rays by a part of a pixel in each frame, and collects the results over time. | For smooth edges and calm textures. It is a bit softer than the others, and takes about 24 bytes of memory for each pixel of the screen. |

GSR 2 needs 16 storage images in a shader. On a GPU with fewer, and until its shaders are built, GSR 1 takes its place. OpenGL ES 3.0 has no `textureGather()`, so GSR 1 becomes plain stretching there.

## Full detail

GSR is made for a picture that has at least about two thirds of the screen's size. The traced one is often much smaller, and GSR alone would smear it. So with **Full detail at low resolution** (`mobile.fullDetail`, on by default), GSR starts from the surfaces that rays have drawn once more, as Automatic does, with the light of the small picture. They have two thirds of the screen's size and at least 540 lines. A picture that is smaller than that, such as one of an old console, is drawn in full, so GSR 1 has nothing left to do and GSR 2 smooths the edges.

The load control makes these surfaces smaller while the GPU is too slow. When there is no time for them at all, the game's own picture gives the details, as in Automatic. With full detail switched off, GSR enlarges the traced picture itself. That is the cheapest way, and the coarsest.

## Remix Plus SR

`mobile.superResolution.lines` makes a picture of 1440 or 2160 lines, also on a smaller screen, where the larger picture smooths the edges once more. `mobile.superResolution.sharpness` is 0.7 by default. `rtx.qualityDLSS` sets the traced size for it and for GSR 2: 0 Ultra Performance, 1 Performance, 2 Balanced, 3 Quality, 4 Auto (the resolution of the Quality page), 5 full resolution.

Measured in the Craft core at 960 x 540 and 35%, against a picture in four times the size: 26.1 to 26.2 dB, with 25.9 for GSR 2 and 25.6 for GSR 1. While the camera turns: 25.35, 25.2 and 25.24 dB. The time on a phone's GPU is not measured yet. The report shows it as a step of its own.

`sr_collect.comp` moves the picture of the last frames along, keeps it within what the new samples allow, and adds them by their distance to each pixel. `sr_finish.comp` sharpens.

## How it works

`third_party/gsr` holds Qualcomm's shaders from [snapdragon-gsr](https://github.com/SnapdragonGameStudios/snapdragon-gsr) (commit `d926f07`), unmodified. `tools/gsr_shaders.py` gives them bindings for Vulkan while the wrapper is built.

GSR 1 runs where the picture is put onto the screen: in `showPicture()` for OpenGL ES, and in `src/vulkan/overlay.frag` for Vulkan games.

GSR 2 runs after the noise filter, in `src/runtime/upscaler.cpp`:

1. `gsr_input.comp` writes the color, the way each pixel has moved, and its depth. The color is that of the picture in full detail if there is one. Motion and depth always come from the traced size.
2. Qualcomm's convert and upscale passes, in the version with two compute shaders.
3. `gsr_output.comp` adds bloom and the lens effects, and turns the light into the screen's colors. With full detail, the picture already has all that.

The traced pixel `p` lies at `p + 0.5 - jitter`. The motion does not contain the jitter, so a camera that stands still gives a motion of 0.
