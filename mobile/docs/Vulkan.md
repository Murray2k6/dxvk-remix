# Games that draw with Vulkan

The wrapper traces games that draw with OpenGL ES, and since 0.8.0 also games that draw with Vulkan. The second part is new. It has been
tested with a small Vulkan game on Linux and with PPSSPP on Android emulators, LDPlayer among them, not on a phone.

## What a game gets

A small second library, `libVkLayer_RemixPlus.so`, is a Vulkan layer. Android's Vulkan loader puts it between the game and the driver when the
setting `gpu_debug_layers` names it (`VK_LAYER_remixplus_mobile`). The app sets that each time it starts a game.

| Who asks for Vulkan | What it gets |
|---|---|
| A game that only has Vulkan | Vulkan, with ray tracing |
| Unity games, and PPSSPP without `mobile.traceVulkan` | The answer that there is no Vulkan driver. Both then use OpenGL ES, which the wrapper knows better. PPSSPP has the option on in its settings file. |
| The same with `mobile.traceVulkan = True` | Vulkan, with ray tracing |
| Android's windows, OpenGL drivers that are built on Vulkan, the wrapper's own ray tracing | Vulkan, unchanged |

`mobile.traceVulkan` is in the menu under Stats, "Keep Vulkan". It counts from the next start of the game.

Unity is recognized by the engine name that it gives Vulkan, or by its library, because a game can choose the name.

A Unity game can be built without OpenGL ES. It closes when Vulkan is refused. The layer counts each refusal in the file `remix_vulkan` in the
game's data folder, and the wrapper deletes the file as soon as the game draws with OpenGL ES. After two starts without OpenGL ES the game
gets Vulkan, from the third start on. If the file cannot be written, the game gets Vulkan at once.

## How a Vulkan game is traced

1. `vulkan_layer.c` hands the game's device to the main library.
2. `vulkan_game.cpp` writes down what the game records into its command buffers. Memory that the game has mapped stays mapped, so that it can be
   read. Buffers that only the GPU can read are followed through the copies that fill them.
3. When the game sends the commands to the GPU, each draw is handed to the code that reads OpenGL ES games, through `src/layer/mirror.h`. For
   that, `spirv_text.cpp` turns the shaders into GLSL ES with SPIRV-Cross, and the textures go into an OpenGL ES context of the wrapper's own.
   Settings, texture lists, mods and the menu therefore work the same as in other games.
4. The shaders of finished games have no names. The wrapper runs the vertex shader on the CPU to see where a vertex ends up, and looks for the
   uniforms that explain it: the matrix of the camera is the one that leaves a plain transform when it is taken out. The color of a material is
   found the same way. After that, only the uniforms are read.
5. The traced picture is drawn inside the game's own render pass, after the scene and before the first flat draw that follows it. Which
   pipelines are flat is known from the frame before. Then the game gets its state back. The menu goes over the finished frame, right before
   it is shown.

A game can draw its display into the same image as the scene, and then only copy that to the screen. The wrapper notices this after some
frames and puts the picture into that image. `mobile.pictureInScene` does it from the start.

What a compute shader makes, such as the pose of a character, is copied back from the GPU without waiting for it, so it is a frame or two late.

## What does not work yet

- Indirect draws, and several instances in one draw.
- Characters that a vertex shader bends stand in their rest pose.
- A display that has an image of its own, and comes to the screen together with the scene in a single draw, is covered by the picture.
- PC emulators such as LDPlayer cannot load a layer of ARM code. The calls are caught in the game there: [Emulators.md](Emulators.md).

## Where the library is

It is built first and stored inside `libRemixPlusMobile.so`, so the two always belong together. The app takes it out when it patches a game and
puts both in the same folder. Games that were patched before 0.7.8 need "Update this game" in the app once.

## What tells you that it worked

The report in the app has the line "drawn with Vulkan", or "the game asked for Vulkan and was sent to OpenGL ES". In the log, look for
`RemixMobile`. For testing, `REMIX_MOBILE_VULKAN_TEXT=1` prints each translated shader.
