# Remix Plus Mobile

Path tracing for Android games through the Remix Plus API. It lives in this folder and builds on its own; the desktop runtime does not change. One library,
`libRemixPlusMobile.so`, does the work, and an app installs it into games:

- **The runtime** implements the Remix Plus C API on Vulkan, with its own path tracer, denoiser and the Numos sky of Remix Plus. GPUs without ray tracing hardware trace the rays in compute shaders. API reference: [docs/MobileApi.md](docs/MobileApi.md).
- **The wrapper** is an Android OpenGL ES layer. It watches a game's draw calls, rebuilds the 3D scene through that API, and draws the traced picture under the game's UI.

- **The app** (`app/`) finds the games on the phone, blocks those with anti-cheat, and puts the wrapper into one you choose.

![The same program without and with the wrapper](docs/compare.png)

Status: 0.9.3, a test build. A game on a phone with a Snapdragon 8 Gen 3 and a PSP game in PPSSPP have run with ray tracing, and both pictures had errors that later versions address. The fixes have not been confirmed on a phone. The wrapper was tested on Linux, where Mesa drew the games and a software Vulkan driver traced them, through the same layer entry points Android calls.

## What it needs

- A phone with Vulkan. GPUs with ray tracing hardware (`VK_KHR_ray_query`: Adreno 740, Immortalis-G715, Xclipse 920 and newer) are much faster. All others trace in software, at a resolution that is lowered until it runs. [Which devices work](docs/Compatibility.md) has a list, and the app opens it too.
- For the Numos sky: Vulkan 1.2 and a GPU that can write enough image formats. Others keep the simple sky, and the menu says what is missing.
- Android 13 or later is the safe choice. The layer interface exists since Android 10. Ray tracing hardware and the Numos sky need Vulkan 1.2, which older versions may not offer.
- A game that renders with OpenGL ES 2 or 3. Games that draw with Vulkan are [new and experimental](docs/Vulkan.md). Unity games that have both are sent to OpenGL ES by themselves, unless `mobile.traceVulkan` keeps them on Vulkan. PPSSPP keeps the one that the player chose.
- A game that lets Android load the wrapper. The app takes care of that by installing a changed copy. A debuggable build of your own works without a change, see "Without the app".

Change only games you are allowed to change, and keep changed copies away from online matches.

## The app

![The app](docs/app.png)

1. Install `RemixPlusMobile.apk`. Play Protect may warn, since the app comes from outside the Play Store and installs other apps.
2. Allow it to turn the wrapper on. This is needed once, from a PC with USB debugging:
   `adb shell pm grant remixplus.mobile.app android.permission.WRITE_SECURE_SETTINGS`
   Xiaomi phones also need "USB debugging (Security settings)". On a rooted phone the app can do this step itself.
3. Tap a game under "Can get Remix Plus", read what will happen, and install. For a game that is not installed, tap **Choose an APK or XAPK** and pick its APK, an .xapk, .apks or .apkm bundle, or the APK together with its splits. Data files (OBB) inside an .xapk are put in place. The same checks apply.
4. Start the game from its own icon, or from the app with **Play with Remix Plus**. Android switches Remix Plus on for one app at a time, so the game first hands over to the app for about a second. Copies from before 0.9.3 need **Update this game** for that, and games without any Java code only start from the app.
5. If nothing changes, come back to the app and tap the game. It says what happened in the last run, and **Copy report** puts the details on the clipboard for a bug report.

The app's **How to use** tab has these steps too, with help for the PC step, the menu, mods and common problems.

After an update of the app, games that already have Remix Plus show **Update**. That puts the new wrapper in and keeps their saves.

**Updates.** When the app opens, it asks GitHub for the newest build and offers it. That is the only time it uses the internet. Builds are published by the `publish` job in `.github/workflows/mobile-android.yml`, after every check has passed. The job needs two repository secrets, and does nothing without them: `MOBILE_KEY`, the signing key file in base64, and `MOBILE_KEY_PASSWORD`.

**Install a copy.** This adds a second app, named "<the game> Remix", and does not touch the original or its saves. The copy has the original's ID with `.remixplus` at the end, and its own permissions and providers.

- It starts without saves. On a rooted phone, **Copy the saves** brings them over, with the files in `Android/data`. Without root, the app shows a command for a PC that copies `Android/data`; Android keeps the saves themselves out of reach.
- Data files in `Android/obb` are copied and renamed. Android opens that folder to the app only after a restart, once it may install apps. **Copy data files** does it later if it did not work at first.
- A game that checks its own ID may refuse to start. Sign-in with Google or Facebook, purchases and push messages usually do not work, because those services know the game by its ID. Replacing the original keeps the ID.

**Replace the original.** The app keeps the game's original files, makes a copy with the wrapper and one manifest flag, signs it with a key made on the phone, and asks Android to swap the two. Android does not update an app to another signature, so the game is uninstalled first. **That deletes its saves and settings on the phone.** "Put the original back" reverses it, with the same loss. Uninstalling the app deletes the stored originals.

**Play-protected games.** Games with Google Play's automatic protection only open as the original from the Play Store. The app lists them in a group of their own and leaves them alone.

**What it blocks.** Nothing can be installed on a phone without a working Vulkan driver. Apps that stream games or run PC games are not offered. A game cannot be selected when its files or its name match a known anti-cheat or tamper protection product (`AntiCheat.java`), or when its files cannot be read. The check knows products by the files they ship. It can miss a new one, so it is not a guarantee.

**What can go wrong.** Games that check their own signature, Play licensing or Play Integrity may refuse to start. Purchases may stop working. The Play Store no longer updates the copy. Unity games are asked to use OpenGL when started from the app. Games that only have Vulkan look the same as before.

## The menu

Tap the tab on the screen edge to slide the Remix menu in. Drag the tab to move it, also to the other side. The open menu moves too: drag it by its top bar, or tap the arrows there to send it to the other side. It remembers its place. Settings apply while the game runs.

![The touch menu](docs/menu.png)

The first start of a game shows it as usual for a while, until the ray tracing shaders are built. The menu then says **Preparing…**. Later starts are quicker, because the shaders are kept.

- **Ray tracing switch:** compare with the plain game at any time.
- **Quality:** Fast, Balanced and High presets, resolution, the [upscaler](docs/Upscalers.md) (automatic, Snapdragon GSR 1 or 2, Remix Plus SR), bounces, rays, noise filter, bloom, lens effects, materials, view distance and debug views.
- **Light:** exposure, auto exposure, glow.
- **Sky:** a simple sky, or Numos with the desktop's tabs: weather presets, sun and time of day, clouds, haze, night, and every Numos setting.
- **Textures:** tap something in the picture or a texture in the list, and mark it as World, UI, Sky or Ignore. What you tapped lights up for a moment. **More categories** holds the other marks of the desktop. [docs/TextureTags.md](docs/TextureTags.md) says what each one does. Objects without a texture are in the list too, as a plain tile.
- **Mods:** export the scene as USD, and switch Remix mods on and off. See below.
- **Stats:** frame rate, ray tracing time, which draws were left out and why, and a switch for the Tracy profiler.

### Export and replacements

**Export the scene as USD** saves what is on the screen in the layout of the desktop's captures: `rtx-remix/captures/capture_<time>.usda`, with folders for the meshes, materials and textures. When it is done, a prompt shows the folder. On most phones it is `Internal storage/Android/media/<the game>/rtx-remix/captures`, which a PC sees over USB.

**Replacements** are Remix mods. Put a mod's folder into `rtx-remix/mods` next to the captures, so that there is a `rtx-remix/mods/<name>/mod.usda` (or `.usd`, `.usdc`), and tap **Reload Enhancements**. These parts of a mod work: materials (color, normal, roughness, metal and emissive textures as DDS, PNG, TGA or JPEG, and their constants), meshes, and sphere, rect and disk lights that belong to a mesh. These do not: skeletons, particles, Remix Logic, translucent and portal materials, point instancers, variants, displacement, and mod packages (`.pkg`). A mesh cannot replace a character that the game animates.

A texture that is the same picture on the PC and the phone has the same name on both, so a PC mod's materials can fit an Android port. Meshes are named by the phone's own rule, so mesh replacements have to be made from a capture taken on the phone.

**Undo** and **Save** appear once something changed. Save writes to `remix_mobile.conf` on the phone and keeps your comments. In an emulator with cores, such as RetroArch, it writes to `remix_mobile.<core>.conf` next to it, and only that core uses those values.
Touches outside the menu still go to the game. The touch part needs Android 12 or later. `mobile.menu = False` removes the tab.

## Building and patching on a PC (Windows)

You need Android Studio with a platform, the build-tools, the NDK and CMake from its SDK Manager. Run these in the `mobile` folder.

```powershell
.\tools\Build-App.ps1                             # dist\RemixPlusMobile.apk, the app with Remix Plus inside
.\tools\Build-App.ps1 -Install                    # the same, and installs it on the connected phone
.\tools\Patch-Apk.ps1 game.apk                    # dist\patched\base.apk, the game with Remix Plus inside
.\tools\Patch-Apk.ps1 game.apk -Install           # the same, then installs and starts it on the connected phone
.\tools\Patch-Apk.ps1 game.apk -Copy -Install     # the same as a second app, next to the original
```

- `Patch-Apk.ps1` also takes `.xapk`, `.apks` and `.apkm` bundles, or the APK and its splits as a list. It runs the app's own checks, so a game with known anti-cheat is refused.
- To patch without building anything, pass the app: `-App RemixPlusMobile.apk`. That only needs a JDK, and `adb` for `-Install`.
- `-Copy` makes a second app next to the original, which keeps its saves. `-Name "My Game"` sets the name under its icon.
- Data files (OBB) go to the phone with `-Install`: those in an .xapk, or for a copy those of the original on the phone.
- When the phone has the game from a store, `-Install` stops. Add `-Copy`, or `-Replace` to uninstall the original first. **That deletes the game's saves and settings.**
- The first build makes a signing key in `%LOCALAPPDATA%\RemixPlusMobile`. Android only takes an update that is signed with the same key, so keep a copy, and keep it out of the repository.

### On Linux

```sh
tools/build-android.sh                                       # dist/arm64-v8a and dist/armeabi-v7a
app/build_apk.sh dist my-key.p12 PASSWORD RemixPlusMobile.apk   # makes the key the first time
```

`build_apk.sh` needs the SDK's build-tools on `PATH`, and `ANDROID_JAR` set to a platform's `android.jar`.

## Without the app (Windows, debuggable games)

Run these in the `mobile` folder.

```powershell
.\tools\Build-Android.ps1                        # dist\arm64-v8a\libRemixPlusMobile.so
.\tools\Install-Layer.ps1 com.example.game       # installs and restarts the game; keeps settings saved in the menu
.\tools\Install-Layer.ps1 com.example.game -Log
.\tools\Install-Layer.ps1 com.example.game -Pull # copies settings saved in the menu to this folder
.\tools\Install-Layer.ps1 com.example.game -Remove
```

GitHub builds all ABIs as well, on every push that touches this folder (`.github/workflows/mobile-android.yml`); download the library from the run's artifacts. In your own game you can instead put the
library in `lib/arm64-v8a/` of the APK and only set the `gpu_debug_*` settings.

## When a game looks wrong

Set `mobile.logDraws = True` in `remix_mobile.conf` and follow the log.

| What you see | What to do |
| :-- | :-- |
| No change, `ray tracing is off` | The next words name what the GPU lacks. |
| No change, no log at all | The game uses Vulkan (see [docs/Vulkan.md](docs/Vulkan.md)), or is not debuggable. |
| `matrices none by name` | Put the uniform names from the log into `mobile.matrix.*`. Unity, Three.js, Cocos, libGDX and the common `uMVPMatrix` styles are recognised. |
| Wrong picture on surfaces | The wrapper reads the game's shaders to find the color texture and its coordinates. The report from the menu says what it found, after `read:`. Name the right sampler in `mobile.albedoSamplers` when it chose another one. |
| UI missing or inside the scene | The UI uses a perspective camera. Mark its textures as UI on the menu's Textures page. |
| Sky blocks the sun | Mark its texture as Sky in the menu. |
| The tab is there but does not react | The log says why. It needs Android 12. |
| Sideways light | `rtx.zUp = True`. |
| Stretched picture, the game's display is gone | `mobile.pictureInScene = True` |
| Objects scattered or bent | `mobile.matrix.transposed = True`. If they are upside down or beside their place, the shader may place the picture itself: `mobile.matrix.viewport` |
| The ground is missing or far away, other objects are in place | `mobile.movingOrigin = True` |
| Nothing is traced, and the report names no matrices | `mobile.matrix.find = True` runs the game's shaders to find the camera |
| Everything is black | `mobile.skyFirst = True`, for games that draw a sky dome around the camera before the world |
| Objects are missing, and the report counts many triangles as other camera | `mobile.otherCameras = True` |
| Nothing is traced in an emulator that places the vertices itself | `mobile.projectedVertices = True`, and `mobile.fieldOfView` if corners look bent. See [Projected.md](docs/Projected.md) |
| Slow, or the GPU gave up | Leave "Adapt when slow" on Always, and lower "Longest ray tracing time" in the menu. A phone with ray tracing hardware gets half of that time. `mobile.softwareRays = True` leaves the hardware alone, for a driver whose ray tracing is broken |
| Parts of an object are in the same place | `mobile.matrix.perVertex = True` |
| Water or glass is too dark | `mobile.premultipliedAlpha = True` |
| Water is missing | `mobile.shaderOpacity = True` |
| All blocks are one texture on the Textures page | `mobile.blockTextures = 16`, the number of blocks across the sheet |
| The number of meshes keeps growing | `mobile.streamedMeshes = True` |
| `unknown name gl_ClipDistance` | `mobile.readClipDistances = True` |
| Objects without a texture are white | `mobile.materialColors = True`, and the uniform's name in `mobile.materialColorNames` |
| The game closes at once in an emulator on a PC | [docs/Emulators.md](docs/Emulators.md) |
| Too slow | Lower `rtx.resolutionScale`. The picture stays sharp, because `mobile.fullDetail` keeps textures and edges in the size of the screen. Then `rtx.pathMaxBounces = 0`, then try `mobile.skipRaster = True`. Without ray tracing hardware that turns full detail off. |

The switches from the stretched picture to the white objects are off for every game, and also in the menu under Stats, How this game draws. When you know what a game needs, add a file for it to [`games/`](games): [docs/Profiling.md](docs/Profiling.md#a-fix-for-one-game).

More to read: [the free camera](docs/FreeCamera.md), [lens, water, materials and frame pacing](docs/Look.md), [light in the air](docs/Volumetrics.md), [debug views](docs/DebugViews.md), [shaders before the first frame](docs/ShaderCompiler.md), and [what mobile has of the desktop's settings](docs/Parity.md).

To find out what makes a game slow, record it with Tracy: [docs/Profiling.md](docs/Profiling.md).

Every 300 frames the log counts the draws that were left out, by reason.

## Limits

- Instanced draws, compute or GPU-written vertex buffers, `glVertexAttribFormat` and indirect draws are not captured.
- The traced picture goes through CPU memory once per frame. Sharing it as an `AHardwareBuffer` would remove that copy.
- Skinned characters cost a GPU wait per frame, because their posed vertices are read back.
- A game that only sends a combined matrix gets its world frame from its largest unstretched object. If that object moves, the light moves with it.

## Desktop test

On Linux, in the `mobile` folder:

```sh
cmake -S . -B build -G Ninja && cmake --build build
tests/run_desktop.sh build out      # writes out/*-raster.ppm and out/*-traced.ppm
app/test/run_tests.sh LIBRARY.so     # the app: detection, patching, install and restore; needs aapt, zipalign, apksigner
tests/touch_window/run.sh           # the Android touch window against stand-in classes; needs a JDK
tests/compare_games.py BEFORE AFTER out   # what a change does to every kind of game
```

Before you push a fix for one game, compare all of them, and name the game in the commit message. [docs/Profiling.md](docs/Profiling.md) says how.

## Building the app

`app/build_apk.sh LIBRARIES KEYSTORE PASSWORD OUTPUT.apk` builds and signs it on Linux, from the libraries of both ABIs. Use the same key for every update, or Android refuses it.
The "Remix Plus Mobile" workflow builds it too, signed with a throwaway key.

## Licenses

`public/include/remix/remix_c.h` is NVIDIA's and the Remix Plus authors' work under the MIT license in its header. `third_party/imgui` is Dear ImGui 1.91.9b (MIT, see its `LICENSE.txt`). `third_party/spirv_cross` is SPIRV-Cross from the Vulkan SDK 1.4.309, unmodified (Apache License 2.0 or MIT, see its `LICENSE`). `src/menu/roboto.inc` is a subset of Roboto Medium (Google, Apache License 2.0, see `third_party/Roboto-LICENSE.txt`). The profiler is Tracy (3-clause BSD), from `src/tracy`. The rest was written for this project and contains no Remix Plus source. Not affiliated with NVIDIA or the Remix Plus project.
