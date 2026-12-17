# Splitter: notes for coding assistants

Read `docs/ARCHITECTURE.md` before making structural changes; it records the
decisions, module order, and conventions. Update it when you change one.

## Commands

```sh
cmake --preset debug && cmake --build --preset debug   # configure + build
ctest --preset debug                                    # run all tests
./build/debug/apps/sandbox/splitter_sandbox --headless --frames 60   # smoke test
```

CI uses the `ci` preset, which turns warnings into errors. Build with it before pushing.

## Where things go

- New component: a plain struct in its module's `Components.hpp` (or the kit's
  header), registered in that module's `register...Components` function. Once
  registered it works in scene files and Lua with no other code.
- New Lua function: `ScriptEngine::bind("module", "name", fn)` from the module
  or game that owns the feature (see `runtime/Game.cpp`).
- Game rules for a sample belong in its `assets/` (JSON and Lua), not in C++.
- If you change a sample scene by hand, keep it canonical: the
  `test_platformer_sample` test fails otherwise and writes the canonical file
  into the build folder for you to copy.

## Rules

- C++20. Follow `.clang-format`. Keep the warning set in `cmake/CompilerWarnings.cmake` clean.
- Add new engine source files to `engine/CMakeLists.txt` and tests to `tests/CMakeLists.txt`.
- Pin every new dependency to an exact tag in `cmake/Dependencies.cmake`, and note why in ARCHITECTURE.md.
- Public headers (`engine/include/`) must not include SDL or other third-party headers.
- New features need a doctest test that runs headless.
- Prefer plain-text data (JSON) over binary formats for anything a person or tool may edit.
