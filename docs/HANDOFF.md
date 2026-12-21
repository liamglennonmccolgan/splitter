# Splitter handoff

**Step 5 is complete.** PR #29 merged into `main` at `b5f6a66`, completing
both networking models and all ten game features. **Step 6 is implemented on feature branches.**
PR #31 covers buses and voice controls. The follow-ups are stacked locally
in order on `codex/audio-spatial`, `codex/audio-streaming` and
`codex/audio-reverb`. Bring each change onto current main after its
predecessor merges, especially if GitHub squash-merges the earlier PR.

Updated 2026-12-21 for whoever picks up Splitter next (Codex, another agent,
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
  repo. Keep it working when you change the build. The repository now
  tracks `AGENTS.md` and the old local copy has been backed up.

## Where the roadmap stands

1. Foundation: done.
2. Core runtime and 2D slice: done.
3. 3D and genre systems (renderer, Jolt + Box2D physics, navmesh, RTS): done.
4. Editor (ImGui) and web: done. Android drafted and deferred; iOS skipped.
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
6. **Advanced audio** is implemented on the branches listed above. See
   [Step 6](#step-6-advanced-audio) for sample and test coverage.

Alongside step 5, an `ndim` module (N-dimensional polytopes, hyperspaces,
4D cell traversal, portal rendering) was merged in PRs #18 and #20. Liam
later shelved the 4D work as a "gimmick" to focus on the core engine. Don't
propose more 4D work unless he brings it back.

## Open pull requests

| PR | Branch | State | What to do |
|----|--------|-------|------------|
| [#31 Audio buses and voice controls](https://github.com/liamglennonmccolgan/splitter/pull/31) | `codex/audio-buses` | Ready for review | Liam merges. Positional audio depends on this change. |
| #17 License notices in editor Help menu | `claude/project-thread-m93ljp` | Ready, older than recent merges | Probably needs `main` merged in. Liam hasn't decided; ask before reworking. Known gap: FreeType BDF/PCF and HarfBuzz sub-notices not included. |
| #22 Wormholes | `claude/project-thread-4mbuzn` | Draft, shelved | Leave alone. Built on #21. |
| #21 4D overworld + editor prefab placement fix | `claude/project-thread-fjadfw` | Draft | Leave alone. The prefab placement fix in it may be worth extracting later if Liam asks. |
| #9 Android port | `claude/project-thread-c2hexm` | Draft, deferred | Don't touch the branch. APKs build; on the emulator every sample starts and loads its scene but never reaches frame 120 (the loop stalls). Next debug steps if revived: per-frame logging, SDL pause/focus events blocking the loop. |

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
distance, pan, Doppler and source lifetime. On `codex/audio-streaming` the
platformer streams its music from disk in bounded pages. Headless tests
exercise Ogg Vorbis and PCM WAV, looping, seeking and refill.

The FPS fountain pad has an AudioReverbZone. Approach it and fire to hear
the transition. Lua can change the global room or adjust reverbSend on
individual voices. Tests check the impulse tail, master controls and
listener transitions between overlapping zones. These are spherical
zones with a single shared return. Streaming is local-file playback,
including packaged assets on the web. Pitch and Doppler change speed.

## Other roadmap items (not scheduled)

Liam has not set the order for the remaining work.

- Finish Android and then add iOS support.
- Build terrain, foliage and spline tools.
- Add a profiler overlay, input rebinding, localization and texture compression.
- Add GPU particles.
- Explore console support once NDA SDKs are available.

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
- UI-document tests can flake under parallel ctest. They pass on rerun.
- On Windows at `b5f6a66`, the server snapshot test failed once while
  starting its loopback host on `127.0.0.1` with an automatically assigned
  port. It passed three consecutive retries. The cause is unconfirmed.
- Screenshots of every feature live in Liam's project files (outside the
  repo). Take new ones with `--frames N --screenshot file.png`
  (`xvfb-run -a` on headless Linux).
- Liam's merge commits carry his personal email; the repo is public.
