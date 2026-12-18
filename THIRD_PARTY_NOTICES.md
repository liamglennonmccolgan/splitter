# Third-party notices

Splitter's own code, sample games, and sample assets (sprites, tiles, sounds,
music, scenes, scripts) are under the MIT license in [`LICENSE`](LICENSE).

The libraries below are not stored in this repository. CMake downloads them at
the pinned versions in `cmake/Dependencies.cmake`, and each download keeps its
own license file. They are all permissive and allow use in closed-source and
commercial games. The one file that is checked in is the Inter font.

| Component | Version | License | Linked into |
|-----------|---------|---------|-------------|
| [SDL3](https://github.com/libsdl-org/SDL) | release-3.4.22 | zlib | Engine |
| [SDL_ttf](https://github.com/libsdl-org/SDL_ttf) | release-3.2.2 | zlib | Engine |
| [FreeType](https://freetype.org) (via SDL_ttf) | SDL_ttf's submodule | FreeType License (FTL), chosen over its GPLv2 option | Engine |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) (via SDL_ttf) | SDL_ttf's submodule | "Old MIT" | Engine |
| [plutosvg](https://github.com/sammycage/plutosvg) and [plutovg](https://github.com/sammycage/plutovg) (via SDL_ttf) | SDL_ttf's submodules | MIT | Engine |
| [RmlUi](https://github.com/mikke89/RmlUi) | 6.3 | MIT | Engine |
| [nlohmann/json](https://github.com/nlohmann/json) | v3.12.0 | MIT | Engine |
| [Lua](https://www.lua.org) | v5.4.8 | MIT | Engine |
| [stb](https://github.com/nothings/stb) (stb_image, stb_vorbis) | commit 2186693 | MIT or public domain (Unlicense), your choice | Engine |
| [cgltf](https://github.com/jkuhlmann/cgltf) | v1.15 | MIT | Engine |
| [Jolt Physics](https://github.com/jrouwe/JoltPhysics) | v5.7.0 | MIT | Engine |
| [Box2D](https://github.com/erincatto/box2d) | v3.2.0 | MIT | Engine |
| [Recast & Detour](https://github.com/recastnavigation/recastnavigation) | v1.6.0 | zlib | Engine |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.93.1-docking | MIT | Editor only |
| [ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo) | commit 5b473bc | MIT | Editor only |
| [doctest](https://github.com/doctest/doctest) | v2.5.3 | MIT | Tests only |
| [Inter](https://github.com/rsms/inter) font | 4.0 | SIL Open Font License 1.1 ([`engine/assets/fonts/Inter-LICENSE.txt`](engine/assets/fonts/Inter-LICENSE.txt)) | Engine (compiled in) |

## Shipping a game made with Splitter

A released game contains the engine, so its credits or an included text file
should carry these notices. Splitter does this for you: every game has a
built-in credits screen (`game.showCredits()` from Lua, or `--credits`) that
lists the notice and full license text of everything linked into it,
including the FreeType credit line, plus the game's own credits and asset
licenses from `game.json`. `--headless --write-licenses FILE` writes the same
notices as a text file to ship beside the game. See "Credits and licenses" in
`docs/ARCHITECTURE.md`. What the notices are:

- **Splitter, and every MIT-licensed library above:** the copyright line and
  MIT text from each project's license file.
- **FreeType:** the FreeType License asks for this credit in the game's
  documentation: "Portions of this software are copyright © The FreeType
  Project (www.freetype.org). All rights reserved."
- **Inter:** keep `Inter-LICENSE.txt` with the game. The font may be bundled
  and embedded freely but not sold on its own.
- **zlib-licensed libraries (SDL3, SDL_ttf, Recast & Detour):** no credit is
  required in binaries, though it is appreciated.

The editor's libraries (Dear ImGui, ImGuizmo) and doctest are not part of a
shipped game unless the game links the editor.
