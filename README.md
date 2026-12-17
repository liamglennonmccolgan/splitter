# Splitter

A versatile, cross-platform C++20 game engine, built to support many genres
(isometric CRPGs, real-time strategy, first-person, platformers, and more) and to
be easy to work on for both humans and LLM coding assistants.

> Status: 2D core runtime and the 3D renderer. Input, ECS, hot-reloading
> assets, 2D and 3D renderers (Vulkan, Direct3D 12, Metal, or a software
> fallback), camera rigs, audio, Lua scripting, and JSON scenes work, and a
> small platformer runs on them. Physics, navigation, and the FPS, CRPG, and
> RTS samples are next. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and roadmap.

## Building

Requirements: CMake 3.24+, Ninja, and a C++20 compiler (MSVC 2022, Clang 16+, or GCC 13+).
Dependencies (SDL3, Lua, nlohmann/json, stb, cgltf, doctest) are fetched automatically on first configure.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/apps/sandbox/splitter_sandbox
```

On Windows, run these from a "Developer PowerShell for VS 2022" so Ninja finds MSVC.
On Linux, install SDL3's system dependencies first (see `.github/workflows/ci.yml`).

## The platformer sample

```sh
./build/debug/apps/platformer/splitter_platformer
```

Arrow keys or A/D to run, Space to jump, R to restart, Escape to quit. A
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
