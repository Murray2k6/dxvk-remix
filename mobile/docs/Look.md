# Lens, water, materials and frame pacing

Everything here is off by default or keeps the picture as it was. The names are the desktop's.

## Depth of field (Quality page)

`rtx.dof.*`. A lens with a focal length and an aperture, on a sensor 24 mm high. "Focus by itself" follows what is in the middle of the picture. `autoFocusPointX` and `autoFocusPointY` move that point. The blur is made in the traced resolution, before the picture is enlarged.

## Color grade (Light page)

`rtx.tonemap.gradePreset` takes None, Warm Amber, Olive Green, or the name of a file in `rtx-remix/colorgrade`. The files are those of the desktop.

## Water (Quality page)

Textures that are marked as Water have waves and mirrors. `rtx.underwater.enable` changes what lies under water: it gets darker with the depth, and patterns of light move over it. Seen from above, the depth comes from the water itself. When the camera dives, the wrapper has to know the height of the surface: `rtx.underwater.surfaceHeight`. A button sets it to the camera's height.

## The game's own materials (Quality page)

`rtx.legacyMaterial.*` gives everything that no mod replaces its roughness, metal, opacity, color and glow. On mobile, `metallicConstant` starts at 0 and not at 0.1.

"Materials from textures" (`mobile.materialsFromTextures`, only on mobile) makes a guess from each texture: bright gray is smooth, and steps in the brightness become bumps. The looks **Strong** and **Cinematic** switch it on.

## Hands, weapons and players (Quality page)

With `rtx.viewModel.enable`, what the game draws in front of its camera casts no shadow, shows in no mirror, and can be made smaller. The wrapper recognizes it when a game clears the depth before it. Otherwise, mark it as View Model Texture (`rtx.viewModelTextures`). `rtx.playerModel.enableInPrimarySpace` and `.enablePrimaryShadows` are for textures marked as Player Model.

## Eyes

Mark a texture as Eye Texture (`rtx.eyeTextures`) when it has the iris in its middle. The iris then lies behind a clear, wet lens. `rtx.eye.*` sets its size and depth. The two tags for eyes and view models are only on mobile, because the desktop finds both through Direct3D 9.

## Show the lights (Light page)

`rtx.lights.enableDebugMode` draws every light over the picture: its shape, its cone and how far it reaches. Distant lights show as arrows in the corner.

## Light cache (Quality page, Path tracer)

`rtx.sharc.indirectFromCache` remembers the light of surfaces in a grid of cells that grow with their distance. A path that meets a known cell ends there, so one bounce shows the light of many. Needs ray tracing hardware and 4 MB. In a block game at 50%, one bounce with the cache was 1.26 of 255 away from four bounces, and 2.44 without it.

The code is `src/runtime/shaders/light_cache.glsl`. It has the idea of NVIDIA's SHaRC and none of its code. There is one pass and no separate update: a quarter of the paths goes on and refreshes the cell.

## Frame pacing (Quality page)

- `rtx.frameRateLimit` spaces the frames evenly. It works for OpenGL ES and Vulkan games.
- `rtx.reflexMode` keeps the game from running more than one frame ahead of the GPU. OpenGL ES only, and off by default on mobile.
- `rtx.frameGenerationType` (any value but 0) shows one more frame between two frames of the game. The path tracer tells how far every fourth pixel has moved, and a shader brings both frames to the middle. What did not change between them, such as buttons, stays. It adds half a frame of delay. OpenGL ES only.
