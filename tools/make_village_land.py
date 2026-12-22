#!/usr/bin/env python3
"""Writes the ground of the isometric RPG sample, and what grows on it.

    python3 tools/make_village_land.py        (needs numpy and Pillow)

Into apps/crpg/assets:
    terrain/village.terrain.json   level ground around the village, hills beyond,
                                   and masks: forest, flowers, path, mud
    textures/ground_*.png          seamless ground textures
    models/grass.gltf, flowers.gltf, pine.gltf, stone.gltf

This only made the starting point: the terrain is meant to be sculpted and
painted further in the editor. Running the script again starts over.
"""

import base64
import json
import math
import pathlib
import struct

import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent.parent / "apps" / "crpg" / "assets"

CELLS = 128
CELL_SIZE = 0.75  # meters


def noise(shape, period, seed, wrap=True):
    """Smooth noise, 0 to 1, with bumps `period` samples apart. Seamless when wrapping."""
    rows, columns = shape
    ny, nx = max(rows // period, 1), max(columns // period, 1)
    grid = np.random.default_rng(seed).random((ny + 2, nx + 2))
    if wrap:
        grid[ny], grid[:, nx] = grid[0], grid[:, 0]
        grid[ny + 1], grid[:, nx + 1] = grid[1], grid[:, 1]
        grid[ny, nx] = grid[0, 0]
    y, x = np.arange(rows) * ny / rows, np.arange(columns) * nx / columns
    iy, ix = y.astype(int), x.astype(int)
    ease = lambda t: t * t * (3 - 2 * t)
    fy, fx = ease(y - iy)[:, None], ease(x - ix)[None, :]
    low = grid[iy][:, ix] * (1 - fx) + grid[iy][:, ix + 1] * fx
    high = grid[iy + 1][:, ix] * (1 - fx) + grid[iy + 1][:, ix + 1] * fx
    return low * (1 - fy) + high * fy


def layered(shape, period, seed, octaves=4):
    total, weight, result = 0.0, 1.0, 0.0
    for i in range(octaves):
        result = result + weight * noise(shape, max(period >> i, 1), seed + i)
        total += weight
        weight *= 0.5
    return result / total


def smoothstep(low, high, v):
    t = np.clip((v - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


# --- Terrain ---------------------------------------------------------------------------------

def terrain():
    folder = ROOT / "terrain"
    folder.mkdir(exist_ok=True)
    side = CELLS + 1
    at = (np.arange(side) - CELLS / 2) * CELL_SIZE
    x, z = np.meshgrid(at, at)
    # How far outside the village's square of level ground.
    away = np.hypot(np.maximum(abs(x) - 18, 0), np.maximum(abs(z) - 18, 0))
    rolling = layered((side, side), 32, 11)
    hills = smoothstep(0, 26, away) * (2.0 + 13.0 * smoothstep(0.35, 0.75, rolling))
    # Lower where the camera looks from, so nothing hides the village.
    hills *= 1 - 0.88 * smoothstep(-6, 22, (x + z) * 0.7)
    # A crag north-west of the village with a sheer side toward it.
    crag = np.hypot(x + 31, (z + 27) * 1.2) + 5 * (noise((side, side), 8, 40) - 0.5)
    hills += 8.0 * smoothstep(11.5, 8.0, crag)
    heights = hills + smoothstep(0, 6, away) * 0.5 * (noise((side, side), 6, 21) - 0.5)
    heights[away == 0] = 0

    clumps = layered((side, side), 20, 31, 3)
    masks = {
        "forest": smoothstep(3, 9, away) * smoothstep(0.47, 0.6, clumps),
        "flowers": smoothstep(0.55, 0.7, noise((side, side), 12, 51)),
        "path": np.zeros((side, side)),
        "mud": smoothstep(1.15, 0.8, np.hypot((x - 4) / 3.6, (z - 10) / 2.6)
                          + 0.35 * (noise((side, side), 3, 61) - 0.5)),
    }
    low, high = float(heights.min()), float(heights.max())
    pixels = np.round((heights - low) / (high - low) * 65535).astype(np.uint16)
    Image.fromarray(pixels).save(folder / "village.heights.png")
    for name, mask in masks.items():
        Image.fromarray(np.round(mask * 255).astype(np.uint8)).save(folder / f"village.{name}.png")
    (folder / "village.terrain.json").write_text(json.dumps({
        "cells": {"x": CELLS, "z": CELLS}, "cellSize": CELL_SIZE,
        "heights": {"image": "village.heights.png", "black": low, "white": high},
        "masks": {name: f"village.{name}.png" for name in masks}}, indent=2) + "\n")


# --- Textures --------------------------------------------------------------------------------

def ground_textures():
    folder = ROOT / "textures"
    folder.mkdir(exist_ok=True)
    size = (256, 256)

    def save(name, shade, dark, light):
        shade = np.clip(shade, 0, 1)[..., None]
        color = np.array(dark) * (1 - shade) + np.array(light) * shade
        Image.fromarray(np.clip(color, 0, 255).astype(np.uint8)).save(
            folder / f"ground_{name}.png")

    grain = noise(size, 1, 1)
    save("grass", 0.55 * layered(size, 64, 2, 5) + 0.45 * noise(size, 2, 3), (66, 92, 38),
         (128, 150, 74))
    pebbles = smoothstep(0.7, 0.8, noise(size, 5, 5))
    save("path", 0.6 * layered(size, 64, 6) + 0.3 * grain + 0.25 * pebbles - 0.05,
         (104, 82, 56), (182, 158, 124))
    save("mud", 0.7 * layered(size, 48, 7) + 0.3 * noise(size, 3, 8), (52, 38, 26), (98, 74, 50))
    # Rock in ragged bands, with cracks.
    ridges = 1 - abs(2 * layered(size, 64, 9, 5) - 1) * 4
    cracks = smoothstep(0.75, 1.0, ridges)
    save("rock", 0.75 * layered(size, 32, 10, 5) + 0.25 * grain - 0.35 * cracks, (74, 72, 70),
         (176, 170, 160))


def blades(path, flowers):
    """A tuft on a see-through background, drawn large and scaled down."""
    rng = np.random.default_rng(5 if flowers else 4)
    big = 512
    color = np.zeros((big, big, 3), np.float32)
    cover = np.zeros((big, big), np.float32)
    rows = np.arange(big)[:, None]
    columns = np.arange(big)[None, :]

    def blade(root, tip, top, width, base, end):
        t = np.clip((big - rows) / (big - top), 0, 1.0001)
        middle = root + (tip - root) * t ** 1.8
        inside = (rows >= top) & (abs(columns - middle) < width * (1 - t ** 2) + 0.7)
        color[inside] = (np.array(base) * (1 - t) + np.array(end) * t)[:, None, :].repeat(
            big, 1)[inside]
        cover[inside] = 1
        return middle[min(top + 2, big - 1), 0]

    count = 9 if flowers else 34
    for i in range(count):
        root = rng.uniform(0.2, 0.8) * big
        lean = (root - big / 2) * rng.uniform(0.2, 0.9) + rng.uniform(-40, 40)
        top = int(rng.uniform(0.12, 0.5) * big)
        tone = rng.uniform(0.8, 1.15)
        tip = np.clip(root + lean, 30, big - 30)
        end = blade(root, tip, top, 4 if flowers else rng.uniform(8, 14),
                    np.array((44, 70, 26)) * tone, np.array((134, 160, 72)) * tone)
        if flowers:
            petals = [(232, 196, 64), (226, 226, 236), (190, 96, 160)][i % 3]
            angle = np.arctan2(rows - top, columns - end)
            away = np.hypot(rows - top, columns - end)
            petal = away < 34 * (0.72 + 0.28 * np.cos(angle * 5))
            color[petal] = petals
            color[away < 10] = (240, 170, 40)
            cover[petal] = 1
    # Spread colors into the background, so edges do not darken when filtered.
    mean = color[cover > 0].mean(axis=0)
    color[cover == 0] = mean
    rgba = np.dstack([color, cover * 255]).clip(0, 255).astype(np.uint8)
    premade = np.dstack([color * cover[..., None], cover * 255])
    small = premade.reshape(128, 4, 128, 4, 4).mean(axis=(1, 3))
    alpha = np.maximum(small[..., 3:] / 255, 1e-3)
    out = np.where(small[..., 3:] > 0, small[..., :3] / alpha, rgba[::4, ::4, :3])
    Image.fromarray(np.dstack([out, small[..., 3]]).clip(0, 255).astype(np.uint8)).save(path)


# --- Models ----------------------------------------------------------------------------------

class Gltf:
    def __init__(self):
        self.data = b""
        self.doc = {"asset": {"version": "2.0", "generator": "make_village_land.py"},
                    "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
                    "meshes": [{"primitives": []}], "materials": [], "accessors": [],
                    "bufferViews": []}

    def add(self, rows, fmt, component, kind, target, bounds=False):
        raw = b"".join(struct.pack("<" + fmt, *row) for row in rows)
        self.data += b"\0" * (-len(self.data) % 4)
        self.doc["bufferViews"].append({"buffer": 0, "byteOffset": len(self.data),
                                        "byteLength": len(raw), "target": target})
        accessor = {"bufferView": len(self.doc["bufferViews"]) - 1, "componentType": component,
                    "count": len(rows), "type": kind}
        if bounds:
            accessor["min"] = [min(c) for c in zip(*rows)]
            accessor["max"] = [max(c) for c in zip(*rows)]
        self.doc["accessors"].append(accessor)
        self.data += raw
        return len(self.doc["accessors"]) - 1

    def part(self, positions, normals, uvs, indices, material):
        r = lambda rows: [[round(float(v), 4) + 0.0 for v in row] for row in rows]
        self.doc["materials"].append(material)
        self.doc["meshes"][0]["primitives"].append({
            "attributes": {
                "POSITION": self.add(r(positions), "3f", 5126, "VEC3", 34962, True),
                "NORMAL": self.add(r(normals), "3f", 5126, "VEC3", 34962),
                "TEXCOORD_0": self.add(r(uvs), "2f", 5126, "VEC2", 34962)},
            "indices": self.add([[i] for i in indices], "H", 5123, "SCALAR", 34963),
            "material": len(self.doc["materials"]) - 1})

    def save(self, name):
        self.doc["buffers"] = [{"byteLength": len(self.data),
                                "uri": "data:application/octet-stream;base64,"
                                       + base64.b64encode(self.data).decode()}]
        (ROOT / "models" / name).write_text(json.dumps(self.doc, indent=1) + "\n")


def plain(color, roughness=0.95):
    return {"pbrMetallicRoughness": {"baseColorFactor": [*color, 1.0], "metallicFactor": 0.0,
                                     "roughnessFactor": roughness}}


def tuft(name, width, height, planes):
    """Upright quads crossing each other. Their normals point up, so a meadow is
    lit like the ground it grows on instead of glittering."""
    blades(ROOT / "models" / f"{name}.png", name == "flowers")
    positions, normals, uvs, indices = [], [], [], []
    for i in range(planes):
        a = math.pi * i / planes + 0.3
        dx, dz = math.cos(a) * width / 2, math.sin(a) * width / 2
        first = len(positions)
        positions += [(-dx, 0, -dz), (dx, 0, dz), (dx, height, dz), (-dx, height, -dz)]
        normals += [(0, 1, 0)] * 4
        uvs += [(0, 1), (1, 1), (1, 0), (0, 0)]
        indices += [first + k for k in (0, 1, 2, 0, 2, 3)]
    model = Gltf()
    model.doc["images"] = [{"uri": f"{name}.png"}]
    model.doc["samplers"] = [{"wrapS": 33071, "wrapT": 33071}]
    model.doc["textures"] = [{"source": 0, "sampler": 0}]
    material = plain((1.0, 1.0, 1.0))
    material["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
    material |= {"alphaMode": "MASK", "alphaCutoff": 0.4, "doubleSided": True}
    model.part(positions, normals, uvs, indices, material)
    model.save(f"{name}.gltf")


def cone(bottom, top, y0, y1, sides, turn=0.0, close=True):
    positions, normals, indices = [], [], []
    slope = (bottom - top) / (y1 - y0)
    for i in range(sides):
        corners = [turn + 2 * math.pi * (i + k) / sides for k in (0, 1)]
        middle = sum(corners) / 2
        n = np.array((math.cos(middle), slope, math.sin(middle)))
        n = n / np.linalg.norm(n)
        first = len(positions)
        positions += [(bottom * math.cos(a), y0, bottom * math.sin(a)) for a in corners]
        positions += [(top * math.cos(a), y1, top * math.sin(a)) for a in reversed(corners)]
        normals += [n] * 4
        indices += [first + k for k in (0, 2, 1, 0, 3, 2)]
        if close:
            first = len(positions)
            positions += [(0, y0, 0)] + [(bottom * math.cos(a), y0, bottom * math.sin(a))
                                         for a in corners]
            normals += [(0, -1, 0)] * 3
            indices += [first, first + 1, first + 2]
    return positions, normals, [(0, 0)] * len(positions), indices


def pine():
    model = Gltf()
    model.part(*cone(0.17, 0.12, -0.4, 1.2, 7, close=False), plain((0.17, 0.1, 0.06)))
    tiers = [(1.25, 0.35, 0.8, 2.3), (1.0, 0.25, 1.75, 3.2), (0.72, 0.0, 2.7, 4.3)]
    for i, (bottom, top, y0, y1) in enumerate(tiers):
        model.part(*cone(bottom, top, y0, y1, 9, turn=0.35 * i),
                   plain((0.05 + 0.015 * i, 0.13 + 0.03 * i, 0.055 + 0.008 * i)))
    model.save("pine.gltf")


def stone():
    """A lumpy, flat-shaded boulder about 1 m across."""
    g = (1 + math.sqrt(5)) / 2
    corners = [np.array(c, float) for c in
               [(-1, g, 0), (1, g, 0), (-1, -g, 0), (1, -g, 0), (0, -1, g), (0, 1, g),
                (0, -1, -g), (0, 1, -g), (g, 0, -1), (g, 0, 1), (-g, 0, -1), (-g, 0, 1)]]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4),
             (11, 10, 2), (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8),
             (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    triangles = []
    for a, b, c in ([corners[i] for i in f] for f in faces):
        ab, bc, ca = (a + b) / 2, (b + c) / 2, (c + a) / 2
        triangles += [(a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)]

    def lump(v):
        v = v / np.linalg.norm(v)
        bump = 1 + 0.22 * math.sin(3.1 * v[0] + 1.3) * math.cos(2.7 * v[2] - 0.6 + 2 * v[1])
        return v * bump * (0.55, 0.36, 0.46) + (0, 0.16, 0)

    positions, normals = [], []
    for triangle in triangles:
        a, b, c = (lump(v) for v in triangle)
        n = np.cross(b - a, c - a)
        positions += [a, b, c]
        normals += [n / np.linalg.norm(n)] * 3
    model = Gltf()
    model.part(positions, normals, [(0, 0)] * len(positions), range(len(positions)),
               plain((0.3, 0.29, 0.27), 0.9))
    model.save("stone.gltf")


if __name__ == "__main__":
    terrain()
    ground_textures()
    tuft("grass", 0.8, 0.55, 3)
    tuft("flowers", 0.6, 0.6, 2)
    pine()
    stone()
