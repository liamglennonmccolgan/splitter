#!/usr/bin/env python3
"""Writes the sample robot: a small skinned, animated glTF character.

    python3 tools/make_robot_gltf.py [output.gltf]

The default output is apps/crpg/assets/models/robot.gltf. The robot is made of
boxes, each moved by one joint, except the torso, whose lower half follows the
hips and upper half the spine, so it bends smoothly. It has three clips:
"idle", "walk" (one stride per second), and "wave" (made to play once).
It faces -Z, the engine's forward, with its feet at the origin.

Everything is generated here, so the file is free to use and easy to change:
edit the tables below and run the script again.
"""

import base64
import json
import math
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_OUT = ROOT / "apps" / "crpg" / "assets" / "models" / "robot.gltf"

# Joints: name, parent, rest translation relative to the parent.
JOINTS = [
    ("hips", None, (0.0, 0.95, 0.0)),
    ("spine", "hips", (0.0, 0.25, 0.0)),
    ("head", "spine", (0.0, 0.45, 0.0)),
    ("arm.R", "spine", (0.32, 0.38, 0.0)),
    ("forearm.R", "arm.R", (0.0, -0.32, 0.0)),
    ("hand.R", "forearm.R", (0.0, -0.3, 0.0)),
    ("arm.L", "spine", (-0.32, 0.38, 0.0)),
    ("forearm.L", "arm.L", (0.0, -0.32, 0.0)),
    ("hand.L", "forearm.L", (0.0, -0.3, 0.0)),
    ("leg.R", "hips", (0.13, -0.05, 0.0)),
    ("shin.R", "leg.R", (0.0, -0.42, 0.0)),
    ("leg.L", "hips", (-0.13, -0.05, 0.0)),
    ("shin.L", "leg.L", (0.0, -0.42, 0.0)),
]

BODY, LIMB, DARK = 0, 1, 2
# Name, base color, metallic, roughness, emissive (glTF metallic-roughness).
MATERIALS = [
    ("body", (0.3, 0.5, 0.85, 1.0), 0.0, 0.35, (0.0, 0.0, 0.0)),    # glossy paint
    ("limb", (0.82, 0.84, 0.88, 1.0), 1.0, 0.35, (0.0, 0.0, 0.0)),  # brushed steel
    ("visor", (0.08, 0.1, 0.14, 1.0), 0.0, 0.15, (0.2, 0.7, 1.0)),  # glowing glass
]

# Boxes in model space (the bind pose): center, size, material, then either
# one joint, or (lower joint, upper joint) to blend from bottom to top.
BOXES = [
    ((0.0, 1.22, 0.0), (0.5, 0.62, 0.3), BODY, ("hips", "spine")),  # torso
    ((0.0, 1.78, 0.0), (0.34, 0.32, 0.32), LIMB, "head"),
    ((0.0, 1.8, -0.15), (0.26, 0.1, 0.04), DARK, "head"),  # visor, on the -Z face
    ((0.0, 2.0, 0.0), (0.04, 0.12, 0.04), DARK, "head"),  # antenna
    ((0.34, 1.42, 0.0), (0.13, 0.3, 0.13), LIMB, "arm.R"),
    ((0.34, 1.11, 0.0), (0.11, 0.28, 0.11), LIMB, "forearm.R"),
    ((0.34, 0.92, 0.0), (0.12, 0.1, 0.12), BODY, "hand.R"),
    ((-0.34, 1.42, 0.0), (0.13, 0.3, 0.13), LIMB, "arm.L"),
    ((-0.34, 1.11, 0.0), (0.11, 0.28, 0.11), LIMB, "forearm.L"),
    ((-0.34, 0.92, 0.0), (0.12, 0.1, 0.12), BODY, "hand.L"),
    ((0.13, 0.68, 0.0), (0.17, 0.4, 0.17), LIMB, "leg.R"),
    ((0.13, 0.25, 0.0), (0.15, 0.42, 0.15), LIMB, "shin.R"),
    ((0.13, 0.03, -0.04), (0.17, 0.06, 0.26), BODY, "shin.R"),  # foot
    ((-0.13, 0.68, 0.0), (0.17, 0.4, 0.17), LIMB, "leg.L"),
    ((-0.13, 0.25, 0.0), (0.15, 0.42, 0.15), LIMB, "shin.L"),
    ((-0.13, 0.03, -0.04), (0.17, 0.06, 0.26), BODY, "shin.L"),
]


def quat_axis(axis, degrees):
    half = math.radians(degrees) / 2.0
    s = math.sin(half)
    return [axis[0] * s, axis[1] * s, axis[2] * s, math.cos(half)]


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    ]


X, Y, Z = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)

# Clips: name -> (duration, {joint: {"rotation": [(t, quat)], "translation": [(t, xyz)]}}).
# Positive rotation about X tips a limb's lower end toward -Z (forward).


def swing(joint_axis, keys):
    return [(t, quat_axis(joint_axis, deg)) for t, deg in keys]


def walk():
    leg = [(0.0, 28), (0.5, -28), (1.0, 28)]
    leg_other = [(t, -d) for t, d in leg]
    shin = [(0.0, -5), (0.25, -45), (0.5, -5), (0.75, -10), (1.0, -5)]
    shin_other = [(0.0, -5), (0.25, -10), (0.5, -5), (0.75, -45), (1.0, -5)]
    arm = [(t, -0.8 * d) for t, d in leg]
    arm_other = [(t, -0.8 * d) for t, d in leg_other]
    bob = [(t, (0.0, 0.95 + 0.04 * math.cos(4 * math.pi * t), 0.0)) for t in
           [i / 8 for i in range(9)]]
    return 1.0, {
        "leg.R": {"rotation": swing(X, leg)},
        "leg.L": {"rotation": swing(X, leg_other)},
        "shin.R": {"rotation": swing(X, shin)},
        "shin.L": {"rotation": swing(X, shin_other)},
        "arm.R": {"rotation": swing(X, arm_other)},
        "arm.L": {"rotation": swing(X, arm)},
        "forearm.R": {"rotation": swing(X, [(0.0, 20), (1.0, 20)])},
        "forearm.L": {"rotation": swing(X, [(0.0, 20), (1.0, 20)])},
        "hips": {"translation": bob},
        "spine": {"rotation": swing(X, [(0.0, 6), (1.0, 6)])},
    }


def idle():
    times = [i / 4 * 2.0 for i in range(5)]
    breathe = [(t, (0.0, 0.95 - 0.015 * (1 - math.cos(math.pi * t)), 0.0)) for t in times]
    sway = [(0.0, 4), (1.0, -4), (2.0, 4)]
    return 2.0, {
        "hips": {"translation": breathe},
        "head": {"rotation": swing(Y, [(0.0, -8), (1.0, 8), (2.0, -8)])},
        "arm.R": {"rotation": swing(Z, sway)},
        "arm.L": {"rotation": swing(Z, [(t, -d) for t, d in sway])},
    }


def wave():
    raise_arm = [(0.0, 0), (0.3, -160), (1.2, -160), (1.5, 0)]
    wag = [(0.0, 0), (0.3, 20), (0.5, -20), (0.7, 20), (0.9, -20), (1.1, 20), (1.5, 0)]
    return 1.5, {
        "arm.L": {"rotation": swing(Z, raise_arm)},
        "forearm.L": {"rotation": swing(Z, wag)},
        "head": {"rotation": swing(Y, [(0.0, 0), (0.3, -15), (1.2, -15), (1.5, 0)])},
    }


CLIPS = [("idle", idle()), ("walk", walk()), ("wave", wave())]


class Buffer:
    def __init__(self):
        self.data = bytearray()
        self.views = []
        self.accessors = []

    def add(self, fmt, values, component, type_, count, target=None, minmax=False):
        while len(self.data) % 4:
            self.data.append(0)
        offset = len(self.data)
        self.data += struct.pack("<" + fmt * len(values), *values)
        view = {"buffer": 0, "byteOffset": offset, "byteLength": len(self.data) - offset}
        if target is not None:
            view["target"] = target
        self.views.append(view)
        accessor = {"bufferView": len(self.views) - 1, "componentType": component,
                    "count": count, "type": type_}
        if minmax:
            width = {"SCALAR": 1, "VEC3": 3}[type_]
            columns = [values[i::width] for i in range(width)]
            accessor["min"] = [min(c) for c in columns]
            accessor["max"] = [max(c) for c in columns]
        self.accessors.append(accessor)
        return len(self.accessors) - 1


FLOAT, USHORT, UINT = 5126, 5123, 5125


def box_faces(center, size):
    """Six faces of four corners each, counter-clockwise from outside, with normals."""
    cx, cy, cz = center
    hx, hy, hz = (s / 2 for s in size)
    faces = []
    for axis in range(3):
        for sign in (1, -1):
            n = [0.0, 0.0, 0.0]
            n[axis] = float(sign)
            u = [0.0, 0.0, 0.0]
            v = [0.0, 0.0, 0.0]
            u[(axis + 1) % 3] = 1.0
            v[(axis + 2) % 3] = 1.0
            if sign < 0:
                u, v = v, u
            corners = []
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                p = [n[i] * [hx, hy, hz][i] + u[i] * a * [hx, hy, hz][i] +
                     v[i] * b * [hx, hy, hz][i] for i in range(3)]
                corners.append((p[0] + cx, p[1] + cy, p[2] + cz))
            faces.append((corners, tuple(n)))
    return faces


def main():
    out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_OUT
    names = [j[0] for j in JOINTS]
    index = {name: i for i, name in enumerate(names)}
    # Model-space rest positions (joints are only translated at rest).
    rest = []
    for name, parent, t in JOINTS:
        p = rest[index[parent]] if parent else (0.0, 0.0, 0.0)
        rest.append((p[0] + t[0], p[1] + t[1], p[2] + t[2]))

    buf = Buffer()
    primitives = []
    for material in range(len(MATERIALS)):
        positions, normals, joints, weights, indices = [], [], [], [], []
        for center, size, mat, joint in BOXES:
            if mat != material:
                continue
            bottom = center[1] - size[1] / 2
            for corners, n in box_faces(center, size):
                base = len(positions) // 3
                for p in corners:
                    positions += p
                    normals += n
                    if isinstance(joint, tuple):
                        lower, upper = index[joint[0]], index[joint[1]]
                        w = (p[1] - bottom) / size[1]
                        joints += [lower, upper, 0, 0]
                        weights += [1.0 - w, w, 0.0, 0.0]
                    else:
                        joints += [index[joint], 0, 0, 0]
                        weights += [1.0, 0.0, 0.0, 0.0]
                indices += [base, base + 1, base + 2, base, base + 2, base + 3]
        count = len(positions) // 3
        primitives.append({
            "attributes": {
                "POSITION": buf.add("f", positions, FLOAT, "VEC3", count, 34962, True),
                "NORMAL": buf.add("f", normals, FLOAT, "VEC3", count, 34962),
                "JOINTS_0": buf.add("H", joints, USHORT, "VEC4", count, 34962),
                "WEIGHTS_0": buf.add("f", weights, FLOAT, "VEC4", count, 34962),
            },
            "indices": buf.add("H", indices, USHORT, "SCALAR", len(indices), 34963),
            "material": material,
        })

    inverse_bind = []
    for p in rest:
        inverse_bind += [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -p[0], -p[1], -p[2], 1]
    ibm = buf.add("f", inverse_bind, FLOAT, "MAT4", len(rest))

    # Node 0: the robot (holds the mesh); then the joints.
    nodes = [{"name": "robot", "mesh": 0, "skin": 0, "children": [1]}]
    for i, (name, parent, t) in enumerate(JOINTS):
        node = {"name": name, "translation": list(t)}
        children = [k + 1 for k, j in enumerate(JOINTS) if j[1] == name]
        if children:
            node["children"] = children
        nodes.append(node)

    animations = []
    for clip_name, (duration, tracks) in CLIPS:
        samplers, channels = [], []
        for joint, paths in tracks.items():
            for path, keys in paths.items():
                times = [t for t, _ in keys]
                values = [x for _, v in keys for x in v]
                width = 4 if path == "rotation" else 3
                samplers.append({
                    "input": buf.add("f", times, FLOAT, "SCALAR", len(times), None, True),
                    "output": buf.add("f", values, FLOAT, "VEC4" if width == 4 else "VEC3",
                                      len(times)),
                    "interpolation": "LINEAR",
                })
                channels.append({"sampler": len(samplers) - 1,
                                 "target": {"node": index[joint] + 1, "path": path}})
        animations.append({"name": clip_name, "samplers": samplers, "channels": channels})

    doc = {
        "asset": {"version": "2.0", "generator": "splitter tools/make_robot_gltf.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": nodes,
        "meshes": [{"name": "robot", "primitives": primitives}],
        "skins": [{"joints": [i + 1 for i in range(len(JOINTS))], "inverseBindMatrices": ibm,
                   "skeleton": 1}],
        "materials": [{"name": n,
                       "pbrMetallicRoughness": {"baseColorFactor": list(c), "metallicFactor": m,
                                                "roughnessFactor": r},
                       "emissiveFactor": list(e)}
                      for n, c, m, r, e in MATERIALS],
        "animations": animations,
        "accessors": buf.accessors,
        "bufferViews": buf.views,
        "buffers": [{
            "byteLength": len(buf.data),
            "uri": "data:application/octet-stream;base64," + base64.b64encode(buf.data).decode(),
        }],
    }
    out.write_text(json.dumps(doc, indent=1) + "\n")
    print(f"wrote {out} ({len(buf.data)} bytes of data)")


if __name__ == "__main__":
    main()
