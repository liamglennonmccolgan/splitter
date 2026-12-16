# Splitter

A versatile, cross-platform C++20 game engine, built to support many genres
(isometric CRPGs, real-time strategy, first-person, platformers, and more) and to
be easy to work on for both humans and LLM coding assistants.

> Status: early foundation. A window opens and the main loop runs. See
> [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and roadmap.

## Building

Requirements: CMake 3.24+, Ninja, and a C++20 compiler (MSVC 2022, Clang 16+, or GCC 13+).
Dependencies (SDL3, doctest) are fetched automatically on first configure.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/apps/sandbox/splitter_sandbox
```

On Windows, run these from a "Developer PowerShell for VS 2022" so Ninja finds MSVC.
On Linux, install SDL3's system dependencies first (see `.github/workflows/ci.yml`).

### Engine flags

Every Splitter app understands:

| Flag         | Effect                                         |
|--------------|------------------------------------------------|
| `--headless` | Run without a window (CI, tests, tooling)      |
| `--frames N` | Exit after N frames                            |

## Layout

```
engine/      The engine library (Splitter::Engine)
  include/splitter/<module>/   Public headers
  src/<module>/                Implementation
apps/        Sample programs (sandbox, later genre samples)
tests/       Unit and smoke tests (doctest), mirroring engine/ layout
cmake/       Build helpers and pinned dependencies
docs/        Design documents
```
