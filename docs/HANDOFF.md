# Splitter handoff

**Steps 1 to 7 are complete.** Step 7 followed the order Liam set on
2026-12-22: input rebinding (done), texture compression (done), spline tools (done),
terrain and foliage tools (done), dynamic fluid physics (done), GPU particles (done). He left other
gaps to the implementer's discretion.

**Step 8 is complete.** It followed the order Liam approved on 2026-12-23:

1. Profiler overlay (F3 or `--profile`, see [Profiling](ARCHITECTURE.md#profiling)): done.
   Its GPU times come from fences, because SDL's GPU API has no timestamp queries: switch
   `GpuTimer` over if SDL gains them.
2. Richer animation (blend spaces, layers and masks, morph targets; see
   [Skeletal animation](ARCHITECTURE.md#skeletal-animation)): done.
3. Rendering quality (MSAA, soft and lit particles, terrain textures on cliffs): done.
4. Faster scripting (number lists and tables passed straight between Lua and C++, and less
   work around each script call; see [Scripting](ARCHITECTURE.md#scripting)): done.
5. Particle effects editor (the Effect panel; see [Editor](ARCHITECTURE.md#editor)): done.
6. Localization (a file for each language, ICU messages, fonts and assets by language; see
   [Localization](ARCHITECTURE.md#localization)): done.
7. Android, then iOS. Android: done. Touch controls, an interface that scales to the screen, notches, the Back
   button, leaving and coming back, and signed releases; see [Android](ARCHITECTURE.md#android) and
   [Touch screens](ARCHITECTURE.md#touch-screens). Liam ran the FPS room on a Motorola Edge (2024):
   it worked, but slowly, most of all with liquids in view. Phones now draw 3D in "low" quality with a
   resolution that follows the frame rate (see *Quality* under
   [3D rendering](ARCHITECTURE.md#3d-rendering)), which Liam found substantially better on that phone
   (no frame times were recorded).
   iOS: done. The same samples as apps for iPhone and iPad, from an Xcode project that CMake makes;
   see [iOS](ARCHITECTURE.md#ios). The touch, scaling, suspend, and quality code is Android's. Only a
   simulator has run it: looks and speed on a real iPhone, sound, and controllers are untried.

That completes step 8. Next, Liam asked to port existing games "so we can get an idea of its
quirks" (2026-12-28). Four are done; see [Ports](#ports).

**Performance pass (2026-12-26, outside the step 8 order).** Liam asked for demanding
scenes, measured, with the slowdowns removed. The scenes are `apps/stress`; see
[Stress scenes](ARCHITECTURE.md#stress-scenes). Average (worst) ms per frame of CPU work,
headless in Debug on a 4-core cloud machine:

| Scene | Before | After |
|-------|--------|-------|
| battle | 53 (132) | 5.3 (7.2) |
| horde | 58 (64) | 2.7 (5.5) |
| demolition | 47 (196) | 5.1 (13) |
| city | 48 (87) | 3.0 (3.8) |
| flood | 46 (58) | 18 (22) |
| storm | 13 (20) | 1.5 (2.6) |
| swarm | 23 (28) | 7.3 (8.7) |

On Liam's PC (Windows, i7-13700F, RTX 5070 Ti, Debug) the battle went from 362 ms to 6, the
horde from 147 to 7, demolition from 417 to 4, the city from 118 to 6, the flood from 350 to
22, the storm from 62 to 3, the swarm from 352 to 11, the village from 14 to 5, and the FPS sample
from 13 to 4 (CPU work; before in a window, after headless). The GPU needs under 2 ms a
frame in every 3D scene, and 4x MSAA under 0.2 ms of that.

Item 4 then took the swarm's scripts from 5.5 ms to 3.7 on the cloud machine.

What is left: the flood is particle fluid and its skin, demolition is mostly Jolt itself,
and the swarm is mostly Lua. Only the 8 nearest point and spot lights are drawn, so a
city's other lamps stay dark; clustered lighting would lift that.

Updated 2026-12-26 for whoever picks up Splitter next (Codex, another agent,
or a person). It records where the project stands, what is open, what comes
next, and how the owner (Liam) likes to work. Read `AGENTS.md` for the
day-to-day rules and `docs/ARCHITECTURE.md` for the design; this file is the
state of play and the history behind it. Update it when the state changes.

## What Splitter is

A general-purpose C++20 game engine, MIT licensed, built on permissively
licensed libraries (SDL3, Jolt, Box2D, Lua 5.4, Recast/Detour, RmlUi,
SDL_ttf, Dear ImGui, cgltf, ENet, CivetWeb). Games are data: a `game.json`, JSON scenes and
prefabs, Lua scripts, RML/RCSS UI, glTF models. It runs on Windows, macOS,
Linux and the web (Emscripten). Four samples prove it: `apps/platformer`
(2D), `apps/fps`, `apps/crpg` (isometric RPG village), `apps/rts`
(240 units), plus `apps/racing` (a ported driving game with no C++), `apps/minigame` (Liam's Unity game, also without C++), `apps/fluids` (a bench for testing liquids by hand), `apps/stress` (heavy scenes for finding slowdowns), `apps/sandbox` and the standalone `apps/editor`.

The owner's north star: no fixed list of use cases. It should be as
versatile as Unity without Unity's jank, and friendly to both people and
LLMs working on it.

## How Liam likes to work

These are standing preferences, learned over many sessions. Follow them.

- **Versatility over convenient limits.** When a design choice would cap
  what games can do (physics only in 3D, static-only mesh colliders,
  single-entity prefabs), pick the more general option. He has vetoed
  limiting defaults every time they came up. When you do take a shortcut,
  say so plainly in the PR as a flagged choice he can veto.
- **The engine stays unintrusive.** No splash screen, no forced credits, no
  logo, nothing like Unity's splash. License notices are available (editor
  Help menu, `--write-licenses`), never shown in a game by default.
- **Engine functions, not demos.** For new capabilities he wants the
  building blocks; don't build a showcase game unless asked. Each feature
  still gets proven in an existing sample and a headless test.
- **Dependencies must be permissive** (MIT, BSD, zlib, Apache 2.0, OFL for
  fonts). Never GPL or LGPL. Pin exact tags, list in
  `THIRD_PARTY_NOTICES.md`, explain in ARCHITECTURE.md.
- **Save GitHub Actions minutes.** Build and test locally first. Open PRs
  as drafts while iterating; Linux and web CI run on each push. Mark ready
  for review once it passes locally, which runs Windows and macOS once (or
  add the `full-ci` label). Push as few times as you can. Nothing reruns on
  main after a merge.
- **One PR per feature, each on its own branch from `main`.** Liam merges
  PRs himself. Write PR descriptions that list what was added, how it was
  tested, screenshots where visual, and a "Flagged choices" section.
- **Plain language.** He is not a beginner; skip the hand-holding but keep
  explanations clear and in full sentences.
- **Windows dev build.** Liam uses Windows (100% scaling, D3D12 is his
  real GPU backend; CI only verifies Vulkan via lavapipe). He keeps a dev
  build in `C:\splitter`, refreshed with `.\update-dev-build.ps1`
  (pulls `main` or `-Branch <name>`, builds the debug preset with MSVC +
  Ninja, `-Test` also runs ctest). That script is local only, not in the
  repo. Keep it working when you change the build. The repository now
  tracks `AGENTS.md` and the old local copy has been backed up.

## Where the roadmap stands

1. Foundation: done.
2. Core runtime and 2D slice: done.
3. 3D and genre systems (renderer, Jolt + Box2D physics, navmesh, RTS): done.
4. Editor (ImGui) and web: done. Android and iOS came in step 8.
5. **Game features are complete.** All ten items have merged.
   1. Text and fonts (SDL_ttf + embedded Inter): merged, PR #10.
   2. Game UI (RmlUi 6.3, `UiDocument`): merged, PR #11.
   3. Prefabs and save games: merged, PR #12.
   4. Entity hierarchy and multi-entity prefabs: merged, PR #15.
   5. Skeletal animation from glTF (in-house on cgltf): merged, PR #16.
   6. Animation state machines (`*.anim.json`): merged, PR #23.
   7. PBR materials: merged, PR #24.
   8. Lighting and post-processing (HDR, bloom, SSAO, FXAA, IBL,
      point/spot shadows): merged, PR #25.
   9. Particles merged in PR #26.
   10. Networking transport, replication and two-player FPS merged in PR #28.
       Deterministic two-player RTS lockstep merged in PR #29.

Alongside step 5, an `ndim` module (N-dimensional polytopes, hyperspaces,
4D cell traversal, portal rendering) was merged in PRs #18 and #20. Liam
later shelved the 4D work as a "gimmick" to focus on the core engine. Don't
propose more 4D work unless he brings it back.

## Open pull requests

| PR | Branch | State | What to do |
|----|--------|-------|------------|
| #17 License notices in editor Help menu | `claude/project-thread-m93ljp` | Ready, conflicts with `main` | Needs `main` merged in. Liam hasn't decided; ask before reworking. Known gap: FreeType BDF/PCF and HarfBuzz sub-notices not included. |
| #22 Wormholes | `claude/project-thread-4mbuzn` | Draft, shelved | Leave alone. Built on #21. |
| #21 4D overworld + editor prefab placement fix | `claude/project-thread-fjadfw` | Draft | Leave alone. The prefab placement fix in it may be worth extracting later if Liam asks. |
| #9 Android port | `claude/project-thread-c2hexm` | Draft, superseded | The step 8 Android work contains it. Don't touch the branch; Liam can close it. |

## Networking on main

Both samples start offline. See [Networking](ARCHITECTURE.md#networking)
for launch commands, Lua bindings and protocol limits. Native clients use
ENet. Browsers join native hosts directly over WebSockets via CivetWeb.

- **FPS (PR #28, port 24560)** uses server-authoritative replication.
  The host simulates both players and the physics world. The `Replicated`
  component selects which data to synchronize.
- **RTS (PR #29, port 24561)** gives each player 120 units. Both peers
  exchange commands and compare checksums before advancing each turn.
  Online matches use integer grid movement. Offline play retains Detour
  and formation orders. A disconnect or checksum mismatch requires a restart.

Both PRs passed Windows, macOS, Linux and web CI. Headless tests cover
loopback networking and compare all 240 RTS units at unequal update rates.
Both samples were also tested with a browser client and a native host.

## Step 6 (advanced audio)

The first change adds named buses in `game.json`, live routing, per-voice
volume, stereo balance, pitch, looping, pause, mute and seeking. See
[Audio](ARCHITECTURE.md#audio) for the C++ and Lua APIs. Open the platformer
pause menu with Escape to adjust Master, Music and Effects. Pickups have
their own bus under Effects. Tests in `tests/audio/test_audio.cpp` check
sample values and Lua behavior without an audio device.

The FPS camera carries an AudioListener. Barrel explosions play at the
impact site and the pad has an attached AudioSource. Headless tests cover
distance, pan, Doppler and source lifetime. PR #33 added file-backed music
to the platformer. PR #34 added environmental
reverb, which completed the step.

## Ports

- **Kenney's Starter Kit Racing** (Godot; MIT code, CC0 assets) is `apps/racing`. The scripts are
  ports of its `vehicle.gd` and `view.gd`. `apps/racing/tools/import_starter_kit.py` turns its
  grid map and models into prefabs and a scene.
- **Cataclysm: Dark Days Ahead** (C++, turn-based) is a playable slice that reads the game's own
  JSON: a town of its houses, sight, zombies, melee, items, and saves, all in Lua with no C++. Both the game and
  the tileset are CC BY-SA 3.0, which asks that what is derived from them stays under that license, so it is **not in this
  repository**; keep it out. Liam has it as a zip. Run it with `splitter_player --assets`.
- **Cataclysm again, but the original** (2026-12-28), because Liam wanted to know how Splitter differs from
  what a mature game expects. All of its own C++ is compiled without an edit, on a platform layer
  of about 1,400 lines that answers SDL's window, event, and renderer calls and Cataclysm's sound interface
  with Splitter. Also CC BY-SA 3.0 and **not in this repository**; Liam has it as a zip.

- **Minigame** (2027-01-02), Liam's own game from Unity 6 (URP), is `apps/minigame`: a rat defends its tree from
  mushrooms. He agreed to publish it here under the MIT license. Its nine C# files became nine short Lua scripts, with no C++.
  `tools/import_minigame.py` converts the models. Changed on purpose: the game can be won (the
  original checks for it only after the rat dies), and darts that are never on screen are removed after 30
  seconds instead of never.

Added to the engine because a port needed it: `angularVelocity` on bodies, `file.glb#node` for
parts of models, `multiply`, `inverse`, `slerp`, `axisAngle`, and `between` in `math3d`,
`splitter_player`, `SpriteBatch`, `assets.json`/`text`/`list`, and `camera.toWorld`/`toScreen` in 2D.
A yaw of 180 degrees used to flip between 180 and -180 each time a scene was saved; fixed.

The original Cataclysm asked for more, now also in the engine: a loop that the program drives itself (`start`, `frame`, `pumpEvents`,
`finish`), a say in quitting (`onQuitRequested`), `Game::onDraw`, targets and partial texture
updates in `Renderer2D`, images that are clipped, mirrored upright, filtered, or overwrite what is
below, `maxTextureSize`, and sounds that fade and repeat. Later (2026-12-31), [shaders](ARCHITECTURE.md#shaders) for 2D.

Its own test suite runs against the port: all 2,423 test cases pass (without its `starting_items` and hidden
ones). They found that Splitter turned 2D pictures by almost 90 degrees instead of 90, which smeared them in the software
renderer; fixed.

Against the same build on SDL's own renderer (Release, software OpenGL, cloud machine), the pictures are
the same pixel for pixel, moving the view takes about 5% more processor time, waiting for the
player 20% more (2.1 seconds of every 10 instead of 1.7), and memory 7% more (1.94 GB instead of 1.82).

With shaders (2026-12-31) the port hands Cataclysm's own to `Renderer2D::createShader` and `setShader`. The game no longer
needs its tinted copies: tile textures went from 522 MiB to 87, and the whole program from 1.9 GiB to 1.5 on the
cloud machine. The checks that Cataclysm makes of its shaders when it starts pass, and the pictures are within 3 of
255 of those with the copies. Its softest lighting stays off, because it draws into a target of 16-bit numbers and
Splitter's have 8.

It first ran on Windows (Liam's PC, Direct3D 11, Visual Studio 2026). The only change was a function named
`CreateWindow`, which is a macro in `windows.h`. With the same content it installs to about 158 MiB, against 155 for
the official Windows build. The program is 47.1 MiB instead of 43.6.
Its profiler counted waiting for the player as work; fixed (`Application::waitProfiler`).

Where Splitter still differs from what that game expects of SDL, most important first:

- **A game's state is meant to live in Splitter's world.** Cataclysm has its own map, creatures, items,
  saves, and interface, so the ECS, scenes, prefabs, save games, Lua, hot reload, physics, and the
  editor have nothing to work with. Porting this way gives a game Splitter's platforms, not its tools.
- **The window has no interface.** Fullscreen, title, size, minimum size, displays, and the
  cursor all go through `Application::window()` to SDL.
- **Input is a set of named actions, sampled once a frame.** There is no order of events within a frame, no key
  repeat, no typed text or input method for Lua or C++. The port reads
  `onPlatformEvent` instead.
- **Text cannot be taken apart.** `TextRenderer` draws whole strings. A grid of letters needs single glyphs,
  their pixels for an atlas, and a way to ask whether a font has one, so the port uses SDL_ttf itself.
- Frames are drawn from nothing each time. A game that keeps its last picture and changes a corner of it has to
  hold a target of its own.
- Sound files are Ogg Vorbis or WAV only (SDL_mixer also reads MP3, FLAC, Opus, and tracker music), nothing tells
  a program that a sound has ended, and the mixer always runs at 48 kHz.
- There can be one `Game`, with one window, in a program.
- A program links all of Splitter: about 9 MiB of physics, Lua, interface, and 3D texture code on Windows, used or not.

Quirks that Minigame ran into, the first port of a Unity game, roughly by how much they got in the way. None is fixed:

- **The navmesh is built during the first step that needs it, and again each time a scene loads.** Nothing can be baked
  ahead, built in the background, or limited to a part of the level. Minigame's ground is 682 m across (Unity's
  default terrain, scaled down): with the default cells the game freezes for 3.5 seconds (Debug, cloud machine) at the start and at every
  retry. The sample uses 1 m cells, which takes half a second and only works because its one obstacle is a tree.
- **FBX files cannot be read**, and Unity projects are full of them. Each went through Blender, which then
  needs Unity's own conversions repeated by hand: X mirrored, left-handed to right-handed, centimeters, and a turn per prefab.
- **Some colors are sRGB and some linear, and the fields do not say which.** `MeshRenderer.color`, lights, and `ambient`
  are linear; textures, the clear color, sky colors, and the interface are sRGB. A color copied
  from a paint program, a texture, or Unity comes out far too pale.
- **`NavAgent` turns at once.** There is no turning speed (Unity's `angularSpeed`), and here it decides whether the
  rat can dodge, so the script turns the mushrooms. There is also no height offset (`baseOffset`).
- **Documents and text have no bold and no gradients.** Only regular Inter is built in, so `font-weight: bold` silently does
  nothing unless the game brings a bold font, and RCSS gradients need shaders that the interface
  does not have. The HUD is plainer than the original's.
- **An entity has one collider.** Unity stacks several on one object; here a cap and a stem are two children, each with a
  kinematic `RigidBody`, and `onContact` names the part, so scripts look for its parent.
- **A collider that moves without a `RigidBody` counts as static**, so it also rebuilds the navmesh as it goes (two mushrooms: 5.3 ms
  a step instead of 0.4). Unity's agents leave their own colliders out. Nothing warns about it.
- **No collision layers, and no way to ignore one pair** (Unity's layers and `Physics.IgnoreCollision`).
- **Capsules and cylinders only stand upright.** The dart's lies along its flight, so it is a box here.
- **A spawned prefab takes a position and nothing else.** Rotation, velocity, and values for its script (who threw
  this?) each need another call or a shared table.
- **No tags.** Names stand in for them, and counting the rocks goes through every collider in the scene.
- **No timers or coroutines** (`Invoke`, `InvokeRepeating`, `WaitForSeconds`, `Destroy(x, 2)`): six of the nine scripts count seconds.
- **Scripts cannot learn that something came into view or left it**, so darts compare `camera.toScreen` with `ui.size` each step.
- **Scripts run in no promised order, with no late update**: a camera that follows something may be a step behind it.
- `input.axis` jumps from 0 to 1 on a key, where Unity eases it over a third of a second. That is most of how the
  rat handles, so the script does it.

What went well: physics, navigation, touch controls, and the interface needed no C++, and
the colors and shadows came out close to the picture of the original that is its icon.

Quirks from the first two ports that remain, roughly by how much they got in the way:

- 3D levels made of tiles have no grid map: the race track is 154 placed prefabs, and the
  editor cannot paint them.
- Scripts cannot call each other. They share a table through `require`, which works but has to be
  discovered, and a script cannot ask for another entity's script.
- Scripts are not told how hard a contact was. `onContact` passes only the other entity, so
  impact sounds have to guess from the change in speed.
- A held key does not repeat, and there is no way to ask which letter was typed: the Cataclysm
  port binds 26 actions and times its own repeats.
- `pairs` visits keys in a different order on each run, so a world made from a seed comes out different unless
  the script sorts first. Nothing warns about it.
- Documents drop the space between two inline elements (`<span>a</span> <span>b</span>`);
  it takes a margin.
- The kits' components need C++, because a game registers them itself, so data-only games cannot use the platformer, FPS, or RTS
  kits.
- `assets.json` on a file that may not exist also logs an error. There is no `assets.exists`.
- Lua rules have no test runner: a data-only game can be smoke-tested but not unit-tested.
- 3D: textures cannot be nearest-neighbor filtered, there are no billboards, and there is no filmic
  tone mapping, so Godot scenes need their light adjusted by eye.
- Models that share a texture file each load their own copy, and each `#node` reads the
  file again. Unnoticeable at this size.
- Jolt caps spin at about 47 radians a second, which a fast, small wheel can reach.
- Volumes are linear, where Godot, Unity's mixer, and most tools use decibels.

What went well: the JSON of 4,644 items and 145 house plans loads, and the town is
built, in 2.3 seconds in Debug, a turn takes about 2 ms, and hot reload made tuning quick.

## Wishlist (unscheduled)

None of this has an order.

- Explore console support once NDA SDKs are available.

Engine items from the 2026-12-22 review of the Hypercube port (timings are
from a Release build on a cloud CPU):

- UI: tell scripts when a `UiDocument` hot-reloads. Scripts that cache what
  they last wrote otherwise leave the reloaded document showing its defaults.
- 4D shapes: split or clip edges that cross the 4D eye, which are now drawn
  straight through the shape. This applies to the `signedPerspective`
  projection, which is only in the unmerged Hypercube port.
- 4D shapes: reuse projected vertices and edges while a `HyperShape` is
  unchanged. Low value for a tesseract (about 3 microseconds per frame);
  profile first with large shapes such as the 120-cell (about 60).

Known flagged gaps left by step 5, any of which he might ask for:

- Text: `Label3D` draws over 3D (not depth-tested); no outline or shadow.
- 2D shaders: none over the finished picture, no 16-bit targets, for text components, or in UI documents; no blend mode on `SpriteShader`.
- UI: no CSS transforms, clip masks or shader effects; no HarfBuzz shaping
  inside RmlUi, so Arabic, Hebrew, and Hindi do not display properly in documents (they do in
  text components). RmlUi's `harfbuzz` sample is a font engine to start from.
- Localization: no dates, times, or currencies; layouts are not mirrored for right-to-left
  languages; no panel edits translations.
- Prefabs and saves: script state is saved only through `onSave`.
- Skeletal animation: one draw per skinned mesh (no instancing), 128-joint
  cap. Morphed and skinned parts are always one-sided. A transition that interrupts
  another starts from the newer state alone.
- State machines: parameters and layers' states aren't saved. No panel edits graphs. No
  inverse kinematics (feet on slopes, hands on objects).
- PBR: tangents derived in the shader (glTF TANGENT ignored); the software
  backend ignores texture maps.
- Texture compression: 2D-only games without `"gpu": true` unpack to RGBA8 (`SDL_Renderer`
  has no compressed formats); textures set only from Lua need a `cook.json` rule;
  HDR skies are not compressed. Verified on Vulkan; ASTC only by unpacking.
- Splines: no junctions between roads; `loop` on an open path teleports; a copy that anything
  moves, even a script that spins it, stops following its path.
- Rendering: SDL averages multisampled pixels before tone mapping, so the rims of very
  bright things rely on FXAA. Lit particles cast no shadows.
- Terrain: layers blend by
  strength alone rather than by height, edits are not sent over the network,
  foliage grows only on terrain, and it is not drawn through hyperspace portals.
- Fluids (Liam chose both free liquid and water surfaces): simulated on the CPU, not
  networked, no gas or smoke, characters do not swim by themselves, a `Water` throws up
  no spray, and the web and software renderers show liquids as an even color.
- Lighting: software and web paths get tonemapping, spot lights and sky
  light only (no point or spot shadows, bloom, SSAO).
- Particles: no sub-emitters or trails. The Effect panel edits one effect at a time, and an
  edit drops comments from its file. On the GPU, world collisions hit only what the camera sees, and 2D ones
  stay on the CPU; the web has no GPU simulation. Speed on a real GPU, and
  Direct3D 12 and Metal in a window, are unverified.
- Networking assumes trusted peers with matching assets. There is no built-in
  authentication or encryption, client prediction, rollback or RTS reconnection.
- Web: 3D uses the software renderer (SDL GPU has no WebGPU yet), no
  threads, no editor, no hot reload.

## Practical notes

- Linux build deps: install the apt packages listed in
  `.github/workflows/ci.yml` before `cmake --preset ci`.
- Shader tools: `apt install glslang-tools spirv-cross`, then
  `python3 tools/compile_shaders.py`. Regenerating unchanged shaders is
  byte-identical, so a clean diff means nothing changed.
- Changes to Markdown and `docs/` alone run no CI.
- GitHub sometimes has no free Apple Silicon machine and cancels CI's macOS or iOS job
  before it starts. Re-run it later. Don't switch it to Intel: those machines have no
  usable GPU, and the windowed check hung on one.
- Test names cannot contain `;`: CTest would split them and run nothing. CMake
  now rejects them. Temp folders are unique to each test process.
- On Windows at `b5f6a66`, the server snapshot test failed once while
  starting its loopback host on `127.0.0.1` with an automatically assigned
  port. It passed three consecutive retries. The cause is unconfirmed.
- Screenshots of every feature live in Liam's project files (outside the
  repo). Take new ones with `--frames N --screenshot file.png`
  (`xvfb-run -a` on headless Linux).
- Liam's merge commits carry his personal email; the repo is public.
