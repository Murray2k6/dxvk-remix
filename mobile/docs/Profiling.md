# Profiling, and keeping a fix to the game it is for

All games share one library. A fix for one game can therefore change how another one looks, or slow it down. Two tools show that:

- **The comparison of all games** runs every kind of game before and after a change, and fails when the change reaches a game that it was not meant for.
- **Tracy** shows what one game on a phone spends its time on.

## Comparing all games

```sh
tools/tracy/get-tracy.sh build-tracy                       # once
tests/compare_games.py BEFORE AFTER out --tools build-tracy/build --meant unity
```

`BEFORE` and `AFTER` are build folders, made as in the [README](../README.md#desktop-test). For each game the result says how much of the picture changed and how long a frame took. When a game got slower, it names the passes. `out/<game>/before` and `after` keep the pictures and the recordings.

GitHub does the same for every push that touches this folder, against the commit before it. Say in the commit message which games a change is meant for:

```
mobile: keep the held item in front

Games: hand, left-handed
```

`Games: all` is for changes to the path tracer itself. Without such a line, no game may change.

The list of games is at the top of [`compare_games.py`](../tests/compare_games.py). They are small stand-ins, each for games that hand over their scene in the same way. **When a game needs a fix that none of them covers, add one for it with the fix.** From then on, no other fix can break it unnoticed.

A game counts as different when more than 0.1% of its picture changed, and as slower when a frame takes 1.5 times as long and at least 3 ms more. The machines of GitHub are too uneven for a smaller limit.

Settings cannot interfere: every game on a phone has a `remix_mobile.conf` of its own. When a game only needs other values, put them there and leave the code alone.

## Recording a game on a phone

1. Start the game from the app, open the Remix menu, and switch on **Tracy profiler** on the **Stats** page.
2. Connect the phone to the PC, with USB debugging on.
3. In the `mobile` folder on the PC:

```powershell
.\tools\Profile-Game.ps1 com.example.game -Tracy C:\Tracy-0.8
```

The recording goes to `dist\profiles\<game>\`. Each game has a folder of its own, and the script checks that the port on the phone belongs to that game.

To watch a game live instead, run `adb forward tcp:8086 tcp:8086`, open Tracy, and connect to `127.0.0.1`.

Tracy has to be [version 0.8](https://github.com/wolfpld/tracy/releases/tag/v0.8), as for the desktop runtime. Other versions cannot connect.

### What a recording holds

| In Tracy | What it is |
| :-- | :-- |
| Program name | The game's ID |
| Trace info | The wrapper's version, the GPU, and the game's settings |
| "Ray tracing" | Each pass on the GPU: textures, geometry, path trace, denoise, Numos, bloom, compose |
| Threads | Reading the game's draws and shaders, handing over the scene, waiting for the GPU, building shaders |
| Plots | Draws traced and left out, traced pixels, objects, lights, meshes, textures |
| Messages | The wrapper's log |

## What it costs

- Switched off, which is the default, the profiler does not run. It opens no port and starts no thread.
- Switched on, it listens on the phone itself only, not on Wi-Fi. Other apps on the phone could connect to it, so switch it off when you are done.
- A game without the permission for the network cannot be recorded. The menu says so.
- `-DREMIX_MOBILE_TRACY=OFF` builds a library without it, which is about 0.3 MB smaller.

## How it works

`src/runtime/profile.h` has the desktop's macros (`ScopedCpuProfileZoneN`, `ScopedGpuProfileZone`, `ProfilerPlotValueI64`) on top of `src/tracy`. Tracy is started by hand (`TRACY_MANUAL_LIFETIME`) and may only be called while `profile::on()`, which the macros check. It also installs handlers for crashes, and `profile::enable()` puts the game's own back.
