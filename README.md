# Splitter

A versatile, cross-platform C++20 game engine, built to support many genres
(isometric CRPGs, real-time strategy, first-person, platformers, and more) and to
be easy to work on for both humans and LLM coding assistants.

> Status: 2D core runtime, the 3D renderer, skeletal animation, physics, and navigation. Input, ECS,
> hot-reloading assets, 2D and 3D renderers (Vulkan, Direct3D 12, Metal, or a
> software fallback), camera rigs, 2D and 3D physics (Box2D and Jolt, each with a character controller),
> navmesh pathfinding with crowds (Recast & Detour) and tilemap pathfinding,
> audio, Lua scripting, localization, and JSON scenes work, and a small platformer, a
> first-person room, an isometric village, and a 240-unit RTS field run on
> them. A Dear ImGui editor (scene view with gizmos, hierarchy, inspector,
> assets, console, undo, play mode) attaches to any of them, and the samples
> also run in a web browser and on Android and iOS. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and roadmap.

## Building

Requirements: CMake 3.24+, Ninja, and a C++20 compiler (MSVC 2022, Clang 16+, or GCC 13+).
Dependencies (SDL3, Lua, nlohmann/json, stb, cgltf, Jolt Physics, Box2D, Recast & Detour, Dear ImGui, ImGuizmo, doctest) are fetched automatically on first configure.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/apps/sandbox/splitter_sandbox
```

On Windows, run these from a "Developer PowerShell for VS 2022" so Ninja finds MSVC.
On Linux, install SDL3's system dependencies first (see `.github/workflows/ci.yml`).

## Running in a web browser

Install [Emscripten](https://emscripten.org/docs/getting_started/downloads.html)
(the version CI uses is in `.github/workflows/ci.yml`), then:

```sh
source /path/to/emsdk/emsdk_env.sh
cmake --preset web && cmake --build --preset web
ctest --preset web                      # unit tests under Node
python3 -m http.server -d build/web/apps 8000
# open http://localhost:8000/rts/splitter_rts.html (or platformer, fps, crpg, racing, minigame, fluids)
```

Each sample is an `.html` page with its `.js`, `.wasm`, and `.data` files; copy
those four to any web host to publish it. CI builds them on every push and
uploads them as the `splitter-web` artifact. On the web, 3D uses the software
renderer for now and the editor is not included (see the "Web" section of
docs/ARCHITECTURE.md).

## Running on Android

Install the Android SDK (Android Studio does this), then open `android/` in
Android Studio, or:

```sh
cd android
./gradlew assembleDebug        # one APK per sample, in app/build/outputs/apk/
./gradlew installRtsDebug      # or installPlatformerDebug, installFpsDebug, installCrpgDebug
adb shell am start -n org.splitter.rts/org.splitter.engine.SplitterActivity --es args "--frames 600"
```

Gradle downloads the NDK it needs on first build, but not CMake: install
CMake 3.31.6 once with `sdkmanager "cmake;3.31.6"` (or Android Studio's SDK
Manager, under SDK Tools). Engine
logs appear in `adb logcat -s splitter`. Games show on-screen controls until a gamepad or
keyboard is used; to see them on a desktop, start a game with `--touch`. CI builds
the APKs and uploads them as the `splitter-android` artifact. For signed releases, see the
"Android" section of docs/ARCHITECTURE.md.

## Running on iPhone and iPad

On a Mac with Xcode and CMake:

```sh
cmake --preset ios                      # makes build/ios/Splitter.xcodeproj
cmake --build --preset ios-simulator
tools/ios_smoke.sh                      # runs every sample on an iPhone simulator
open build/ios/Splitter.xcodeproj       # pick a sample's scheme and a simulator, then Run
```

A real device needs the apps signed. Configure with your Apple developer team and an app id prefix
of your own, then pick the device in Xcode:

```sh
cmake --preset ios -DSPLITTER_IOS_TEAM=ABCDE12345 -DSPLITTER_IOS_BUNDLE_PREFIX=com.example
```

CI builds the apps too, and uploads them unsigned (`.ipa`) with pictures from the simulator as the
`splitter-ios` artifact. Without a Mac, a tool such as Sideloadly can sign one of those with an
Apple account and install it. See the "iOS" section of docs/ARCHITECTURE.md.

## Measuring speed

Press F3 in any sample (on a touch screen, touch it with four fingers at once) to see how long each system, script, and GPU pass takes, or start
it with `--profile` to get a table when it ends too. See "Profiling" in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## The editor

```sh
./build/debug/apps/editor/splitter_editor                     # the isometric RPG sample
./build/debug/apps/editor/splitter_editor --assets path/to/my/game/assets
./build/debug/apps/platformer/splitter_platformer --editor    # any sample, with its own C++
```

The editor is a tool that attaches to a running game, so it edits the game's
real scenes with the game's own components. `splitter_editor` opens games
that are only data; a game with its own C++ (the platformer, FPS, and RTS
samples) opens its editor with `--editor`.

- **Scene view**: the game drawn from an editor camera. 2D: middle or right
  drag pans, the wheel zooms. 3D: right drag orbits (add WASD/QE to fly),
  middle drag pans, the wheel zooms. Click to select; W, E, R switch the gizmo
  between move, rotate, and scale (hold Ctrl or tick Snap to snap); F frames
  the selection. Drop an image (2D) or a glTF model (3D) from Assets to place
  it, or a Lua script onto the selection to attach it.
- **Splines**: Edit > New Spline, or add a `Spline` component. Select one and
  click its points to move, lean (E), or widen (R) them; Shift+click adds a
  point on the path or at its end; Delete removes one. The inspector switches a
  point between smooth, corner, and bezier. Give an entity `SplineCopies` for a
  row of prefabs along the path, each of which can then be changed by itself.
- **Terrain**: Edit > New Terrain. With it (or one of its layers or foliage)
  selected, the inspector has brushes to raise, level, smooth, and roughen the
  ground, paint masks, and cut holes: drag in the scene, Ctrl+drag (Cmd on a
  Mac) for the opposite, Shift+drag to smooth, `[` and `]` for the size, Esc to put the brush
  away. Height maps and masks can be imported from images. The Scatter brush
  (also Edit > Scatter Prefabs) places copies of a prefab on terrain and models.
- **Liquids**: Edit > New Water makes a pool to size and place; New Liquid makes a
  block of free liquid. Both show at once and start to flow when the game plays.
- **Particle effects**: double-click a `*.particles.json` in Assets, press Edit Effect on a
  `ParticleEmitter`, or start from fire, smoke, sparks, rain, and others with Edit > New
  Particle Effect. The Effect panel has every setting, with a gradient for color and curves
  for size and speed over life: click to add a key, drag to move it, right-click to remove
  it. Changes show at once wherever the effect plays. One that only scripts spawn, such as
  an explosion, plays as a copy in the scene view; with nothing selected, a gizmo moves and
  turns it. Effects can be changed while the game plays, and stay changed on Stop.
- **Hierarchy**: every entity, filterable by name or component.
- **Inspector**: every registered component and field of the selection,
  including a game's own; Add Component, and the x on a header removes one.
  Drop an asset onto a text field to fill in its path.
- **Assets**: the game's folder. Double-click a scene or a particle effect to open it, any other
  file to open it in its usual program; hover an image to preview it.
- **Console**: the log, filterable by level.
- **Play / Pause / Step / Stop** (Ctrl+P) run the game on a copy of the scene;
  Stop puts the edited scene back. Click the scene to give the game the
  keyboard; Shift+Esc frees a captured mouse.
- **Undo / Redo** (Ctrl+Z, Ctrl+Y) cover every change, including changes made
  to the scene file by another program while the editor is open.
- **Save** (Ctrl+S) writes canonical scene JSON, the same format a person or
  an LLM edits by hand.

`--select NAME`, `--effect PATH`, and `--play` open the editor in a known state, which with
`--screenshot` lets a person or a coding assistant see a view of the editor
without clicking: `splitter_editor --select hero --frames 60 --screenshot shot.png`.

## The RTS sample

```sh
./build/debug/apps/rts/splitter_rts
```

Two squads of 120 units. Drag a box with the left mouse button (or click a
unit) to select, hold Shift to add to the selection, and right-click the
ground to send the selection there in formation; Space stops them. WASD or the
arrow keys and the screen edges pan, Q and E turn, the wheel zooms, R
restarts, Escape quits. Units find their way around the ridge and the rocks
and steer around each other. The field is `scenes/field.json`, and spawning,
selection, and orders are one Lua script, `scripts/commander.lua`, on top of
the C++ RTS kit (`kits/rts`).

## The isometric RPG sample

```sh
./build/debug/apps/crpg/splitter_crpg
```

Left click to walk the hero (the blue robot) anywhere in the village; a dotted
line shows the way. Q and E turn the camera, the mouse wheel zooms, F waves, G opens and
shuts the gate in the wall, R restarts, Escape quits. The hero and villagers are
one skinned glTF model, animated by a state machine (`anims/robot.anim.json`) that walks or
idles by how fast each one moves, with layers for waving on the way and for blinking. The hero walks around
houses and trees, prefers the long way round the mud, and steers past the
villagers, who wander on their own. With the gate shut, the far side cannot be
reached and the hero stops as close as it can; open it and the same click gets
there. There is no game-specific C++: the village is `scenes/village.json`
and the hero, villagers, and gate are Lua scripts in `apps/crpg/assets/scripts/`.
Houses and trees are prefabs made of parts (`prefabs/house.json` has walls, a
roof, and a door as children); the scene places them and overrides only the
sizes that differ.

## The stress scenes

```sh
./build/debug/apps/stress/splitter_stress --scene battle --profile
```

Seven scenes that ask a lot of the engine, for finding what is slow: `battle` (1,500
soldiers), `horde` (animated characters), `demolition` (crates and wrecking
balls), `city` (thousands of props and lamps), `flood` (liquids), `storm` (particles),
and `swarm` (2D). `--scale 2` doubles everything. See
[Stress scenes](docs/ARCHITECTURE.md#stress-scenes).

## The fluid bench

```sh
./build/debug/apps/fluids/splitter_fluids
```

For trying out liquids by hand: a glass tank of free liquid (`Fluid`) beside a pool
with one surface (`Water`). Pick what the left mouse button does with the buttons or
keys 1 to 6: press a ball in, stir, blast, pour, drain, or drop things. Solid things
can be dragged with any tool but Drain. G breaks the tank's dam, T rocks the tank, L changes its
liquid (water, oil, honey, slime), B raises the pool's bed, V adds swell, N slows time,
Space pauses, R starts over, and Escape quits. Right-drag looks around and the wheel
zooms. The panel shows each liquid's volume, heights, and speeds, and how much has been
lost or gained, which should stay at 0. It is all data under `apps/fluids/assets/`.

## The FPS sample

```sh
./build/debug/apps/fps/splitter_fps
```

WASD to move, mouse to look, Shift to sprint, Space to jump, left click to
shoot (shots shove crates and balls), Escape to free the mouse, R to restart,
Q to quit. Climb the stairs and ramp, ride the orange platform, and step on the
blue pad. Like the platformer, it is data under `apps/fps/assets/`: the room
is `scenes/room.json`, and shooting, the crosshair, the moving platform, and
the pad are short Lua scripts in `scripts/`.

## The racing sample

```sh
./build/debug/apps/racing/splitter_racing
```

Kenney's [Starter Kit Racing](https://github.com/KenneyNL/Starter-Kit-Racing), ported from Godot.
WASD, the arrow keys, or a gamepad drive the truck; Escape quits. It has no C++ of its own: it is
`apps/racing/assets/` and the generic player.

## Minigame

```sh
./build/debug/apps/minigame/splitter_minigame
```

A game that Liam Glennon McColgan made with Unity, ported: a rat defends its tree from mushrooms. W and
S run, A and D turn, Space throws a rock that was picked up, R tries again, and Escape quits. A gamepad
works too. Like the racing sample it has no C++ of its own, only `apps/minigame/assets/`. Its
models come from the Unity project through `apps/minigame/tools/import_minigame.py`.

## Games without C++

```sh
./build/debug/apps/player/splitter_player --assets path/to/game
```

runs any folder with a `game.json`, and `--editor` edits it. To give a game to somebody, put the player
(named as you like) beside a folder named `assets`.

## The platformer sample

```sh
./build/debug/apps/platformer/splitter_platformer
```

Arrow keys or A/D to run, Space to jump (shove the brick crates around; they run
on 2D physics), R to restart, Escape for the pause menu (save and load are in
it), F5 to quick-save, F9 to quick-load. A
gamepad works too. The sample is almost entirely data, all under
`apps/platformer/assets/`, and every file hot-reloads while the game runs:

| File | What to change |
|------|----------------|
| `prefabs/coin.json` | What every coin is; the level only places them |
| `scenes/level1.json` | The level layout (the `rows` strings are the tile map), coin positions, jump height, run speed, gravity |
| `scripts/*.lua` | Game rules: coins, the coin counter (`hud.lua`), the pause menu (`menu.lua`), the goal flag, the camera, falling off the world |
| `ui/menu.rml`, `ui/menu.rcss` | The pause menu's layout and look (HTML/CSS-like; see "Game UI" in docs/ARCHITECTURE.md) |
| `config/input.json` | Key and gamepad bindings |
| `textures/*.png`, `sounds/*` | Art and audio (regenerate the placeholders with `tools/make_placeholder_assets.py`) |
| `game.json` | Window title and size, start scene |

The coin counter and the sign at the start are `ScreenText` and `Text` components
in the scene file; any TTF or OTF font dropped into the assets folder can be used
by setting their `font` field.

Pass `--assets DIR` to run another game folder with the same executable.

### Compressing textures for release

```sh
./build/release/apps/cook/splitter_cook path/to/game/assets path/to/cooked
```

This copies the assets folder with its 3D textures compressed, including those
inside glTF models, so they take a quarter of the GPU memory or less. Ship the
copy and keep editing the original; running it again redoes only what changed.
Sprites and UI images stay as they are unless a `cook.json` in the assets
folder asks for more (see "Compressed textures" in docs/ARCHITECTURE.md).

### Engine flags

Every Splitter app understands:

| Flag         | Effect                                         |
|--------------|------------------------------------------------|
| `--headless` | Run without a window (CI, tests, tooling)      |
| `--frames N` | Exit after N frames                            |
| `--screenshot FILE` | Save the last frame as a PNG (use with `--frames`) |
| `--editor`   | Open the game in the editor (samples; see above) |

## Layout

```
engine/      The engine library (Splitter::Engine) and the editor (Splitter::Editor)
  include/splitter/<module>/   Public headers
  src/<module>/                Implementation
apps/        Sample programs (sandbox, platformer, fps, crpg, rts, racing, minigame, fluids), the player, the editor, and splitter_cook
tests/       Unit and smoke tests (doctest), mirroring engine/ layout
cmake/       Build helpers and pinned dependencies
docs/        Design documents
```

## License

Splitter is released under the [MIT license](LICENSE). It builds on
permissively licensed libraries listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), which also says which
notices a shipped game should carry.
