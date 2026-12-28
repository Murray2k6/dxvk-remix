# Debug views

**Quality > Debug view** shows one part of the picture in place of the whole. The views have the names and numbers of the desktop (`rtx.debugView.debugViewIdx`, see `debug_view_indices.h`). The menu has 100 of them in groups: geometry, textures, materials, light before the noise filter, results, rays, see-through layers, light in the air, the light cache, and noise.

- **Several at once** (`rtx.debugView.composite.compositeViewIdx`): the picture with its material properties, or the texture resolution checkers.
- **Display:** a range, a color map for one channel, gamma, EV100, BGR Exclusive Color, an HDR waveform, steps, and the view as a layer over the picture.
- **Accumulation:** the average, the smallest or the largest value over many frames.

A tap on a view also sets a range and a color map that show something in most games. The desktop leaves them as they were.

A view that shows light is multiplied by the exposure. "Primary Light, Denoised" (120) is all of the light, because mobile filters direct and indirect light together.

Views of parts that mobile does not have are not in the list: ReSTIR, RTXDI, the NEE cache, NRC, NRD, DLSS Ray Reconstruction, displacement, terrain baking, opacity micromaps and the BSDF furnace.

## How it works

`debug_pass.glsl` is a pass of its own after the picture is finished. It follows the camera ray once more and shows what it finds. Its shader is built when the first view is opened, so it costs nothing before that.
