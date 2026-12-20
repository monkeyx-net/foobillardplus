# Changelog

Changes in the PortMaster edition of FooBillard++ (`portmaster` branch).
Each version is tagged in git (`v0.1.1`, `v0.1.2`, ...). For the history of
the original FooBillard++ see `ChangeLog`.

## v0.1.10 - 2026-12-20

- Cue view now shows the same dotted aim line on the cloth as the other
  views. It replaces the old help line, which was a fixed line up the
  middle of the screen and seemed to float above the cue ball.

## v0.1.9 - 2026-12-20

- The aim line now lies on the cloth and starts at the edge of the cue
  ball. Before, it was drawn at the height of the ball's centre, so it
  seemed to float above the cue ball when the camera was tilted.
- The aim line is now dotted on the PortMaster (GLES2) build too.

## v0.1.8 - 2026-12-20

- Bird (2D) view: D-pad left/right now turn the cue all the way round the
  cue ball, speeding up while held. Before, the cue stopped at the side of
  the table and you had to switch to up/down to get past.
- Bird view: D-pad up/down make a slow, fine turn of the cue for precise
  aiming.
- New aim line: when the cue is visible (normal and bird view) and the help
  line is on, a dotted line on the table shows where the cue ball will go,
  up to the cushion. Cue view keeps its existing help line.
- README describes the PortMaster edition and the D-pad controls. Added this
  changelog.

## v0.1.7 - 2026-12-16

- Aiming with the D-pad, the stick or the arrow keys now turns the cue with
  the view, as the mouse already did. Before, only the camera turned, so
  the cue and the shot didn't follow the aim.
- In cue view, tilting up/down also sets the cue tilt.

## v0.1.6 - 2026-12-16

- Quicker gamepad aiming. Aim speed is now in degrees per second, so it no
  longer depends on the frame rate. The D-pad starts slow for precise aiming
  and speeds up to full speed over 1.5 seconds of holding.

## v0.1.5 - 2026-12-14

- `scripts/build-aarch64.sh` builds an arm64 PortMaster binary in an
  Ubuntu 20.04 arm64 container (glibc 2.31) with Docker and qemu.
- `cmake/aarch64-linux-gnu.cmake` toolchain file for cross compiling.
- README documents the CMake options, the GLES2 backend, the PortMaster
  directory layout, environment variables and gamepad controls.

## v0.1.4 - 2026-12-14

- Low resolution screens (640x480, 480x320, ...) show the whole frame,
  scaled to fit, instead of a cropped one. Menus use a larger font and long
  menus shrink to fit.
- Frame limiter that also works when the driver ignores vsync
  (`FOO_MAX_FPS`, default 60).
- The data directory is found next to the binary, or set with `FOO_DATA_DIR`.
- PortMaster defaults: fullscreen, no per-ball reflections, lower ball
  detail, textures limited to 1024 pixels.

## v0.1.3 - 2026-12-14

- SDL2 GameController support. Menus and every game mode can be played
  with a gamepad: aim, shoot, english (spin), ball in hand, cue butt, zoom,
  bird/cue view, help, game menu, save and quit.
- Controller mappings come from `SDL_GAMECONTROLLERCONFIG`,
  `FOO_GAMECONTROLLERDB` or `data/gamecontrollerdb.txt`. Controllers can be
  plugged in while the game runs.

## v0.1.2 - 2026-12-14

- Fixed unsafe string handling and buffer overruns throughout the game,
  plus several smaller bugs found by compiler warnings. Builds without
  warnings with `-Wall -Wextra`.

## v0.1.1 - 2026-12-14

- New CMake build.
- OpenGL ES 2.0 rendering backend (`-DFOO_GLES2=ON`) for Mali GPUs such as
  the RK3326 handhelds. It emulates the OpenGL 1.x features the game uses.
