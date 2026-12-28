# Particles

The particle system of Remix Plus. Particles are pictures with the material of the object that they rise from. They face the camera, are lit by the ray tracer, and cast no shadow.

## Where they come from

Nothing emits by itself. There are four ways to make an emitter:

| Way | Settings of the particles |
| :-- | :-- |
| The tag **Particle Emitters** on the Textures page (`rtx.particleEmitterTextures`) | `rtx.particles.globalPreset.*`, shared by all tagged emitters |
| The category `REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER` | The same |
| `remixapi_InstanceInfoParticleSystemEXT` in the chain of an instance | Its own |
| A mod with a `ParticleSystemAPI` on a material or a mesh | Its own, with curves over the life |

The tag **Particle Texture** (`rtx.particleTextures`) is something else. It marks particles that the game draws itself, so that they cast no shadow.

On a sheet of blocks, only the tagged block emits, from all of its sides.

## Settings

They are in the menu under Quality, Particle system, and below the tags of an emitter. The names and defaults are those of the desktop, so an `rtx.conf` works here too. Lengths are in centimeters, and `rtx.sceneScale` says how large a centimeter is in the game.

- Gravity points up. For particles that fall, `gravityForce` has to be below zero.
- `spawnRatePerSecond` is for all emitters with the same material together. The desktop adds that many for each object.
- A preset has values for the birth and for the end of a life. In between, they change evenly. Between a smallest and a largest value, each particle has its own.
- Collisions work with what the eye saw in the last frame. Things out of view stop nothing.

## Not on mobile

- `rtx.particles.skyAmbientScale` and materials with `sky_lit_particle`. All see-through surfaces get the light of the sky already.
- Rain and snow of the weather system, with their check for roofs.

## How it works

`src/runtime/particles.cpp` moves the particles on the CPU. `emitParticles()` in `src/runtime/remix_api.cpp` finds the emitters, and turns each system into one mesh per frame, which goes into the acceleration structure before all other new meshes. For collisions, the path tracer keeps the distance and the normal of every fourth pixel in each direction, and the CPU reads them one frame later. The drag and the curves come from the same files as on the desktop.
