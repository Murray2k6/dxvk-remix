# Games on a PC emulator

An Android emulator on a PC, such as LDPlayer, runs a PC version of Android. Games are made for ARM processors, so the emulator translates them while they run, with Houdini or a similar translator.

## Why the wrapper works differently there

Android's graphics library is PC code in such an emulator. It offers every OpenGL function to the wrapper together with the address of the original, and that original is PC code too. The wrapper is ARM code, so calling the address ends the game. On phones both sides are ARM, and the address can be called.

The ARM versions of `libGLESv2.so` and `libEGL.so` in the emulator cross over to the PC code by themselves. With a translator, the wrapper therefore

- leaves Android's OpenGL functions alone, so that calls from Android's own windows never reach it;
- calls OpenGL through these ARM libraries;
- replaces the addresses of the OpenGL functions in the game's own libraries with its own, and does the same for functions that the game looks up with `dlsym` or `eglGetProcAddress`.

The same goes for Vulkan. Android's Vulkan loader is PC code as well and cannot call a layer of ARM code, so the wrapper opens its own Vulkan layer and gives the game that layer's functions in the place of those in the ARM version of `libvulkan.so`. For this it looks through each library that the game loads, right after it was loaded.

Functions of EGL still arrive through Android, because the Java part of a game calls them as well.

`src/layer/translated.cpp` holds all of this. The wrapper looks for a translator among the libraries of its process. Without one, which is every phone with an ARM processor, nothing changes.

## Limits

- A game that keeps the addresses of OpenGL functions in memory that it allocated itself, and looked them up before it had an OpenGL context, is not caught. The report from the menu says how many calls were caught.
- An emulator prefers a version of the game for PC processors when there is one, and the wrapper is ARM code only. The app leaves that version out of the copy, so the emulator translates the ARM version. A game that has nothing but a version for PC processors cannot be used.

## Testing

`REMIX_TEST_VULKAN=1` loads the wrapper at once, as Android's own windows do, so that a Vulkan game can be caught. `REMIX_MOBILE_TRANSLATED=1` makes the wrapper on the desktop work this way. `tests/run_desktop.sh` compares its picture with the usual one.
