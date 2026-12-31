# Third-party notices

Splitter's own code, sample games, and sample assets (sprites, tiles, sounds,
music, scenes, scripts) are under the MIT license in [`LICENSE`](LICENSE). The racing sample is
ported from [Starter Kit Racing](https://github.com/KenneyNL/Starter-Kit-Racing), copyright (c)
2023 Kenney: its code is MIT ([`apps/racing/LICENSE-starter-kit.txt`](apps/racing/LICENSE-starter-kit.txt)),
and its models, sprites, and sounds are CC0.

The libraries below are not stored in this repository. CMake downloads them at
the pinned versions in `cmake/Dependencies.cmake`, and each download keeps its
own license file. They are all permissive and allow use in closed-source and
commercial games. Checked in are the Inter font and a table made from Unicode's CLDR.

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
| [stb](https://github.com/nothings/stb) (stb_image, stb_image_write, stb_vorbis) | commit 2186693 | MIT or public domain (Unlicense), your choice | Engine |
| [cgltf](https://github.com/jkuhlmann/cgltf) | v1.15 | MIT | Engine |
| [Basis Universal](https://github.com/BinomialLLC/basis_universal) | v2_1_0r | Apache 2.0 | Engine (transcoder); `splitter_cook` only (encoder) |
| [Zstandard](https://github.com/facebook/zstd) (via Basis Universal) | Basis Universal's copy | BSD 3-Clause | Engine |
| [glslang](https://github.com/KhronosGroup/glslang) | vulkan-sdk-1.4.370.0 | BSD 3-Clause, BSD 2-Clause, MIT, Apache 2.0; its generated parser is GPL 3 with the Bison exception (see below) | Engine, except on the web |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | vulkan-sdk-1.4.370.0 | Apache 2.0 or MIT, your choice | Engine, on Windows and Apple's systems |
| [Jolt Physics](https://github.com/jrouwe/JoltPhysics) | v5.7.0 | MIT | Engine |
| [Box2D](https://github.com/erincatto/box2d) | v3.2.0 | MIT | Engine |
| [Recast & Detour](https://github.com/recastnavigation/recastnavigation) | v1.6.0 | zlib | Engine |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.93.1-docking | MIT | Editor only |
| [ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo) | commit 5b473bc | MIT | Editor only |
| [doctest](https://github.com/doctest/doctest) | v2.5.3 | MIT | Tests only |
| [Inter](https://github.com/rsms/inter) font | 4.0 | SIL Open Font License 1.1 ([`engine/assets/fonts/Inter-LICENSE.txt`](engine/assets/fonts/Inter-LICENSE.txt)) | Engine (compiled in) |
| [Unicode CLDR](https://cldr.unicode.org) data | 49.1.0 | Unicode License v3 ([`engine/src/loc/generated/UNICODE-LICENSE.txt`](engine/src/loc/generated/UNICODE-LICENSE.txt)) | Engine (compiled in) |

**glslang's parser** is written by GNU Bison, which puts some of its own code into what it generates. That code is
under the GPL with a [special exception](https://www.gnu.org/software/bison/manual/html_node/Conditions.html): a
program that contains a Bison parser may be distributed under any terms, as long as it is not itself a parser generator. So
it asks nothing of a game, open or closed.

## Shipping a game made with Splitter

A released game contains the engine, so its credits or an included text file
should carry these notices:

- **Splitter, and every MIT-licensed library above:** the copyright line and
  MIT text from each project's license file.
- **Basis Universal:** a copy of the Apache License 2.0 (`LICENSE` in its
  repository).
- **glslang:** its `LICENSE.txt`, which holds the BSD, MIT, and Apache texts. **SPIRV-Cross:** its MIT text.
- **Zstandard:** its copyright line and BSD license text (`zstd/LICENSE` in the
  Basis Universal repository).
- **FreeType:** the FreeType License asks for this credit in the game's
  documentation: "Portions of this software are copyright © The FreeType
  Project (www.freetype.org). All rights reserved."
- **Inter:** keep `Inter-LICENSE.txt` with the game. The font may be bundled
  and embedded freely but not sold on its own.
- **Unicode CLDR:** keep `UNICODE-LICENSE.txt` with the game or in its documentation.
- **zlib-licensed libraries (SDL3, SDL_ttf, Recast & Detour):** no credit is
  required in binaries, though it is appreciated. `engine/src/nav/Crowd.cpp` is an
  altered copy of Detour's `dtCrowd` and says so, as that license asks.

The Basis Universal encoder contains code from other projects (tinyexr, qoi,
tinydds, Android's ASTC decoder); it is part of `splitter_cook`, not of a game.
The editor's libraries (Dear ImGui, ImGuizmo) and doctest are not part of a
shipped game unless the game links the editor.

## ENet v1.3.18 (native networking)

https://github.com/lsalzman/enet

Copyright (c) 2002-2024 Lee Salzman

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## CivetWeb v1.16 (native WebSocket listener)

https://github.com/civetweb/civetweb

> Copyright (c) 2013-2021 The CivetWeb developers ([CREDITS.md](https://github.com/civetweb/civetweb/blob/master/CREDITS.md))
>
> Copyright (c) 2004-2013 Sergey Lyubka
>
> Copyright (c) 2013 No Face Press, LLC (Thomas Davis)
>
> Copyright (c) 2013 F-Secure Corporation
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in
> all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
> THE SOFTWARE.
