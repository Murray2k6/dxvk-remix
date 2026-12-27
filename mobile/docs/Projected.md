# Vertices that are already projected

Emulators for the N64, the Dreamcast and other consoles do the console's geometry work on the CPU. OpenGL then gets each vertex as it lies on the screen, with its distance from the camera, and no matrix tells where the camera is. `mobile.projectedVertices` rebuilds the scene from that.

## How it works

1. A draw that uses the depth test, and whose shader has no camera matrix, runs once more as points. Transform feedback returns `gl_Position` for each vertex, so the shader itself does not have to be understood. This needs OpenGL ES 3.0.
2. The `w` of a position is the distance along the view. Together with a field of view (`mobile.fieldOfView`), it gives the place of the vertex in front of the camera. When all vertices of a draw have a `w` of 1, it belongs to the display, and is remembered as such.
3. The world has to stand still while the camera moves, or the light would turn with the view and the noise filter would start over in every frame. `CameraMotion` (`src/layer/camera_motion.h`) compares the draws of two frames. The same draw has the same texture coordinates in both, so its points can be matched. The movement that explains most of the scene, by size, is the camera's.
4. At the start and after a cut, the world is levelled: the direction that most floors face is up.

## Limits

- The field of view is a guess, because the vertices do not contain it. When it is wrong, the picture still fits, but corners and shadows look bent.
- Objects with a `w` of 1 everywhere have no depth. PS1 games look like this unless the core corrects perspective.
- When more of the picture moves than stands still, the wrong part can count as the world.
- The scene is read back from the GPU in every frame, which costs time.
