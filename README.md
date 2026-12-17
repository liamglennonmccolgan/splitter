# Splitter

A versatile, cross-platform C++20 game engine, built to support many genres
(isometric CRPGs, real-time strategy, first-person, platformers, and more) and to
be easy to work on for both humans and LLM coding assistants.

> Status: 2D core runtime, the 3D renderer, physics, and navigation. Input, ECS,
> hot-reloading assets, 2D and 3D renderers (Vulkan, Direct3D 12, Metal, or a
> software fallback), camera rigs, 2D and 3D physics (Box2D and Jolt, each with a character controller),
> navmesh pathfinding with crowds (Recast & Detour) and tilemap pathfinding,
> audio, Lua scripting, and JSON scenes work, and a small platformer, a
> first-person room, an isometric village, and a 240-unit RTS field run on
> them. The editor and more platforms are next. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and roadmap.

## Building

Requirements: CMake 3.24+, Ninja, and a C++20 compiler (MSVC 2022, Clang 16+, or GCC 13+).
Dependencies (SDL3, Lua, nlohmann/json, stb, cgltf, Jolt Physics, Box2D, Recast & Detour, doctest) are fetched automatically on first configure.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/apps/sandbox/splitter_sandbox
```

On Windows, run these from a "Developer PowerShell for VS 2022" so Ninja finds MSVC.
On Linux, install SDL3's system dependencies first (see `.github/workflows/ci.yml`).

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

Left click to walk the hero (the blue figure) anywhere in the village; a dotted
line shows the way. Q and E turn the camera, the mouse wheel zooms, G opens and
shuts the gate in the wall, R restarts, Escape quits. The hero walks around
houses and trees, prefers the long way round the mud, and steers past the
villagers, who wander on their own. With the gate shut, the far side cannot be
reached and the hero stops as close as it can; open it and the same click gets
there. There is no game-specific C++: the village is `scenes/village.json`
and the hero, villagers, and gate are Lua scripts in `apps/crpg/assets/scripts/`.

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

## The platformer sample

```sh
./build/debug/apps/platformer/splitter_platformer
```

Arrow keys or A/D to run, Space to jump (shove the brick crates around; they run
on 2D physics), R to restart, Escape to quit. A
gamepad works too. The sample is almost entirely data, all under
`apps/platformer/assets/`, and every file hot-reloads while the game runs:

| File | What to change |
|------|----------------|
| `scenes/level1.json` | The level layout (the `rows` strings are the tile map), coin positions, jump height, run speed, gravity |
| `scripts/*.lua` | Game rules: coins, the goal flag, the camera, falling off the world |
| `config/input.json` | Key and gamepad bindings |
| `textures/*.png`, `sounds/*` | Art and audio (regenerate the placeholders with `tools/make_placeholder_assets.py`) |
| `game.json` | Window title and size, start scene |

Pass `--assets DIR` to run another game folder with the same executable.

### Engine flags

Every Splitter app understands:

| Flag         | Effect                                         |
|--------------|------------------------------------------------|
| `--headless` | Run without a window (CI, tests, tooling)      |
| `--frames N` | Exit after N frames                            |
| `--screenshot FILE` | Save the last frame as a PNG (use with `--frames`) |

## Layout

```
engine/      The engine library (Splitter::Engine)
  include/splitter/<module>/   Public headers
  src/<module>/                Implementation
apps/        Sample programs (sandbox, platformer)
tests/       Unit and smoke tests (doctest), mirroring engine/ layout
cmake/       Build helpers and pinned dependencies
docs/        Design documents
```
