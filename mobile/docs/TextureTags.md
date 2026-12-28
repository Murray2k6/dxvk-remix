# Texture tags

A tag tells the ray tracer what the surfaces with a texture are. Open the menu's Textures page and tap something in the picture, or a texture in the list. What was tapped lights up in orange, and the page shows its tags. While the page is open, taps next to it do not reach the game. **Tap the picture to choose** switches that off. The names of the settings are those of Remix Plus on the desktop, so the tags of an `rtx.conf` apply here too, as long as the texture has the same bytes.

The four main tags are World, UI (`rtx.uiTextures`), Sky (`rtx.skyBoxTextures`) and Ignore (`rtx.ignoreTextures`). **More categories** holds the others:

| Category | Setting | Effect |
| :-- | :-- | :-- |
| World Space UI | `rtx.worldSpaceUiTextures` | Shows its own colors, without light or shadow. |
| World Space UI Background | `rtx.worldSpaceUiBackgroundTextures` | The same, for the plate behind such a UI. |
| Hide Texture Instance | `rtx.hideInstanceTextures` | Is not traced. |
| Lightmap | `rtx.lightmapTextures` | Is not used as the color of a surface. The shader's next texture is. |
| Ignore Lights | `rtx.ignoreLights` | The game's lights do not shine from draws with this texture. The hash of a light of the Remix API works as well. Needs `mobile.gameLights`. |
| Particle, Beam | `rtx.particleTextures`, `rtx.beamTextures` | Casts no shadow. |
| Hair Cards | `rtx.hairCardTextures` | Transparent strips become cutouts with two sides. |
| Hide Texture Repetition | `rtx.hexTilingTextures` | Shows the texture in hexagonal cells, each from another place in it. |
| Decal | `rtx.decalTextures` | Lies on the surface behind it. |
| Terrain | `rtx.terrainTextures` | Blended layers of the ground are painted onto the layer below. All of the terrain has the roughness and the metal of `rtx.terrainBaker.material.properties`. |
| Water | `rtx.animatedWaterTextures` | Gets waves, and mirrors the scene. |
| Anti-Culling | `rtx.antiCulling.antiCullingTextures` | Objects that the game stops drawing outside of the view stay in the scene, so that their shadows and reflections stay. `rtx.antiCulling.object.enable` does this for all objects. |
| Motion Blur Mask-Out | `rtx.postfx.motionBlurMaskOutTextures` | Stays sharp. Needs `rtx.postfx.enable` and `rtx.postfx.enableMotionBlur`. |
| Opacity Micromap Ignore | `rtx.opacityMicromapIgnoreTextures` | See below. |
| Raytraced Render Target | `rtx.raytracedRenderTargetTextures` | A picture that the game draws of its scene from another camera, such as a mirror or a monitor, is ray traced from that camera. |
| Glow | `rtx.glowTextures` | Bright parts emit light. |
| Add Light to Textures | `rtx.lightConverter` | Puts a small light into the middle of the object. |
| Player Model, Player Model Body | `rtx.playerModelTextures`, `rtx.playerModelBodyTextures` | Shows in shadows and reflections only. |
| View Model | `rtx.viewModelTextures` | Hands and weapons, see [Look.md](Look.md). |
| Eye | `rtx.eyeTextures` | Has the iris behind a clear lens, see [Look.md](Look.md). |
| Particle Emitters | `rtx.particleEmitterTextures` | Particles rise from the surface. See [Particles.md](Particles.md). |
| Smooth Normals | `rtx.smoothNormalsTextures` | Flat triangles are shaded as a round surface. |
| Ignore Alpha Channel | `rtx.ignoreAlphaOnTextures` | Is solid. |
| Ignore Baked Lighting | `rtx.ignoreBakedLightingTextures` | The colors of its vertices are ignored. |

## One draw with many textures

Some games put all blocks on one sheet and draw a whole piece of the world at once. With `mobile.blockTextures`, each picture of the sheet has a name of its own. A picture with a tag is cut out of that draw, and gets an object of its own. The tag then acts on it alone. Terrain cuts nothing out of a solid draw, because it only changes the material.

Many blocks have more than one picture, such as grass with its top, its side and its bottom. `mobile.blocks` says which pictures belong together:

```
mobile.blocks = Grass 16 32 0, Sand 1, Wood 20 36 4
```

Each entry is a name and the numbers of the block's pictures, counted along the rows of the sheet from 0. A tag from the menu then goes to all pictures of the block, whichever side was tapped. The settings of an emulator's core can bring this list along (`games/core.<name>.conf`). Nothing is tagged by itself.

## UI in the scene

What is tagged as UI is left to the game when it comes after the scene, as a display does. The game's own drawing then lies on top. In the middle of the scene, the traced picture would cover it. So it is traced there with its own colors, like World Space UI.

## Opacity Micromap Ignore

Phones have no opacity micromaps, which tell the hardware which parts of a cutout are solid. Instead, a cutout's triangles are divided by what its texture shows on them. Those that are solid all over go to the hardware as solid, and no ray has to look at the texture there. The picture is the same. A texture with this tag is left out of that, which helps if holes in it are missing.

## Pictures that the game draws

A picture that a game draws itself has no content to make a name from. Its name comes from its number, size and format. It stays the same as long as the game creates its textures in the same order. One that the game has drawn once and then left alone for a second gets the name of its content, which is the same in every run.
