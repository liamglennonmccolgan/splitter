# Splitter handoff for Claude

**Update, 2026-12-22:** the reverb work is on GitHub as draft
[PR #34](https://github.com/liamglennonmccolgan/splitter/pull/34), rebuilt
and tested on Linux and web. What remains is a listening check, marking it
ready (which runs Windows and macOS) and Liam's merge. The steps under
"Finish Step 6" are kept for reference; steps 3 to 5 are otherwise done.
Liam merges PRs himself.

## Where to start

Splitter is a C++20 game engine with JSON scenes, Lua game logic and an
editor. It targets Windows, macOS, Linux and the web. Work in
`C:\splitter` using PowerShell. Read [AGENTS.md](../AGENTS.md) for project
rules, [ARCHITECTURE.md](ARCHITECTURE.md#audio) for the mixer design and
[HANDOFF.md](HANDOFF.md) for the wider roadmap and deferred work.

### Snapshot on 2026-12-21, local time

| Location | Verified state |
|---|---|
| [GitHub main](https://github.com/liamglennonmccolgan/splitter/commit/7db1d05a4845122813f90b517d7e84cea12d3e58) | `7db1d05` includes merged [PR #33](https://github.com/liamglennonmccolgan/splitter/pull/33). |
| Local main and Debug build | `fa296d5` includes PR #32. All 267 Debug tests passed there. The local checkout still needs the streaming merge. |
| `codex/audio-streaming` | `18d06fe` is the feature commit already merged through #33. |
| `codex/audio-reverb` | `4e86fd8` follows `18d06fe`. Pushed on 2026-12-22 with one docs commit on top, as draft PR #34. The local branch lacks that docs commit. |
| Local files | Preserve the untracked `shots/` directory, the local build helper and both handoff documents. |

## What works

- **Steps 1–5 are merged.** Networking includes a server-authoritative
  two-player FPS and deterministic two-player RTS lockstep. The four
  samples are the platformer, FPS, CRPG and RTS.
- **[PR #31](https://github.com/liamglennonmccolgan/splitter/pull/31)**
  added hierarchical audio buses, routing and per-voice controls. Escape
  opens the platformer's Master, Music and Effects sliders.
- **[PR #32](https://github.com/liamglennonmccolgan/splitter/pull/32)**
  added listeners, positional sources, distance attenuation and Doppler.
  In the FPS, the camera listens, barrel explosions play at their positions
  and the trigger pad emits its chime.
- **[PR #33](https://github.com/liamglennonmccolgan/splitter/pull/33)**
  added `audio.stream` and `Mixer::playStream` for mono or stereo Ogg
  Vorbis and 16-bit PCM WAV. The game thread refills three 8,192-frame
  pages per stream. Custom hosts must call `Mixer::pumpStreams()` every
  frame. Underflow holds the cursor and outputs silence until refill.
  Web assets still ship in the initial download.

All three PRs passed Windows, macOS, Linux and web CI. For #33, GitHub
cancelled the first macOS job before any steps ran. Retrying that job
alone [passed](https://github.com/liamglennonmccolgan/splitter/actions/runs/50934618570).
Local streaming checks passed 269 Windows CI tests and 241 web tests.
Headless Edge measured music through two loop boundaries and confirmed
that the mixer sliders muted and restored the expected signals.

## Finish Step 6

1. **Inspect the checkout.** The commands below are read-only. Check for
   newer work before treating the snapshot as current.

   ```powershell
   Set-Location C:\splitter
   git status -sb
   git branch -vv --list main 'codex/audio-*'
   git show --stat 4e86fd8
   git diff codex/audio-streaming..codex/audio-reverb -- docs/HANDOFF.md
   ```

2. **Preserve the documents before updating main.** The local helper
   refuses tracked edits. If the handoff edits are still uncommitted,
   save both files together on a dedicated docs branch before updating.
   Keep unrelated files out of the commit. From a clean checkout run
   `.\update-dev-build.ps1 -Test` to refresh main and Debug. Confirm the
   resulting commit includes #33.

3. **Check the reverb diff against current main.** Run
   `git log --oneline main..codex/audio-reverb` and
   `git diff --stat main...codex/audio-reverb`. Expect one reverb commit.
   If working from a different clone, obtain the local branch from Liam
   before proceeding. Keep the original branch intact. Reconcile the
   handoff text when preparing the PR. The old reverb commit lists #31
   as open and streaming as local. Retain the fluid physics wishlist item.

4. **Verify the feature.** On the reverb branch, inspect
   `engine/src/audio/Audio.cpp`, `engine/src/audio/Components.cpp`,
   `engine/src/runtime/GameAudio.cpp`, `apps/fps/assets/scripts/pad.lua`
   and `tests/audio/test_audio.cpp`. Run these commands from the repo root
   in an x64 Visual Studio Developer PowerShell with Ninja available.
   The web commands also need an activated Emscripten SDK and Node.

   ```powershell
   git switch codex/audio-reverb
   cmake --preset ci
   cmake --build --preset ci
   ctest --preset ci --output-on-failure
   cmake --preset web
   cmake --build --preset web
   ctest --preset web --output-on-failure
   .\build\ci\apps\fps\splitter_fps.exe
   ```

   In the FPS room, fire at spawn, strafe right with D to the fountain
   pad and fire again. Listen for a longer tail near the pad and a fade
   as you leave. Check that the chime still plays. The original local
   branch passed 271 tests in each of Windows Debug and CI, plus 243 web
   tests. Headless Edge measured a tail after the 0.18-second shot ended.
   These are previous local results. Recheck after integration.

5. **Prepare one draft PR for reverb when authorized.** Include verification
   and a “Flagged choices” section. There is one shared stereo return,
   off by default. Spherical zones blend with the global room by listener
   distance. Overlaps select highest priority, then strongest weight, then
   lowest entity index. Set `reverbSend = 0` for dry voices. Master mute
   silences tails, pause freezes them and stop-all clears them.

   Draft pushes run Linux and web. Marking ready runs Windows and macOS
   as well. Minimize pushes, investigate failing logs and leave merging
   to Liam. Update the roadmap to show Step 6 complete after reverb merges.

## Wishlist

Liam requested **dynamic fluid physics support**. It is unscheduled.
The dimensionality, interaction with rigid bodies, performance budget,
platform coverage and solver are open decisions. Keep this separate from
the reverb PR. See the [full wishlist](HANDOFF.md#wishlist-unscheduled).

Leave the deferred Android and 4D branches alone unless Liam reopens
them. Follow the existing conventions for future engine features. Expose
controls to Lua, demonstrate them in an existing sample, add headless
doctests and document the design. Keep dependencies permissively licensed
and pinned.
