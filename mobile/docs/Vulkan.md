# Games that draw with Vulkan

The wrapper traces games that draw with OpenGL ES. It cannot trace a game that draws with Vulkan yet. Many games have both and pick Vulkan
when the phone offers it, so the wrapper has a second, small library that sends those games to OpenGL ES.

## What the second library does

`libVkLayer_RemixPlus.so` is a Vulkan layer. Android's Vulkan loader puts it between the game and the driver when the setting
`gpu_debug_layers` names it (`VK_LAYER_remixplus_mobile`). The app sets that together with the settings for OpenGL ES each time it starts a game.

| Who asks for Vulkan | What it gets |
|---|---|
| Unity games and PPSSPP | The answer that this device has no Vulkan driver. Both then use OpenGL ES. |
| Android's windows, OpenGL drivers that are built on Vulkan, the wrapper's own ray tracing | Vulkan, unchanged |
| Every other engine | Vulkan, unchanged. It is not known whether these can do without it. |

Unity is recognized by the engine name that it gives Vulkan, or by its library, because a game can choose the name.

## Games that have nothing but Vulkan

Such a game closes when Vulkan is refused. The layer counts each refusal in the file `remix_vulkan` in the game's data folder, and the wrapper
deletes the file as soon as the game draws with OpenGL ES. After two starts without OpenGL ES the game gets Vulkan again, from the third
start on. It then runs as it did without Remix Plus. If the file cannot be written, the game gets Vulkan at once.

To try again, for example after an update of the game, delete its data or that file.

## Where the library is

It is built first and stored inside `libRemixPlusMobile.so`, so the two always belong together. The app takes it out when it patches a game and
puts both in the same folder. Games that were patched before 0.7.8 need "Update this game" in the app once.

The app leaves the layer off on emulators for PCs, whose own Vulkan driver cannot call into a library for ARM.

## What tells you that it worked

The report in the app has the line "the game asked for Vulkan and was sent to OpenGL ES". In the log, look for `RemixMobile`.
