# The full runtime on Android

Plan and status of the port. The small renderer in `mobile/src/runtime` stays until this one replaces it.

## Shape

- The port is the runtime's own D3D9 library, built for 64-bit Android.
- OpenGL ES games reach it through the wrapper in `mobile/src/layer`, which calls the Remix API. `Startup` creates the D3D9 device, as on Windows.
- Android ports of D3D9 games load DXVK as a separate library (`libdxvk_android.so` in the Need for Speed Underground 2 port) and could load this one instead.

## What the shaders need

The variants with a ray query in a compute shader were compiled with an unmodified Slang 2025.14.3. None of them uses an NVIDIA extension.
They need 8-bit and 16-bit types, ray query, non-uniform descriptor indexing, storage images without a format and subgroup operations.
SHaRC also needs 64-bit integers. The reports of the mobile app say per phone what is missing ("full Remix lacks").

- The Slang build of this repository has an option that upstream does not have, `-zero-initialize`. Uninitialised values have to be checked before another Slang is used.
- The bindless tables have 64K entries without update-after-bind. Phones may need update-after-bind or smaller tables.

## Replacements

| Desktop | Android |
|---|---|
| NRD | NRD. Its licence limits only the DLSS and NGX SDKs to NVIDIA GPUs. |
| DLSS, DLSS ray reconstruction, frame generation, Reflex | The runtime's own TAA upscaler first. Then Arm ASR or Snapdragon GSR 2, after a licence check. |
| RTX IO, Aftermath, NVAPI, Detours | Left out |
| OpenUSD for Windows | OpenUSD built for Android. Needed for mods and replacements. |

## Status

| Part | Files | State |
|---|---|---|
| Windows API stand-ins | `src/native` | Written for the calls below |
| `src/util`, `src/vulkan` | 25 | Compile. The message channel, window, crash report and Aftermath files are left out. |
| `src/dxvk` | 50 | About 20 compile. 28 of the others stop at the missing OpenUSD headers, before the rest of the file is checked. |
| `src/dxvk/rtx_render` | 159 | Not started |
| `src/d3d9` | 38 | Not started |

"Compile" means a syntax check for arm64 with Clang 18 and Android's headers. Nothing is linked or has run yet.
