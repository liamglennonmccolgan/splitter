# Splitter: notes for coding assistants

Read `docs/ARCHITECTURE.md` before making structural changes; it records the
decisions, module order, and conventions. Update it when you change one.

## Commands

```sh
cmake --preset debug && cmake --build --preset debug   # configure + build
ctest --preset debug                                    # run all tests
./build/debug/apps/sandbox/splitter_sandbox --headless --frames 60   # smoke test
# See what a game looks like (Linux without a display: wrap in xvfb-run -a):
./build/debug/apps/platformer/splitter_platformer --frames 60 --screenshot shot.png
# See the editor (any sample with --editor, or the standalone editor):
./build/debug/apps/editor/splitter_editor --select hero --frames 60 --screenshot shot.png
python3 tools/compile_shaders.py   # after editing engine/src/render/shaders/*
# Web build (needs emsdk: source emsdk_env.sh first), tests under Node, samples in Chromium:
cmake --preset web && cmake --build --preset web && ctest --preset web
node tools/web_smoke.js build/web --screenshots shots   # needs `npm i --no-save playwright`
# Android (needs the Android SDK; set ANDROID_HOME or android/local.properties):
(cd android && ./gradlew assembleDebug)   # tools/android_smoke.sh runs them on an emulator
```

CI uses the `ci` preset, which turns warnings into errors. Build with it before pushing.

## Where things go

- New component: a plain struct in its module's `Components.hpp` (or the kit's
  header), registered in that module's `register...Components` function. Once
  registered it works in scene files and Lua with no other code.
- New Lua function: `ScriptEngine::bind("module", "name", fn)` from the module
  or game that owns the feature (see `runtime/Game.cpp`).
- Game rules for a sample belong in its `assets/` (JSON and Lua), not in C++.
- Editor features go in `engine/src/editor/`: logic in `EditorState` (headless,
  testable), UI in one panel file each. Only the editor may include Dear ImGui.
- Shaders are GLSL in `engine/src/render/shaders/`; never edit `generated/`.
  Re-run `tools/compile_shaders.py` (needs glslangValidator and spirv-cross)
  and commit the shader and its generated file together.
- Define a game's target with `splitter_add_game` (not `add_executable`), so it
  also builds as an Android library. A new sample needs a flavor in
  `android/app/build.gradle`.
- Start a game from `main()` with `splitter::runApp(std::make_unique<...>(...))`,
  never `game.run()` on a stack object: the web build needs the game on the heap.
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
