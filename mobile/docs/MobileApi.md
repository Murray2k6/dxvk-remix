# Mobile API reference

The library implements the Remix Plus C API, version 1.13, from the unmodified header
[`public/include/remix/remix_c.h`](../../public/include/remix/remix_c.h). The desktop
[RemixApi.md](../../docs/RemixApi.md) describes each call. This page says what
is different on mobile.

## Using it from an engine

```cpp
#include "remix_mobile.h"            // instead of remix/remix_c.h

remixapi_InitializeLibraryInfo init = { REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, NULL,
  REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH) };
remixapi_Interface remix;
remixapi_InitializeLibrary(&init, &remix);

remixapi_StartupInfo start = { REMIXAPI_STRUCT_TYPE_STARTUP_INFO };
if (remix.Startup(&start) != REMIXAPI_ERROR_CODE_SUCCESS) { /* no ray query on this phone: keep your own renderer */ }
remixapi_mobile_SetOutputSize(1280, 720);

// Every frame: SetupCamera, DrawInstance for each object, Present. Then show the picture:
remix.Present(NULL);
remixapi_MobileFrame frame = { sizeof(frame) };
remixapi_mobile_GetFrame(&frame);    // frame.pixels: RGBA8, sRGB, top row first
```

Link `libRemixPlusMobile.so`, or `dlopen` it and resolve `remixapi_InitializeLibrary`. `tests/api_test.cpp` is a complete host.

## Mobile-only exports

| Function | What it does |
| :-- | :-- |
| `remixapi_mobile_GetCaps` | GPU name, whether `Startup` can work, what is missing, and whether the GPU has ray tracing hardware. Callable before `Startup`. |
| `remixapi_mobile_SetOutputSize` | Output size in pixels, before `rtx.resolutionScale`. Default 1280x720. |
| `remixapi_mobile_GetFrame` | The newest finished frame. `pixels` is null until one is finished, and valid until the next `Present`. |
| `remixapi_mobile_GetStats` | Counts, memory, GPU and CPU time, the size that is traced, and the state of the Numos sky. |
| `remixapi_mobile_Capture`, `remixapi_mobile_GetCapture` | Save the next frame's scene as USD, and tell how it went and where it is. Returns `ALREADY_EXISTS` while one is being written. |
| `remixapi_mobile_GetMods` | The Remix mods that were found, what they replace, and what is wrong with them. |
| `remixapi_mobile_MenuTouch` | Hands a touch to the wrapper's menu. The low 8 bits of the action are its kind, and the bits above are the number of the finger, from 0 to 31. The wrapper reads Android's touches itself; this is for tests and unusual hosts. |

`Present` starts a frame and returns, so `GetFrame` is one frame behind. `mobile.syncPresent = True` waits for the GPU instead.

The ray tracing shaders are built in the background, from the first `Present` on. Until they are ready, `Present` succeeds without tracing and `GetFrame` returns no pixels. That can take many seconds on a phone the first time. Set `mobile.cacheFolder` before the first `Present`, and later starts reuse the finished shaders.

## Function table

| Slots | On mobile |
| :-- | :-- |
| `Startup`, `Shutdown`, `Present`, `RegisterCallbacks` | Work. `hwnd` and `hwndOverride` are ignored: there is no swapchain, read the frame with `GetFrame`. |
| `CreateMaterial`, `DestroyMaterial` | Work for opaque materials. See the struct table. |
| `CreateMesh`, `CreateMeshBatched`, `DestroyMesh` | Work. Skinning data is ignored. A new mesh appears once its acceleration structure is built, normally the same frame. |
| `SetupCamera` | World camera, by matrices or by `CameraInfoParameterizedEXT`. Sky and view-model cameras are accepted and ignored. Orthographic projections return `INVALID_ARGUMENTS`. |
| `DrawInstance` | Works. The nth draw of a mesh continues the nth draw of the frame before, for motion vectors. |
| `CreateLight`, `CreateLightBatched`, `UpdateLightDefinition`, `DestroyLight`, `DrawLightInstance` | Sphere, rect, disk and distant. Cylinder, dome and USD lights return `INVALID_ARGUMENTS`. `focusExponent` is ignored. |
| `CreateTexture`, `DestroyTexture` | RGBA8, BGRA8, and through `TextureInfoHostImportEXT::vkFormat` any format the GPU samples, ASTC and ETC2 included. Refer to a texture in a material as `L"0x<hash>"`; file paths are not loaded. |
| `AddTextureHash`, `RemoveTextureHash` | These have an effect: `rtx.uiTextures`, `rtx.worldSpaceUiTextures`, `rtx.worldSpaceUiBackgroundTextures`, `rtx.skyBoxTextures`, `rtx.ignoreTextures`, `rtx.hideInstanceTextures`, `rtx.particleTextures`, `rtx.beamTextures`, `rtx.decalTextures`, `rtx.glowTextures`, `rtx.lightConverter`, `rtx.playerModelTextures`, `rtx.playerModelBodyTextures`, `rtx.ignoreAlphaOnTextures`, `rtx.ignoreBakedLightingTextures`. Other `rtx.*Textures` sets are stored only. |
| `SetConfigVariable` | The keys in [`remix_mobile.conf`](../remix_mobile.conf) from "Speed" to "Texture tags", and every `rtx.atmosphere.*` key of Numos; `mobile.skipRaster` and the texture dump belong to the wrapper. `mobile.profiler` lets [Tracy](Profiling.md) record. Any other key returns `GENERAL_FAILURE`, as upstream does for unknown options. |
| `remixapi_GetConfigValue` (named export) | Reads every key that `SetConfigVariable` takes, and the texture sets. |
| `GetUIState`, `SetUIState` | Open and close the wrapper's touch menu: `NONE` closes it, `BASIC` opens it, `ADVANCED` opens it on the Textures page. Without the wrapper the state is only stored, since the menu is drawn by the wrapper. |
| `SetGameValue`, `GetGameValue` | Stored and returned. There is no graph logic. |
| `QueryStructSupport`, `TakeIgnoredStructs`, `QueryFormatSupport` | Work. `QueryFormatSupport` answers for textures only. |
| `dxvk_*`, `pick_*`, `SetCameraMediumMaterial`, `DrawScreenOverlay`, `GetVramStats`, `RequestVramCompaction`, `RequestTextureVramFree` | Return `GENERAL_FAILURE`. |
| Every other slot added after 1.0: buffers, meshes from buffers, instances by id, distortion volumes | Null. Check before calling, as the header asks. |

## Extension structs that are read

| Function | Structs |
| :-- | :-- |
| `CreateMaterial` | `OpaqueEXT` (albedo, opacity, roughness and metallic constants, roughness and metallic textures, alpha test, blend type), `OpaqueAlbedoTintEXT`, `TextureTransformEXT` |
| `SetupCamera` | `ParameterizedEXT`, `FrameEventsEXT` (camera cut and history invalid) |
| `DrawInstance` | `BlendEXT` (alpha test and blend mode), `MaterialOverrideEXT` |
| `CreateTexture` | `HostImportEXT` (`vkFormat` and the replace flag) |

Everything else is skipped and shows up in `TakeIgnoredStructs`. Of the base material, normal and tangent textures and sprite sheets are ignored. Mods can bring normal textures.

Instance categories with an effect: `SKY`, `IGNORE`, `HIDDEN`, `WORLD_UI` (shows its own colors), `PARTICLE`, `BEAM`, the decals, `THIRD_PERSON_PLAYER_MODEL`, `THIRD_PERSON_PLAYER_BODY`, `PARTICLE_EMITTER` (see [Particles.md](Particles.md)), `ALPHA_BLEND_TO_CUTOUT`, `IGNORE_BAKED_LIGHTING`, `IGNORE_ALPHA_CHANNEL`, `TERRAIN`, `ANIMATED_WATER`, `HAIR_CARDS`, `HEX_TILING`, `IGNORE_MOTION_BLUR`, `IGNORE_OPACITY_MICROMAP`. [TextureTags.md](TextureTags.md) says what they do, together with the texture sets for games.

## Errors

| Code | Meaning here |
| :-- | :-- |
| `HRESULT_NO_REQUIRED_GPU_FEATURES` | `Startup`: no Vulkan, or a GPU that cannot even trace in compute shaders. `GetCaps` names what is missing. |
| `INCOMPATIBLE_VERSION` | The caller's version is newer than 1.13, or an NVIDIA 0.x version. |
| `GENERAL_FAILURE` from `Present` | The GPU was lost. Call `Shutdown`; `Startup` may work again. |

## Porting a Windows host

- `remixapi_Path` is `const wchar_t*`, and `wchar_t` is 4 bytes on Android. Do not send these structs between a phone and a PC as raw bytes.
- `view` and `projection` use the D3D9 row-vector layout. A column-major OpenGL `float[16]` has the same bytes, so copy it as it is.
- A front face has `cross(v1 - v0, v2 - v0)` pointing at the viewer: clockwise in a left-handed world, counter-clockwise in a right-handed one.
- The renderer is new code. Pictures do not match the desktop runtime, and there is no DLSS, NRD, RTXDI or asset replacement.

## Without ray tracing hardware

When `VK_KHR_ray_query` or something that it needs is missing, the same shaders are used with a tracer of their own (`src/runtime/shaders/soft_trace.glsl`) and trees built on the CPU (`src/runtime/bvh.cpp`). The picture is the same, and slower. `mobile.autoResolution` lowers the traced size until a frame takes no longer than `mobile.autoResolutionMs`, or half of that with ray tracing hardware. For tests, the environment variable `REMIX_MOBILE_SOFT=1` forces this path, and `2` also keeps the picture in one buffer, for GPUs with fewer than 8 storage images.

## Captures and mods

`mobile.dataFolders` holds the places to look in, separated by `;`. Captures go to `rtx-remix/captures` in the first one, and mods are read from `rtx-remix/mods` in all of them. The wrapper sets it. `mobile.reloadReplacements` reads the mods again. The files are read by a small reader of our own (`src/usd`), not by the USD library, which has no Android build here yet. It knows text and binary files, layers, references and payloads, and takes the first sample of an animated value. A mesh is named by the XXH3 hash of its indices and positions, a posed character by its indices and texture coordinates, and a material by its color texture.

## Texture names

The wrapper names a texture as Remix does: the XXH3 hash of its largest level, laid out as Direct3D 9 has it in memory (blue first, rows in steps of four bytes). A texture with the same bytes has the same name on both, so its tags in an `rtx.conf` apply here too. Textures that a phone game stores in another format, such as ASTC or ETC2, or upside down, have other bytes and so another name. An object without a texture is named by its shader.
