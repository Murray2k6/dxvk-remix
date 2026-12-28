# Free camera

The free camera leaves the game's camera behind, for looking around, for pictures and for films. The game goes on as if nothing had happened. It is on the menu's **Camera** page and has the desktop's settings (`rtx.camera.*`, `rtx.freeCam.*`), so an `rtx.conf` works here too.

## With your fingers

While it flies and the menu is closed, the picture belongs to the camera:

- **Left half:** drag to move. The farther the finger goes, the faster.
- **Right half:** drag to look around.
- **Up**, **Down** and **Record** are buttons on the picture.

"Only look, and let the game have the touches" (`rtx.camera.lockFreeCamera`) holds the camera where it is and gives the touches back to the game.

## Tabs

- **Move:** speed, smoothing, back to the game's camera, level the horizon, and exact numbers for the place and the direction.
- **Lens:** the field of view as an angle or in millimeters, "Keep the subject's size", and a focus of its own. With that focus, the picture has depth of field while the camera flies.
- **Path:** record a flight, play it, and change its keys: time, easing, lens and place. Paths are saved to `rtx.freeCam.folder` in the desktop's format.
- **Saved places:** keep a view, jump or glide to it, and bring back one that was deleted.
- **Guides:** thirds, center, safe area and the shape of a film picture.

`rtx.freeCam.hideViewModel` leaves out the hands and weapons that the game draws in front of its camera.

## For programs

`SetConfigVariable("mobile.camera.NAME", value)` does what a button does. Names include `jump`, `level`, `stop`, `x`, `y`, `z`, `heading`, `tilt`, `lens.fov`, `lens.mm`, `focus`, `focus.distance`, `play`, `record`, `key`, `seek`, `path.save` and `path.open`. `src/runtime/free_camera.cpp` has all of them.

## Not on mobile

Gamepads, screenshots in full resolution, and camera sequences of the older kind. What the game leaves out because its own camera does not see it is missing in the picture. **Anti-Culling** on the Quality page (`rtx.antiCulling.object.enable`) keeps what the game has drawn before, and `rtx.antiCulling.antiCullingTextures` only what you mark. Neither can show a place that the game has not drawn yet.

## How it works

`src/runtime/free_camera.cpp` builds on the desktop's own headers `rtx_free_camera_math.h`, `rtx_camera_shot.h` and `rtx_camera_path.h`, unchanged. CMake copies them beside `src/desktop`, which stands in for the vectors and matrices they include.
