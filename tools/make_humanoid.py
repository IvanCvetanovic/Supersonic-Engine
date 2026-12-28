#!/usr/bin/env python3
"""Writes tests/fixtures/humanoid/humanoid.gltf, the figure of tests/ragdoll_host.cpp (HP8, the queue's BK.HP8.02 to .05).

A low-poly person 1.84 units tall that faces +Z, feet on y = 0, arms at its sides and a little out (an A pose, so a ragdoll's cones are
about the arm hanging, as a body's are). Twenty-one joints, parents first, every rest rotation identity:

    hips - spine - chest - neck - head - head_end
    head - jaw
    chest - upperarm.L - forearm.L - hand.L                  (and .R)
    hips - thigh.L - shin.L - foot.L - toe.L                  (and .R)

`Ragdoll::Generate` gives a body to hips, spine, chest, head, the two upper arms, forearms, thighs, shins and feet (fourteen); the neck is
too short and the hands are leaves, so they follow their parents rigidly. A joint with one child is a capsule sized by the bone's length, one
with several a box round its children: the jaw makes the head's a box 0.19 wide, where the crown alone would give a capsule of 4 cm radius
and the drawn head would sink into the floor. `from` for a partial ragdoll is "upperarm.L" or "spine".

The skin lists the joints bone by bone down each limb (depth first), as exporters do, and not by depth.

The skin is one tube of rings per body part; a ring where two parts meet is weighted half to each joint, as a real skin is, so that a joint
that parts in a ragdoll shows as stretched skin. Colours are glTF materials (skin, shirt, trousers, shoes, hair), one mesh section each.

Two clips:
    Walk    1 s, loops, walks in place: hips bobbing so the lower foot is on the floor, legs and arms swinging, the torso twisting.
    Flinch  0.6 s, played once: a knock back, arms thrown out, knees dipping, and up again.

DETERMINISTIC. The bytes depend on this file alone: no random numbers, no clock, no libm. Sines and cosines are a series summed here with
+, -, * and /, which IEEE 754 rounds the same on every machine; every number is rounded to six decimals before it is written (and the
buffer is packed as little-endian IEEE floats); no sum() of floats (Python 3.12 changed how it adds) and no set is iterated.

    python3 tools/make_humanoid.py            (from the repository root)
    python3 tools/make_humanoid.py --check    (writes nothing; 1 when the committed file is not what this script makes)
"""

import argparse
import base64
import json
import math
import os
import struct
import sys

OUT = "tests/fixtures/humanoid/humanoid.gltf"

PI = 3.14159265358979323846


# ---- arithmetic that is the same everywhere -------------------------------------------------------------------------------------------

def sine(x):
    """sin(x), x in radians: the angle brought into [-pi, pi], then the Taylor series."""
    turns = x / (2.0 * PI)
    x = x - math.floor(turns + 0.5) * (2.0 * PI)
    term, total = x, x
    for k in range(1, 14):
        term = -term * x * x / ((2 * k) * (2 * k + 1))
        total = total + term
    return total


def cosine(x):
    return sine(x + PI / 2.0)


def rad(degrees):
    return degrees * (PI / 180.0)


def tidy(value):
    """Six decimals, and never -0.0."""
    value = round(value, 6)
    return 0.0 if value == 0.0 else value


def add3(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def sub3(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def scale3(a, s):
    return (a[0] * s, a[1] * s, a[2] * s)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def normal_of(a):
    length = math.sqrt(dot(a, a))
    return (a[0] / length, a[1] / length, a[2] / length) if length > 0.0 else (0.0, 1.0, 0.0)


# Quaternions are (x, y, z, w), as glTF writes them.
def quat_axis(axis, degrees):
    half = rad(degrees) / 2.0
    s = sine(half)
    return (axis[0] * s, axis[1] * s, axis[2] * s, cosine(half))


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)


def quat_rotate(q, v):
    u = (q[0], q[1], q[2])
    uv = cross(u, v)
    uuv = cross(u, uv)
    return add3(v, scale3(add3(scale3(uv, q[3]), uuv), 2.0))


IDENTITY = (0.0, 0.0, 0.0, 1.0)
X, Y, Z = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)


# ---- the rig --------------------------------------------------------------------------------------------------------------------------

def joint_list():
    """(name, parent name, position in the model at rest). Parents come first."""
    joints = [("hips", "", (0.0, 1.00, 0.0)),
              ("spine", "hips", (0.0, 1.16, 0.0)),
              ("chest", "spine", (0.0, 1.36, 0.0)),
              ("neck", "chest", (0.0, 1.55, 0.0)),
              ("head", "neck", (0.0, 1.62, 0.0)),
              ("head_end", "head", (0.0, 1.84, 0.0)),
              ("jaw", "head", (0.0, 1.66, 0.02))]
    for side, s in (("L", 1.0), ("R", -1.0)):  # the figure's left is +X, facing +Z
        joints += [("upperarm." + side, "chest", (s * 0.21, 1.47, 0.0)),
                   ("forearm." + side, "upperarm." + side, (s * 0.26, 1.18, 0.0)),
                   ("hand." + side, "forearm." + side, (s * 0.29, 0.91, 0.01))]
    for side, s in (("L", 1.0), ("R", -1.0)):
        joints += [("thigh." + side, "hips", (s * 0.10, 0.95, 0.0)),
                   ("shin." + side, "thigh." + side, (s * 0.105, 0.52, 0.0)),
                   ("foot." + side, "shin." + side, (s * 0.11, 0.09, 0.0)),
                   ("toe." + side, "foot." + side, (s * 0.11, 0.035, 0.16))]
    return joints


JOINTS = joint_list()
INDEX = {name: i for i, (name, _, _) in enumerate(JOINTS)}
REST = {name: position for name, _, position in JOINTS}
SOLE = 0.0  # the floor the feet stand on


# ---- the skin -------------------------------------------------------------------------------------------------------------------------

class Skin:
    """Flat-shaded triangles, one list of vertices per material."""

    def __init__(self):
        self.parts = {}
        self.order = []

    def triangle(self, material, a, b, c):
        if material not in self.parts:
            self.parts[material] = []
            self.order.append(material)
        n = normal_of(cross(sub3(b[0], a[0]), sub3(c[0], a[0])))
        for point, weights in (a, b, c):
            self.parts[material].append((point, n, weights))

    def quad(self, material, a, b, c, d):
        self.triangle(material, a, b, c)
        self.triangle(material, a, c, d)

    def tube(self, material, rings, cap_first=True, cap_last=True):
        """rings: [(centre, half x, half z, weights)], from one end to the other along a mostly upright line. Octagonal in section."""
        def ring(entry):
            centre, hx, hz, weights = entry
            corner = 0.62
            points = [(hx, hz * corner), (hx * corner, hz), (-hx * corner, hz), (-hx, hz * corner),
                      (-hx, -hz * corner), (-hx * corner, -hz), (hx * corner, -hz), (hx, -hz * corner)]
            return [(add3(centre, (px, 0.0, pz)), weights) for px, pz in points]

        built = [ring(entry) for entry in rings]
        if built[0][0][0][1] < built[-1][0][0][1]:
            built.reverse()  # top to bottom, so that the faces wind outwards
        for upper, lower in zip(built, built[1:]):
            for i in range(8):
                j = (i + 1) % 8
                self.quad(material, upper[i], upper[j], lower[j], lower[i])
        top, bottom = built[0], built[-1]
        for i in range(1, 7):
            if cap_first:
                self.triangle(material, top[0], top[i + 1], top[i])
            if cap_last:
                self.triangle(material, bottom[0], bottom[i], bottom[i + 1])

    def box(self, material, centre, half, weights):
        cx, cy, cz = centre
        hx, hy, hz = half
        p = [((cx + sx * hx, cy + sy * hy, cz + sz * hz), weights) for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)]
        # indices: x*4 + y*2 + z
        self.quad(material, p[4], p[6], p[7], p[5])  # +x
        self.quad(material, p[0], p[1], p[3], p[2])  # -x
        self.quad(material, p[2], p[3], p[7], p[6])  # +y
        self.quad(material, p[0], p[4], p[5], p[1])  # -y
        self.quad(material, p[1], p[5], p[7], p[3])  # +z
        self.quad(material, p[0], p[2], p[6], p[4])  # -z


def one(joint):
    return ((INDEX[joint], 1.0),)


def half(a, b):
    return ((INDEX[a], 0.5), (INDEX[b], 0.5))


def between(a, b, t):
    return add3(REST[a], scale3(sub3(REST[b], REST[a]), t))


def body():
    skin = Skin()
    # The torso: pelvis (hips), belly (spine), chest, and the shoulders' width at the top.
    skin.tube("trousers", [((0.0, 0.92, 0.0), 0.150, 0.095, one("hips")),
                           ((0.0, 1.05, 0.0), 0.140, 0.090, one("hips")),
                           ((0.0, 1.14, 0.0), 0.125, 0.082, half("hips", "spine"))], cap_last=False)
    skin.tube("shirt", [((0.0, 1.14, 0.0), 0.126, 0.083, half("hips", "spine")),
                        ((0.0, 1.25, 0.0), 0.132, 0.085, one("spine")),
                        ((0.0, 1.36, 0.0), 0.160, 0.092, half("spine", "chest")),
                        ((0.0, 1.47, 0.0), 0.195, 0.095, one("chest")),
                        ((0.0, 1.54, 0.0), 0.120, 0.075, one("chest"))], cap_first=True, cap_last=False)
    skin.tube("skin", [((0.0, 1.52, 0.0), 0.050, 0.050, half("chest", "neck")),
                       ((0.0, 1.59, 0.0), 0.046, 0.046, one("neck")),
                       ((0.0, 1.64, 0.0), 0.048, 0.048, half("neck", "head"))])
    # The head, a nose and eyes so that the front is plain, and hair on top and behind.
    skin.tube("skin", [((0.0, 1.62, 0.005), 0.055, 0.060, one("head")),
                       ((0.0, 1.66, 0.008), 0.082, 0.090, one("head")),
                       ((0.0, 1.76, 0.004), 0.092, 0.098, one("head")),
                       ((0.0, 1.81, 0.0), 0.078, 0.086, one("head"))])
    skin.tube("hair", [((0.0, 1.775, -0.006), 0.099, 0.104, one("head")),
                       ((0.0, 1.825, -0.006), 0.090, 0.098, one("head")),
                       ((0.0, 1.855, -0.008), 0.048, 0.056, one("head"))])
    skin.box("hair", (0.0, 1.72, -0.085), (0.075, 0.065, 0.024), one("head"))
    skin.box("skin", (0.0, 1.715, 0.108), (0.016, 0.022, 0.018), one("head"))
    for s in (1.0, -1.0):
        skin.box("hair", (s * 0.033, 1.745, 0.100), (0.014, 0.009, 0.006), one("head"))

    for side in ("L", "R"):
        upper, fore, hand = "upperarm." + side, "forearm." + side, "hand." + side
        skin.tube("shirt", [(add3(REST[upper], (0.0, 0.03, 0.0)), 0.058, 0.058, half("chest", upper)),
                            (between(upper, fore, 0.25), 0.054, 0.054, one(upper)),
                            (between(upper, fore, 0.60), 0.048, 0.048, one(upper))], cap_last=True)
        skin.tube("skin", [(between(upper, fore, 0.55), 0.040, 0.040, one(upper)),
                           (REST[fore], 0.040, 0.040, half(upper, fore)),
                           (between(fore, hand, 0.35), 0.042, 0.042, one(fore)),
                           (REST[hand], 0.028, 0.028, half(fore, hand))])
        # The hand: flat, thin across the body.
        skin.tube("skin", [(REST[hand], 0.022, 0.036, half(fore, hand)),
                           (add3(REST[hand], (0.0, -0.06, 0.0)), 0.022, 0.044, one(hand)),
                           (add3(REST[hand], (0.0, -0.12, 0.0)), 0.014, 0.026, one(hand))])

        thigh, shin, foot, toe = "thigh." + side, "shin." + side, "foot." + side, "toe." + side
        skin.tube("trousers", [(add3(REST[thigh], (0.0, 0.03, 0.0)), 0.078, 0.082, half("hips", thigh)),
                               (between(thigh, shin, 0.30), 0.074, 0.078, one(thigh)),
                               (REST[shin], 0.054, 0.056, half(thigh, shin)),
                               (between(shin, foot, 0.30), 0.056, 0.060, one(shin)),
                               (add3(REST[foot], (0.0, 0.03, 0.0)), 0.038, 0.040, half(shin, foot))])
        x = REST[foot][0]
        skin.tube("shoes", [((x, 0.125, 0.0), 0.044, 0.048, half(shin, foot)),
                            ((x, 0.070, 0.005), 0.050, 0.062, one(foot)),
                            ((x, 0.028, 0.012), 0.052, 0.074, one(foot))])
        # The sole, the heel to the toe: its bottom is the floor.
        skin.box("shoes", (x, SOLE + 0.020, 0.062), (0.052, 0.020, 0.122), one(foot))
    return skin


# ---- the clips ------------------------------------------------------------------------------------------------------------------------

def sole_points(side):
    """The corners of the sole, in the foot joint's frame at rest."""
    foot = REST["foot." + side]
    points = []
    for dx in (-0.052, 0.052):
        for z in (0.062 - 0.122, 0.062 + 0.122):
            points.append(sub3((foot[0] + dx, SOLE, z), foot))
    return points


def lowest_sole(rotations, hips_at):
    """The lowest point of either sole with these local rotations and the hips at hips_at."""
    placed = {}

    def place(name):
        if name in placed:
            return placed[name]
        index = INDEX[name]
        parent = JOINTS[index][1]
        local_q = rotations.get(name, IDENTITY)
        if not parent:
            placed[name] = (hips_at, local_q)
        else:
            at, q = place(parent)
            offset = sub3(REST[name], REST[parent])
            placed[name] = (add3(at, quat_rotate(q, offset)), quat_mul(q, local_q))
        return placed[name]

    low = None
    for side in ("L", "R"):
        at, q = place("foot." + side)
        for point in sole_points(side):
            y = add3(at, quat_rotate(q, point))[1]
            low = y if low is None or y < low else low
    return low


def grounded(rotations, sway):
    """The hips' translation that puts the lower sole on the floor, `sway` units to the side."""
    hips = (sway, REST["hips"][1], 0.0)
    return (sway, hips[1] - (lowest_sole(rotations, hips) - SOLE), 0.0)


def walk_pose(p):
    """p in [0, 1): the left foot strikes forward at 0."""
    c = cosine(2.0 * PI * p)
    s = sine(2.0 * PI * p)
    q = {}
    twist = 6.0 * c
    q["hips"] = quat_axis(Y, -twist)
    q["spine"] = quat_mul(quat_axis(Y, 1.6 * twist), quat_axis(X, 4.0))
    q["chest"] = quat_axis(Y, 0.8 * twist)
    q["head"] = quat_mul(quat_axis(Y, -1.4 * twist), quat_axis(X, -3.0))
    for side, phase in (("L", 0.0), ("R", 0.5)):
        at = p + phase
        swing = 27.0 * cosine(2.0 * PI * at)
        lift = sine(2.0 * PI * (at - 0.5))  # above 0 while the leg swings forward
        knee = 6.0 + 58.0 * (lift if lift > 0.0 else 0.0)
        q["thigh." + side] = quat_axis(X, -swing - 0.25 * (knee - 6.0))  # a forward swing turns about -X
        q["shin." + side] = quat_axis(X, knee)
        q["foot." + side] = quat_axis(X, 0.75 * swing - 0.6 * (knee - 6.0))
        arm = 24.0 * cosine(2.0 * PI * at)  # opposite to the leg of its side
        forward = -cosine(2.0 * PI * at)
        out = 3.0 if side == "L" else -3.0
        q["upperarm." + side] = quat_mul(quat_axis(Z, out), quat_axis(X, arm))
        q["forearm." + side] = quat_axis(X, -(16.0 + 18.0 * (forward if forward > 0.0 else 0.0)))
    return q, grounded(q, 0.012 * s)


def flinch_pose(k):
    """k: how far into the knock, 0 standing and 1 the worst of it."""
    q = {}
    q["hips"] = quat_axis(Y, -5.0 * k)
    q["spine"] = quat_mul(quat_axis(Y, -12.0 * k), quat_axis(X, -16.0 * k))
    q["chest"] = quat_axis(X, -12.0 * k)
    q["head"] = quat_mul(quat_axis(Y, 16.0 * k), quat_axis(X, -22.0 * k))
    for side, s in (("L", 1.0), ("R", -1.0)):
        q["thigh." + side] = quat_axis(X, -18.0 * k)
        q["shin." + side] = quat_axis(X, 36.0 * k)
        q["foot." + side] = quat_axis(X, -18.0 * k)
        q["upperarm." + side] = quat_mul(quat_axis(Z, s * 48.0 * k), quat_axis(X, -20.0 * k))
        q["forearm." + side] = quat_axis(X, -(8.0 + 60.0 * k))
    return q, grounded(q, 0.0)


def clip(name, times, poses):
    """A clip from whole poses: a rotation channel for every joint any pose turns, and the hips' translation."""
    turned = []
    for q, _ in poses:
        for joint in q:
            if joint not in turned:
                turned.append(joint)
    channels = [("translation", "hips", [hips for _, hips in poses])]
    for joint in turned:
        channels.append(("rotation", joint, [q.get(joint, IDENTITY) for q, _ in poses]))
    return name, times, channels


def clips():
    steps = 20
    walk_times = [i / steps for i in range(steps + 1)]
    walk = clip("Walk", walk_times, [walk_pose((i % steps) / steps) for i in range(steps + 1)])
    knock = [(0.0, 0.0), (0.05, 0.75), (0.10, 1.0), (0.18, 0.9), (0.30, 0.55), (0.45, 0.2), (0.60, 0.0)]
    flinch = clip("Flinch", [t for t, _ in knock], [flinch_pose(k) for _, k in knock])
    return [walk, flinch]


# ---- the file -------------------------------------------------------------------------------------------------------------------------

MATERIALS = {
    "skin": [0.72, 0.45, 0.32, 1.0],
    "shirt": [0.05, 0.18, 0.55, 1.0],
    "trousers": [0.09, 0.10, 0.13, 1.0],
    "shoes": [0.22, 0.09, 0.03, 1.0],
    "hair": [0.05, 0.025, 0.012, 1.0],
}


def gltf():
    blob = bytearray()
    views, accessors = [], []

    def add(data, fmt, component, kind, target=None, minmax=False):
        while len(blob) % 4:
            blob.append(0)
        start = len(blob)
        for item in data:
            blob.extend(struct.pack("<" + fmt, *item))
        view = {"buffer": 0, "byteOffset": start, "byteLength": len(blob) - start}
        if target:
            view["target"] = target
        views.append(view)
        accessor = {"bufferView": len(views) - 1, "componentType": component, "count": len(data), "type": kind}
        if minmax:
            columns = len(data[0])
            accessor["min"] = [min(item[c] for item in data) for c in range(columns)]
            accessor["max"] = [max(item[c] for item in data) for c in range(columns)]
        accessors.append(accessor)
        return len(accessors) - 1

    def rounded(items):
        return [tuple(tidy(v) for v in item) for item in items]

    skin = body()
    primitives = []
    materials = []
    for name in skin.order:
        vertices = skin.parts[name]
        positions = rounded([point for point, _, _ in vertices])
        normals = rounded([normal for _, normal, _ in vertices])
        joints, weights = [], []
        for _, _, influences in vertices:
            padded = list(influences) + [(0, 0.0)] * (4 - len(influences))
            joints.append(tuple(j for j, _ in padded))
            weights.append(tuple(w for _, w in padded))
        primitives.append({
            "attributes": {
                "POSITION": add(positions, "3f", 5126, "VEC3", 34962, minmax=True),
                "NORMAL": add(normals, "3f", 5126, "VEC3", 34962),
                "JOINTS_0": add(joints, "4B", 5121, "VEC4", 34962),
                "WEIGHTS_0": add(weights, "4f", 5126, "VEC4", 34962),
            },
            "indices": add([(i,) for i in range(len(vertices))], "H", 5123, "SCALAR", 34963),
            "material": len(materials),
            "mode": 4,
        })
        materials.append({"name": name, "pbrMetallicRoughness": {
            "baseColorFactor": MATERIALS[name], "metallicFactor": 0.0, "roughnessFactor": 0.85}})

    inverse_bind = []
    for _, _, at in JOINTS:
        inverse_bind.append((1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0,
                             tidy(-at[0]), tidy(-at[1]), tidy(-at[2]), 1.0))
    bind = add(inverse_bind, "16f", 5126, "MAT4")

    # Node 0 is the mesh; node 1 + i is joint i.
    nodes = [{"name": "Humanoid", "mesh": 0, "skin": 0}]
    for i, (name, parent, at) in enumerate(JOINTS):
        offset = sub3(at, REST[parent]) if parent else at
        node = {"name": name, "translation": [tidy(v) for v in offset]}
        children = [1 + j for j, (_, p, _) in enumerate(JOINTS) if p == name]
        if children:
            node["children"] = children
        nodes.append(node)

    animations = []
    for name, times, channels in clips():
        time_accessor = add([(tidy(t),) for t in times], "f", 5126, "SCALAR", minmax=True)
        samplers, targets = [], []
        for path, joint, values in channels:
            fmt, kind = ("3f", "VEC3") if path == "translation" else ("4f", "VEC4")
            samplers.append({"input": time_accessor, "output": add(rounded(values), fmt, 5126, kind), "interpolation": "LINEAR"})
            targets.append({"sampler": len(samplers) - 1, "target": {"node": 1 + INDEX[joint], "path": path}})
        animations.append({"name": name, "samplers": samplers, "channels": targets})

    return {
        "asset": {"version": "2.0", "generator": "tools/make_humanoid.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1]}],
        "nodes": nodes,
        "meshes": [{"name": "Humanoid", "primitives": primitives}],
        "materials": materials,
        "skins": [{"inverseBindMatrices": bind, "joints": list(range(1, len(JOINTS) + 1)), "skeleton": 1}],
        "animations": animations,
        "accessors": accessors,
        "bufferViews": views,
        "buffers": [{"byteLength": len(blob),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(bytes(blob)).decode("ascii")}],
    }


def main():
    parser = argparse.ArgumentParser(description="The ragdoll host's humanoid.")
    parser.add_argument("--check", action="store_true", help="write nothing; fail when " + OUT + " differs from what this makes")
    arguments = parser.parse_args()
    text = json.dumps(gltf(), separators=(",", ":")) + "\n"
    data = text.encode("ascii")
    if arguments.check:
        with open(OUT, "rb") as handle:
            same = handle.read() == data
        print("%s: %s" % (OUT, "as this script makes it" if same else "DIFFERS from what this script makes"))
        return 0 if same else 1
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as handle:
        handle.write(data)
    skin = body()
    print("%s: %d bytes, %d joints, %d triangles" % (OUT, len(data), len(JOINTS), sum(len(v) for v in skin.parts.values()) // 3))
    return 0


if __name__ == "__main__":
    sys.exit(main())
