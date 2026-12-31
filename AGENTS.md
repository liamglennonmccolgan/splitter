# Splitter: notes for coding assistants

Read `docs/ARCHITECTURE.md` before making structural changes; it records the
decisions, module order, and conventions. Update it when you change one.

Read `docs/HANDOFF.md` when you pick up work: it records where the project
stands, what is open, what comes next, and how the owner likes to work.

This file is read by Codex and other agents directly, and by Claude Code
through `CLAUDE.md` (which imports it). Edit this file, not `CLAUDE.md`.

## Commands

```sh
cmake --preset debug && cmake --build --preset debug   # configure + build
ctest --preset debug                                    # run all tests
./build/debug/apps/sandbox/splitter_sandbox --headless --frames 60   # smoke test
# See what a game looks like (Linux without a display: wrap in xvfb-run -a):
./build/debug/apps/platformer/splitter_platformer --frames 60 --screenshot shot.png
# Any folder with a game.json, with nothing to compile:
./build/debug/apps/player/splitter_player --assets path/to/game --frames 60 --screenshot shot.png
# See the editor (any sample with --editor, or the standalone editor):
./build/debug/apps/editor/splitter_editor --select hero --frames 60 --screenshot shot.png
# ... with a terrain brush in hand: --select ground --brush paint
# ... with a particle effect open and playing: --effect effects/rain.particles.json
python3 tools/compile_shaders.py   # after editing engine/src/render/shaders/*
# A game in another language (en-XA is stretched, accented English), and what is untranslated:
./build/debug/apps/platformer/splitter_platformer --language fr --frames 60 --screenshot shot.png
./build/debug/apps/editor/splitter_editor --assets apps/platformer/assets --check-translations
# Compress a game's textures for release, then run the result:
./build/debug/apps/cook/splitter_cook apps/fps/assets build/fps-cooked
./build/debug/apps/fps/splitter_fps --assets build/fps-cooked
# Where the time goes, per system and GPU pass (F3 shows it live):
./build/debug/apps/crpg/splitter_crpg --profile --frames 300
# Heavy scenes for finding slowdowns: battle, horde, demolition, city, flood, storm, swarm:
./build/debug/apps/stress/splitter_stress --scene battle --profile --frames 300
# A game as on a phone: on-screen controls, with the mouse as a finger:
./build/debug/apps/fps/splitter_fps --touch
# Android (needs the Android SDK; set ANDROID_HOME or android/local.properties):
(cd android && ./gradlew assembleDebug -PsplitterAbis=x86_64)   # then tools/android_smoke.sh on an emulator
# iOS (needs a Mac with Xcode; elsewhere, run the CI workflow with only = ios):
cmake --preset ios && cmake --build --preset ios-simulator && tools/ios_smoke.sh
# Web build (needs emsdk: source emsdk_env.sh first), tests under Node, samples in Chromium:
cmake --preset web && cmake --build --preset web && ctest --preset web
node tools/web_smoke.js build/web --screenshots shots   # needs `npm i --no-save playwright`
```

CI uses the `ci` preset, which turns warnings into errors. Build with it before pushing.

Actions minutes are limited, so build and test locally first and push as few
times as you can. Pull request pushes run Linux and web only. Windows, macOS, Android,
and iOS run once when a pull request is marked ready for review (or with the `full-ci`
label), so open pull requests as drafts while iterating and mark them ready
when they pass locally. Nothing reruns on main after a merge.

## Where things go

- New component: a plain struct in its module's `Components.hpp` (or the kit's
  header), registered in that module's `register...Components` function. Once
  registered it works in scene files and Lua with no other code.
- A game that is only data needs no target: run its folder with `splitter_player --assets DIR`.
  In the repository, build `apps/player/main.cpp` with the game's assets, as `apps/racing` does.
- Many pictures from one texture (roguelike maps, crowds, bullets) are one `SpriteBatch`, not an
  entity each. A game's own tables (items, monsters, levels) are JSON read with `assets.json`.
- C++ that draws in 2D overrides `Game::onDraw`; what is drawn seldom or kept between frames goes into a
  target (`Renderer2D::createTarget`). A program with its own main loop uses `start`, `frame`, and
  `pumpEvents`, never a copy of `run`.
- A part of a model that moves by itself (a wheel, a turret) is a child entity whose mesh is
  `"file.glb#node"`; don't split the file.
- Code ported from other games keeps its license file beside it. Share-alike or non-commercial
  games stay out of this repository.
- New Lua function: `ScriptEngine::bind("module", "name", fn)` from the module
  or game that owns the feature (see `runtime/Game.cpp`). Take and return lists and
  tables with `numbers`, `strings`, `pushList`, and `pushTable`, not `json` and
  `pushJson`, which are a hundred times slower and meant for saved or sent text.
- Game rules for a sample belong in its `assets/` (JSON and Lua), not in C++.
- Text goes through `TextRenderer` (`render/Text.hpp`), or the `Text`, `ScreenText`,
  and `Label3D` components; never call SDL_ttf from elsewhere.
- Anything placed more than once (enemies, pickups, props) is a prefab in a
  game's `prefabs/` folder, placed in scenes with a `Prefab` component.
- Things made of parts are parents with children (`World::setParent`, nested
  `"children"` in files). Systems keep reading `Transform2D`/`Transform3D`,
  which is always the world transform; never add parent logic to a system.
- Surface looks are PBR materials: glTF materials in the model file, or
  `MeshRenderer` fields (`metallic`, `roughness`, `emissive`, `normalMap`,
  `metallicRoughnessMap`, `occlusionMap`, `emissiveMap`, `uvScale`). Don't fake
  shininess or glow with extra lights or textures baked with lighting.
- Check in PNG or JPEG textures, never `.ktx2`: `splitter_cook` makes those for
  release. Read images with `AssetManager::readImage` and `loadImage`, so
  cooked games work too.
- Flashes, outlines, dissolves, glints, and palettes in 2D are a shader: a `.frag` file in a game's `shaders/` folder with
  a `vec4 shade()`, named by a `SpriteShader`, and changed with `shader.set` from Lua. Don't swap in recolored copies of
  pictures. The game needs `"gpu": true`. How it is written is in ARCHITECTURE.md ("Shaders"); it must work in both
  GLSL 4.5 and GLSL ES 3.0 (write `1.0`, not `1`, for floats).
- Scene lighting and the final look are components: `DirectionalLight`,
  `PointLight`, `SpotLight` (each with `shadows`), `Environment` (`sky`:
  "color", "gradient", or "image" for image-based lighting), and `PostProcess`
  (exposure, tone mapping, bloom, ambient occlusion, `msaa`, FXAA). Render
  passes go in `GpuBackend3D.cpp` as full-screen shaders.
- Animated characters are glTF models with skins and clips, played by an
  `Animator` (`anim.play` in Lua), or by an `AnimationStateMachine` running a
  `*.anim.json` graph (`anim.set`/`anim.trigger` from Lua) once there are more
  than a couple of clips. Moving in all directions is a state with two `blendBy`
  parameters; doing two things at once (run and aim, walk and wave, blink) is a
  layer, not a combined clip. Faces are morph targets (`MorphTargets`,
  `anim.morph`). Things held or worn are child entities with a
  `BoneAttachment`. Don't move bones or pick clips by hand each frame.
- Sparks, smoke, dust, rain, explosions, and other effects are particle
  effects: a `*.particles.json` file in a game's `effects/` folder, played by a
  `ParticleEmitter` component or once with `particles.spawn(effect, position,
  normal)` from Lua. Don't animate many small entities with scripts. Effects with
  many thousands (rain, snow, swarms) add `"simulation": "gpu"`. Smoke, dust, and
  splashes add `"lighting": 1`, so that lights and shadows reach them. The CPU and GPU
  simulations follow the same rules: change `Particles.cpp` and `particle_*.comp` together.
  A new effect setting also goes into `ParticleFile.cpp` and the editor's `EffectPanel.cpp`.
- Anything that follows a path (roads, fences, rails, rivers, moving platforms,
  patrols, camera moves) uses a `Spline`: `SplineFollower` moves an entity along
  it, `SplineMesh` (3D) and `SplineShape2D` build geometry on it, `SplineCopies`
  keeps a row of prefabs on it, and colliders take its shape. Don't place path pieces by hand or script waypoints. One
  prefab can be laid along a different path each time by giving its `Spline`
  points where it is placed (the village's `prefabs/fence.json`).
- Outdoor ground is a `Terrain` (a `*.terrain.json` file in a game's `terrain/`
  folder) with child `TerrainLayer`s for its materials and `Foliage` for grass,
  stones, and forests; roads and riverbeds shape it with `SplineTerrain`. Don't
  model ground as a mesh, paint paths into textures, or place grass as entities.
  Ask about it with `terrain.at` in Lua or `terrainAt` in C++.
- Liquids are a `Water` (pools, rivers, seas: one surface with waves and currents) or
  a `Fluid` (particles that pour and splash), with a `LiquidSurface` for the look,
  `FluidSource`s and `FluidDrain`s to fill and empty them. Floating comes from a
  body's mass. React in `onFluidEnter`/`onFluidExit`, ask with `fluid.at`. Don't fake
  water with see-through planes, triggers, or upward forces.
- What a 3D scene asks for is capped by `Quality3D` (`"quality"` and `"phoneQuality"` in
  `game.json`), and phones use "low". A costly new effect gets a cheaper form or an off switch
  there. Try it with `--quality low`. Ending and resuming the scene's render pass is what costs
  phones most.
- New systems and slow steps get a `ProfileScope` (`core/Profiler.hpp`), and new render
  passes a `passDone` in `GpuBackend3D.cpp`, so that the profiler shows them.
- Code that runs per particle, bone, agent, or draw goes in `engine/optimized/CMakeLists.txt`,
  which is optimized in Debug too. A mesh that changes every frame uses
  `Renderer3D::updateMesh`, never a new mesh. Try the `apps/stress` scenes before and
  after a change to such code.
- Text that players read has a key and lives in a game's `locales/<code>.json`, not in scenes,
  documents, or scripts: `key` on text components, `loc="..."` in UI documents, `loc.text` in Lua
  (and `onLanguage` to set it again). Counts are `{n, plural, ...}` messages; never build
  sentences from pieces. A new text goes into every language the game has.
- Menus and HUDs with layout or buttons are UI documents (`.rml` + `.rcss` in a
  game's assets, shown by a `UiDocument` component); only `engine/src/ui/` may
  include RmlUi. Script reactions go in the entity's `onUi(event)`.
- Games read named actions, never raw keys, so players can rebind them. Controls
  menus use Lua's `input.capture` and `input.setBindings` (see the platformer's
  `scripts/controls.lua`).
- On-screen controls for touch are `TouchButton`, `TouchStick`, and `TouchLook` entities that
  press named actions; a new sample or action gets them too. Try them with `--touch`.
- Sizes of interfaces are in interface pixels (`Game::uiSize()`, `ui.size()`, `dp` in style
  sheets), never in pixels of the screen, which are tiny on phones. C++ that draws on the
  screen multiplies by `uiScale()`.
- Define a game's target with `splitter_add_game` (not `add_executable`), so that it also
  builds as an Android library and an iOS app, and give it its assets with `splitter_game_assets`.
  Add it to `samples` in `android/app/build.gradle`.
- Editor features go in `engine/src/editor/`: logic in `EditorState` (headless,
  testable), UI in one panel file each. Only the editor may include Dear ImGui.
- Shaders are GLSL in `engine/src/render/shaders/`; never edit `generated/`.
  Re-run `tools/compile_shaders.py` (needs glslangValidator and spirv-cross)
  and commit the shader and its generated file together.
- Start a game from `main()` with `splitter::runApp(std::make_unique<...>(...))`,
  never `game.run()` on a stack object: the web build needs the game on the heap.
- Geometry of more than three dimensions goes through `engine/include/splitter/ndim/`
  (`Polytope`, `HyperSpace`); games use the `HyperShape`, `HyperStructure`, and
  `HyperBody` components and Lua's `ndim` table rather than their own 4D math.
- A shader that needs the scene's depth reads `sampledDepth()` in `GpuBackend3D.cpp`,
  never `m_depth`: that one is multisampled by default. Anything new that is drawn in the
  scene pass needs its pipeline in `ScenePipelines`, one for each sample count.
- If you change a sample scene by hand, keep it canonical: the
  `test_platformer_sample` test fails otherwise and writes the canonical file
  into the build folder for you to copy.

## Rules

- C++20. Follow `.clang-format`. Keep the warning set in `cmake/CompilerWarnings.cmake` clean.
- Add new engine source files to `engine/CMakeLists.txt` and tests to `tests/CMakeLists.txt`.
- Pin every new dependency to an exact tag in `cmake/Dependencies.cmake`, and note why in ARCHITECTURE.md.
- New dependencies must be permissively licensed (MIT, BSD, zlib, Apache 2.0, or
  similar; never GPL or LGPL). Add each one to `THIRD_PARTY_NOTICES.md`.
- Public headers (`engine/include/`) must not include SDL or other third-party headers.
- New features need a doctest test that runs headless.
- Measure speed in the `debug` preset, not only in optimized builds: that is what the
  owner plays. Compare the slowest sample with and without the feature, using `--profile`.
- Prefer plain-text data (JSON) over binary formats for anything a person or tool may edit.
