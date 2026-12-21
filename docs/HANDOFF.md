# Splitter handoff

Written 2026-12-20 for whoever picks up Splitter next (Codex, another agent,
or a person). It records where the project stands, what is open, what comes
next, and how the owner (Liam) likes to work. Read `AGENTS.md` for the
day-to-day rules and `docs/ARCHITECTURE.md` for the design; this file is the
state of play and the history behind it. Update it when the state changes.

## What Splitter is

A general-purpose C++20 game engine, MIT licensed, built on permissively
licensed libraries (SDL3, Jolt, Box2D, Lua 5.4, Recast/Detour, RmlUi,
SDL_ttf, Dear ImGui, cgltf). Games are data: a `game.json`, JSON scenes and
prefabs, Lua scripts, RML/RCSS UI, glTF models. It runs on Windows, macOS,
Linux and the web (Emscripten). Four samples prove it: `apps/platformer`
(2D), `apps/fps`, `apps/crpg` (isometric RPG village), `apps/rts`
(240 units), plus `apps/sandbox` and the standalone `apps/editor`.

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
  repo. Keep it working when you change the build. That folder had an old,
  untracked copy of the rules saved as `AGENTS.md`; now that `AGENTS.md` is
  tracked, delete the local copy before the next update or `git merge` will
  refuse to overwrite it.

## Where the roadmap stands

1. Foundation: done.
2. Core runtime and 2D slice: done.
3. 3D and genre systems (renderer, Jolt + Box2D physics, navmesh, RTS): done.
4. Editor (ImGui) and web: done. Android drafted and deferred; iOS skipped.
5. Game features, in this order:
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
       Two-player RTS lockstep is in progress on `codex/rts-lockstep`.
       See ARCHITECTURE.md for the two launch commands and protocol limits.

Alongside step 5, an `ndim` module (N-dimensional polytopes, hyperspaces,
4D cell traversal, portal rendering) was merged in PRs #18 and #20. Liam
later shelved the 4D work as a "gimmick" to focus on the core engine. Don't
propose more 4D work unless he brings it back.

## Open pull requests

| PR | Branch | State | What to do |
|----|--------|-------|------------|
| #17 License notices in editor Help menu | `claude/project-thread-m93ljp` | Ready, older than recent merges | Probably needs `main` merged in. Liam hasn't decided; ask before reworking. Known gap: FreeType BDF/PCF and HarfBuzz sub-notices not included. |
| #22 Wormholes | `claude/project-thread-4mbuzn` | Draft, shelved | Leave alone. Built on #21. |
| #21 4D overworld + editor prefab placement fix | `claude/project-thread-fjadfw` | Draft | Leave alone. The prefab placement fix in it may be worth extracting later if Liam asks. |
| #9 Android port | `claude/project-thread-c2hexm` | Draft, deferred | Don't touch the branch. APKs build; on the emulator every sample starts and loads its scene but never reaches frame 120 (the loop stalls). Next debug steps if revived: per-frame logging, SDL pause/focus events blocking the loop. |

## In progress: networking (step 5, item 10)

Agreed plan (from the step 5 plan Liam approved):

- **Transport** behind one interface: ENet v1.3.18 (MIT) on native, WebSockets
  on the web (Emscripten's WebSocket API; the browser can't do UDP).
  Reliable and unreliable channels. Valve's GameNetworkingSockets was
  rejected (protobuf + OpenSSL, no web build).
- **Two models on top:** server-authoritative replication of chosen
  components for action games, and deterministic lockstep for the RTS.
- Expected to be two PRs: transport plus replication first, lockstep second.
- **Proven by** two-player versions of the FPS room and the RTS.
- Same rules as every feature: data-driven (which components replicate is
  declared in data, not C++), Lua bindings, headless doctest tests (a
  loopback server and client in one process works well), works on web.
- The native server accepts browsers directly via CivetWeb. FPS uses port
  24560 and RTS uses 24561 by default. The networked RTS runs an integer
  grid simulation with checksum checks each turn. Offline play retains
  Detour and formation orders. A disconnect or mismatch requires a restart.

## After step 5 (not scheduled)

From the plan, behind networking: finish Android then iOS; audio (buses,
3D positional sound, streaming, reverb); world building (terrain, foliage,
splines); tooling (profiler overlay, input rebinding, localization, texture
compression); GPU particles; consoles (need NDA SDKs). Liam picks the order.

Known flagged gaps left by step 5, any of which he might ask for:

- Text: `Label3D` draws over 3D (not depth-tested); no outline or shadow.
- UI: no CSS transforms, clip masks or shader effects; no HarfBuzz shaping
  inside RmlUi.
- Prefabs and saves: script state is saved only through `onSave`.
- Skeletal animation: one draw per skinned mesh (no instancing), 128-joint
  cap, no morph targets.
- State machines: 1D blends only (no 2D blend spaces, layers or masks);
  parameters aren't saved.
- PBR: tangents derived in the shader (glTF TANGENT ignored); the software
  backend ignores texture maps.
- Lighting: software and web paths get tonemapping, spot lights and sky
  light only (no point or spot shadows, bloom, SSAO).
- Particles: CPU only, no soft or lit particles, no sub-emitters or trails,
  no editor panel for effects.
- Web: 3D uses the software renderer (SDL GPU has no WebGPU yet), no
  threads, no editor, no hot reload.

## Practical notes

- Linux build deps: install the apt packages listed in
  `.github/workflows/ci.yml` before `cmake --preset ci`.
- Shader tools: `apt install glslang-tools spirv-cross`, then
  `python3 tools/compile_shaders.py`. Regenerating unchanged shaders is
  byte-identical, so a clean diff means nothing changed.
- Changes to Markdown and `docs/` alone run no CI.
- UI-document tests can flake under parallel ctest; they pass on rerun.
- Screenshots of every feature live in Liam's project files (outside the
  repo). Take new ones with `--frames N --screenshot file.png`
  (`xvfb-run -a` on headless Linux).
- Liam's merge commits carry his personal email; the repo is public.
