# Light in the air

`rtx.volumetrics.enable` fills the air with fog that the sun, the lamps and the sky light up. Shadows cut beams into it. It is off by default and costs a part of the frame time. The settings are on the Light page, with the names and defaults of the desktop.

| Setting | What it does |
| :-- | :-- |
| `transmittanceColor`, `transmittanceMeasurementDistanceMeters` | What color is left of white light after this distance. A short distance is thick fog. |
| `singleScatteringAlbedo` | The color of the fog itself. |
| `anisotropy` | How much of the light goes on ahead. High values give a glow around the sun. |
| `froxelMaxDistanceMeters` | How far the grid reaches. Beyond it, the fog goes on like the farthest cell. |
| `enableAtmosphere`, `atmosphereHeightMeters` | Fog ends at this height. |
| `enableHeterogeneousFog`, `noiseField...` | Clouds and wisps in the fog, and how they drift. |
| `fogSunVisibilityGain` | More or less sun in the fog alone. |
| `rtx.fallbackLightVolumetricRadianceScale` | The same for the fallback light. |

## How it works

`src/runtime/fog.cpp` lights a grid of cells in front of the camera. Half of the cells get a new sample in each frame, and the others rest. `fog_sum.comp` adds them up from the eye outwards, and `fogUpTo()` in `pathtrace.comp` reads the sum. So a pixel asks for the fog once, however thick it is. The desktop's grid keeps reservoirs of lights for each cell. Here, a cell asks up to two distant lights, one lamp and the sky.
