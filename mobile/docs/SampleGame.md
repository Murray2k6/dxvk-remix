# Shell Beach, the sample game

[`tests/game`](../tests/game) is a small game for trying Remix Plus Mobile. Walk along the beach, pick up shells, and stay away from the rolling rocks. It is the same game on Android and on the PSP, and its rules and models are in `game.c`.

| | Android | PSP and PPSSPP |
|---|---|---|
| Begin | touch the screen | START or CROSS |
| Walk | drag on the left half | stick or direction pad |
| Look around | drag on the right half | L and R |
| Vulkan or OpenGL ES | touch the name at the top right, then open the game again | PPSSPP's own settings |

## Android

```
export ANDROID_NDK_HOME=... ANDROID_JAR=.../platforms/android-34/android.jar PATH=.../build-tools/34.0.0:$PATH
tests/game/build_apk.sh key.p12 password ShellBeach.apk
```

The key file is made when it is missing. Every GitHub build also has the app, as the artifact `ShellBeach`.

## PSP

```
make -C tests/game/psp       # needs the PSP toolchain on PATH, writes EBOOT.PBP
```

Copy `EBOOT.PBP` to `PSP/GAME/SHELLBEACH/` of the memory stick.

## On a PC

`shell_beach FRAMES PICTURE.ppm` draws the game with Vulkan and without a window, for tests.
