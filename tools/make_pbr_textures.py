#!/usr/bin/env python3
"""Writes the FPS sample's floor tile maps, for physically based materials.

    python3 tools/make_pbr_textures.py [output folder]

The default folder is apps/fps/assets/textures. It writes two 256 x 256 PNGs
covering 4 x 4 square tiles with rounded, beveled edges and grout between:

- tiles_normal.png: a tangent-space normal map (glTF convention: red is +U,
  green points up the image).
- tiles_orm.png: occlusion in red, roughness in green, metallic in blue, so one
  file serves as both a MeshRenderer's occlusionMap and metallicRoughnessMap.

Everything is generated here (plain Python, no image libraries), so the files
are free to use and easy to change.
"""

import math
import pathlib
import struct
import sys
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
SIZE = 256
TILES = 4
GROUT = 0.06   # fraction of a tile taken by grout on each side
BEVEL = 0.10   # fraction of a tile over which the edge rounds down


def png(path, pixels):
    """Writes RGB rows (lists of (r, g, b) tuples) as an 8-bit PNG."""
    raw = b"".join(b"\x00" + bytes(c for px in row for c in px) for row in pixels)

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))

    header = struct.pack(">IIBBBBB", len(pixels[0]), len(pixels), 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def height(u, v):
    """Height of the surface at tile coordinates (0..1 across one tile)."""
    edge = min(u, 1 - u, v, 1 - v)  # distance to the nearest tile edge
    if edge < GROUT:
        return 0.0
    t = min(1.0, (edge - GROUT) / BEVEL)
    return math.sin(t * math.pi / 2)  # a rounded bevel up to the flat top


def sample(x, y):
    fx = (x + 0.5) / SIZE * TILES
    fy = (y + 0.5) / SIZE * TILES
    return height(fx % 1.0, fy % 1.0)


def main():
    out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "apps/fps/assets/textures"
    out.mkdir(parents=True, exist_ok=True)
    strength = 6.0  # height change per pixel to slope
    normal_rows, orm_rows = [], []
    for y in range(SIZE):
        normal_row, orm_row = [], []
        for x in range(SIZE):
            dx = (sample((x + 1) % SIZE, y) - sample((x - 1) % SIZE, y)) * strength / 2
            # Image y grows downward; the normal map's green axis points up the image.
            dy = (sample(x, (y - 1) % SIZE) - sample(x, (y + 1) % SIZE)) * strength / 2
            n = (-dx, -dy, 1.0)
            length = math.sqrt(sum(c * c for c in n))
            normal_row.append(tuple(round((c / length * 0.5 + 0.5) * 255) for c in n))
            h = sample(x, y)
            occlusion = 0.55 + 0.45 * h  # grout sits in shadow
            roughness = 0.9 - 0.6 * h    # glazed tops, rough grout
            orm_row.append((round(occlusion * 255), round(roughness * 255), 0))
        normal_rows.append(normal_row)
        orm_rows.append(orm_row)
    png(out / "tiles_normal.png", normal_rows)
    png(out / "tiles_orm.png", orm_rows)
    print(f"wrote {out}/tiles_normal.png and tiles_orm.png")


if __name__ == "__main__":
    main()
