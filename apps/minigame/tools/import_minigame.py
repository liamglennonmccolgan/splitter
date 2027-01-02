#!/usr/bin/env python3
"""Converts Minigame's models from the FBX files of its Unity project to glTF.

    python3 -m venv /tmp/blender && /tmp/blender/bin/pip install bpy   # Blender as a module
    /tmp/blender/bin/python apps/minigame/tools/import_minigame.py path/to/Minigame

The results are checked in. Unity mirrors X when it imports an FBX file, is left-handed, and looks
along +Z; Splitter is right-handed and looks along -Z. So a place (x, y, z) in the Unity project is
(x, y, -z) here, and a turn of (pitch, yaw, 0) is (-pitch, -yaw, 0). Each model also gets the turn
and scale that its prefab or script gives it in Unity, so that entities here need neither.
"""
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Quaternion

MODELS = Path(__file__).resolve().parent.parent / "assets/models"

# What Unity's importer does to the files' own (Blender's) coordinates, then Unity to Splitter.
MIRROR_X = Matrix.Diagonal((-1, 1, 1, 1))
MIRROR_Z = Matrix.Diagonal((1, 1, -1, 1))
# Blender's exporter turns Z-up into glTF's Y-up. This undoes it, as the matrices here are Y-up.
TO_BLENDER = Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))


def turn(w, x, y, z):
    return Quaternion((w, x, y, z)).normalized().to_matrix().to_4x4()


HALF = 0.7071068
# How Unity places each mesh: dart.fbx lies along the aim's up axis, and the rock takes the turn of
# whatever throws it, so neither keeps the upright turn that Blender's export gave it.
TURNS = {
    "dart": turn(HALF, HALF, 0, 0),
    "rat": turn(1, 0, 0, 0),
    "rock1": turn(1, 0, 0, 0),
    "shroom": turn(0, 0, HALF, HALF),
    "tree": turn(0.3830481, -0.3830481, -0.59436876, -0.59436876),
}


def flat_color(image):
    """The color of an image that has only one, as most here do; None for a real picture."""
    pixels = image.pixels[:]
    first = pixels[:4]
    step = max(4, len(pixels) // 4096 // 4 * 4)
    if any(abs(pixels[at + c] - first[c]) > 0.02
           for at in range(0, len(pixels), step) for c in range(3)):
        return None
    linear = [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in first[:3]]
    return (*linear, 1.0)


def convert(project, name, turned):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=str(project / f"Assets/{name}.fbx"))
    (model,) = [o for o in bpy.data.objects if o.type == "MESH"]
    size = Matrix.Diagonal((*model.scale, 1))
    model.name = model.data.name = name
    model.matrix_world = TO_BLENDER @ MIRROR_Z @ turned @ MIRROR_X @ size
    for material in model.data.materials:
        material.use_backface_culling = True  # as Unity draws them
        nodes = material.node_tree.nodes
        surface = nodes["Principled BSDF"].inputs
        for node in [n for n in nodes if n.type == "TEX_IMAGE"]:
            # The files name pictures by where they were on the author's computer.
            picture = Path(node.image.name.split(".")[0]).name
            image = bpy.data.images.load(str(project / f"Assets/{picture}.png"),
                                         check_existing=True)
            color = flat_color(image)
            if color is None:
                node.image = image
            else:
                nodes.remove(node)
                surface["Base Color"].default_value = color
        for link in list(surface["Alpha"].links):
            material.node_tree.links.remove(link)
    MODELS.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(MODELS / f"{name}.glb"), export_format="GLB",
                              export_yup=True, export_animations=False)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for name, turned in TURNS.items():
        convert(Path(sys.argv[1]), name, turned)
