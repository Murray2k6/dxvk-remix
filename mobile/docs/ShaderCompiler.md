# Shaders before the first frame

The shaders are compiled before the first traced frame, with the rules of the desktop (`rtx.initializer.*`, `rtx.shader.*`, `rtx.pipelineCache.*`). A screen shows how many are done. A phone can keep half of its cores for the game after that.

- What a setting or a tag needs is compiled in the background when it is switched on. A note in the corner counts them.
- Compiled shaders are kept in `remix_rays.cache` beside the settings, and the next start takes them from there. `rtx.pipelineCache.keepAcrossBuilds` keeps them for a new version of the app, and `.maxSizeMB` limits the file.
- With `rtx.shader.blockUntilPrewarmed = False`, the game shows itself without ray tracing until they are ready.

## When the GPU gives up

NVIDIA Aftermath does not run on phones. In its place, the wrapper writes down every step of a frame on the GPU. The report from the app then says in which step the GPU stopped, how long each step took in the last good frame, and what the driver says about the fault, when it has `VK_EXT_device_fault`.
