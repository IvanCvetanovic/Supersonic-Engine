#!/usr/bin/env python3
"""Writes tests/fixtures/lod_high.gltf, lod_mid.gltf, lod_low.gltf and lod.scene (HK3).

Three meshes of the same box (1 x 1 x 1, standing on y = 0), each with two surfaces of its own colours, so that a picture shows which level
was drawn: a red and orange sphere, a green and yellow cube, a blue and cyan pyramid. The scene has three units whose entity mesh is the
sphere, with the cube from 8 units and the pyramid from 12: the near one is about 6 from the camera, the middle one about 9 and the far one
about 15. `test_device` also reads the three models. The bytes depend on nothing but this file; the four files are committed, and
`tools/fixtures.py` renders the scene.

    python3 tools/make_lod_fixture.py          (from the repository root)

With --crowd it writes nothing of that: it makes a scene to TIME on a real GPU (the card HK3's local rows), <out>/crowd_lod.scene and
<out>/crowd_nolod.scene, the same N units in a grid with and without their levels (mid from 15 units, low from 30), the sphere with 2*R*2R
triangles. The paths in the scenes are relative to the repository root, so <out> is inside it.

    python3 tools/make_lod_fixture.py --crowd 2000 --rings 8 --out lod_crowd_out
    ./build/SupersonicEngine --hidden --fixed-step --frames 300 --window 1920x1080 --gpu-timers --scene lod_crowd_out/crowd_lod.scene
"""

import argparse
import base64
import json
import math
import os
import struct

RINGS = 8
SLICES = 16


def sphere():
    """A UV sphere of radius 0.5 centred at y = 0.5, split into its lower and upper halves."""
    halves = []
    for lower, upper in ((0, RINGS // 2), (RINGS // 2, RINGS)):
        positions, normals, indices = [], [], []
        for r in range(lower, upper + 1):
            theta = math.pi * (1.0 - r / RINGS)
            for s in range(SLICES + 1):
                phi = 2.0 * math.pi * s / SLICES
                n = (math.sin(theta) * math.cos(phi), math.cos(theta), -math.sin(theta) * math.sin(phi))
                positions.append((0.5 * n[0], 0.5 + 0.5 * n[1], 0.5 * n[2]))
                normals.append(n)
        for r in range(upper - lower):
            for s in range(SLICES):
                a = r * (SLICES + 1) + s
                b = a + SLICES + 1
                indices += [a, a + 1, b + 1, a, b + 1, b]
        halves.append((positions, normals, indices))
    return halves


def face(corners, normal):
    """A flat polygon, counter-clockwise from outside, as a fan."""
    positions = list(corners)
    indices = []
    for i in range(1, len(corners) - 1):
        indices += [0, i, i + 1]
    return positions, [normal] * len(corners), indices


def merge(faces):
    positions, normals, indices = [], [], []
    for p, n, i in faces:
        indices += [len(positions) + k for k in i]
        positions += p
        normals += n
    return positions, normals, indices


def cube():
    lo, hi = -0.5, 0.5
    top = face([(lo, 1, hi), (hi, 1, hi), (hi, 1, lo), (lo, 1, lo)], (0, 1, 0))
    bottom = face([(lo, 0, lo), (hi, 0, lo), (hi, 0, hi), (lo, 0, hi)], (0, -1, 0))
    front = face([(lo, 0, hi), (hi, 0, hi), (hi, 1, hi), (lo, 1, hi)], (0, 0, 1))
    back = face([(hi, 0, lo), (lo, 0, lo), (lo, 1, lo), (hi, 1, lo)], (0, 0, -1))
    right = face([(hi, 0, hi), (hi, 0, lo), (hi, 1, lo), (hi, 1, hi)], (1, 0, 0))
    left = face([(lo, 0, lo), (lo, 0, hi), (lo, 1, hi), (lo, 1, lo)], (-1, 0, 0))
    return [merge([top, right, left]), merge([front, back, bottom])]


def pyramid():
    lo, hi, apex = -0.5, 0.5, (0.0, 1.0, 0.0)
    s = 1.0 / math.sqrt(5.0)
    front = face([(lo, 0, hi), (hi, 0, hi), apex], (0, s, 2 * s))
    back = face([(hi, 0, lo), (lo, 0, lo), apex], (0, s, -2 * s))
    right = face([(hi, 0, hi), (hi, 0, lo), apex], (2 * s, s, 0))
    left = face([(lo, 0, lo), (lo, 0, hi), apex], (-2 * s, s, 0))
    base = face([(lo, 0, lo), (hi, 0, lo), (hi, 0, hi), (lo, 0, hi)], (0, -1, 0))
    return [merge([front, back]), merge([right, left, base])]


def gltf(surfaces, colours):
    blob = bytearray()
    views, accessors, primitives, materials = [], [], [], []

    def add(data, fmt, component, kind, target, minmax=None):
        while len(blob) % 4:
            blob.append(0)
        start = len(blob)
        for item in data:
            blob.extend(struct.pack("<" + fmt, *item))
        views.append({"buffer": 0, "byteOffset": start, "byteLength": len(blob) - start, "target": target})
        accessor = {"bufferView": len(views) - 1, "componentType": component, "count": len(data), "type": kind}
        if minmax:
            accessor["min"], accessor["max"] = minmax
        accessors.append(accessor)
        return len(accessors) - 1

    for (positions, normals, indices), colour in zip(surfaces, colours):
        box = ([min(p[k] for p in positions) for k in range(3)], [max(p[k] for p in positions) for k in range(3)])
        pos = add(positions, "3f", 5126, "VEC3", 34962, box)
        nrm = add(normals, "3f", 5126, "VEC3", 34962)
        idx = add([(i,) for i in indices], "H", 5123, "SCALAR", 34963)
        materials.append({"pbrMetallicRoughness": {"baseColorFactor": list(colour) + [1.0], "metallicFactor": 0.1, "roughnessFactor": 0.5}})
        primitives.append({"attributes": {"POSITION": pos, "NORMAL": nrm}, "indices": idx, "material": len(materials) - 1, "mode": 4})

    return {
        "asset": {"version": "2.0", "generator": "tools/make_lod_fixture.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Mesh", "mesh": 0}],
        "meshes": [{"primitives": primitives}],
        "materials": materials,
        "accessors": accessors,
        "bufferViews": views,
        "buffers": [{"byteLength": len(blob), "uri": "data:application/octet-stream;base64," + base64.b64encode(bytes(blob)).decode()}],
    }


def material(albedo, roughness):
    return {"Albedo": albedo, "AlbedoTexture": "", "NormalTexture": "", "OrmTexture": "", "OcclusionStrength": 1,
            "Roughness": roughness, "Metallic": 0.1, "AO": 1, "Emissive": [0, 0, 0], "EmissiveStrength": 0,
            "Transparent": False, "AlphaCutoff": 0}


def entity(tag, position, extra):
    node = {"Tag": tag, "Transform": {"Position": position, "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}}
    node.update(extra)
    return node


def unit(tag, position):
    return entity(tag, position, {
        "Mesh": {"Primitive": "", "Path": "tests/fixtures/lod_high.gltf"},
        "Lod": {"Levels": [{"Mesh": "tests/fixtures/lod_mid.gltf", "Distance": 8},
                           {"Mesh": "tests/fixtures/lod_low.gltf", "Distance": 12}]},
        "Material": material([1, 1, 1, 1], 0.5),
        "Renderable": {"Visible": True, "CastsShadow": True}, "HasRenderable": True})


def scene():
    entities = [
        entity("Main Camera", [0, 3.0, 6.0], {
            "Camera": {"FOV": 45, "NearPlane": 0.1, "FarPlane": 100, "Position": [0, 3.0, 6.0], "Yaw": -90, "Pitch": -20,
                       "IsPrimary": True, "FlyControls": False},
            "HasRenderable": False}),
        entity("Sun", [0, 0, 0], {
            "Light": {"Type": 0, "Direction": [0.55, 0.8, 0.5], "Color": [1, 0.97, 0.9], "Ambient": [0.08, 0.085, 0.1],
                      "AmbientGround": [0.06, 0.055, 0.05], "Intensity": 1.6, "Range": 40, "InnerAngle": 0.35, "OuterAngle": 0.52,
                      "CastsShadow": True},
            "HasRenderable": False}),
        entity("Floor", [0, 0, 0], {
            "Transform": {"Position": [0, 0, 0], "Rotation": [0, 0, 0], "Scale": [30, 1, 30]},
            "Mesh": {"Primitive": "Plane", "Path": ""}, "Material": material([0.62, 0.62, 0.64, 1], 0.7),
            "Renderable": {"Visible": True, "CastsShadow": True}, "HasRenderable": True}),
        unit("Near", [-2.0, 0, 1.0]),
        unit("Middle", [0.3, 0, -2.5]),
        unit("Far", [3.0, 0, -8.5]),
    ]
    return {
        "Version": 3, "Scene": "lod",
        "Physics": {"Gravity": [0, -9.81, 0], "GroundPlane": False, "GroundPlaneY": 0},
        "Environment": {"Hdri": "", "Intensity": 1},
        "Rendering": {"BloomThreshold": 1, "BloomSoftKnee": 0.5, "BloomIntensity": 0.0, "Exposure": 1, "FogDensity": 0,
                      "FogColor": [0.55, 0.6, 0.68]},
        "Entities": entities,
    }


def crowd(count, rings, out):
    global RINGS, SLICES
    RINGS, SLICES = rings, 2 * rings
    os.makedirs(out, exist_ok=True)
    high = "%s/sphere_%d.gltf" % (out, rings)
    with open(high, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(gltf(sphere(), ((0.85, 0.10, 0.08), (0.95, 0.55, 0.08))), handle, separators=(",", ":"))
        handle.write("\n")
    columns = int(math.ceil(math.sqrt(count)))
    base = scene()
    # The camera above the near edge of the grid, looking down it, so the units spread over every level; the floor covers the grid.
    camera, sun, floor = base["Entities"][:3]
    for where in (camera["Transform"], camera["Camera"]):
        where["Position"] = [0, 8.0, 6.0]
    camera["Camera"]["FarPlane"] = 200
    floor["Transform"]["Scale"] = [columns * 2.0, 1, columns * 4.0]
    for name, levels in (("crowd_lod", True), ("crowd_nolod", False)):
        units = []
        for i in range(count):
            node = unit("Unit%d" % i, [(i % columns - (columns - 1) / 2.0) * 1.5, 0, -1.5 * (i // columns)])
            node["Mesh"]["Path"] = high
            node["Lod"]["Levels"][0]["Distance"] = 15
            node["Lod"]["Levels"][1]["Distance"] = 30
            if not levels:
                del node["Lod"]
            units.append(node)
        with open("%s/%s.scene" % (out, name), "w", encoding="utf-8", newline="\n") as handle:
            json.dump(dict(base, Scene=name, Entities=[camera, sun, floor] + units), handle, indent=1)
            handle.write("\n")


def main():
    parser = argparse.ArgumentParser(description="Writes the lod fixture, or with --crowd a scene to time.")
    parser.add_argument("--crowd", type=int, metavar="N", help="write a crowd of N units instead of the fixture")
    parser.add_argument("--rings", type=int, default=RINGS, help="the crowd's sphere: an even number of rings (default %(default)s)")
    parser.add_argument("--out", default="lod_crowd_out", help="where the crowd goes, inside the repository (default %(default)s)")
    args = parser.parse_args()
    if args.crowd is not None:
        crowd(args.crowd, args.rings, args.out.replace("\\", "/").rstrip("/"))
        return
    models = (
        ("lod_high", sphere(), ((0.85, 0.10, 0.08), (0.95, 0.55, 0.08))),
        ("lod_mid", cube(), ((0.08, 0.65, 0.12), (0.80, 0.85, 0.10))),
        ("lod_low", pyramid(), ((0.08, 0.22, 0.90), (0.10, 0.75, 0.90))),
    )
    for name, surfaces, colours in models:
        with open("tests/fixtures/%s.gltf" % name, "w", encoding="utf-8", newline="\n") as handle:
            json.dump(gltf(surfaces, colours), handle, separators=(",", ":"))
            handle.write("\n")
    with open("tests/fixtures/lod.scene", "w", encoding="utf-8", newline="\n") as handle:
        json.dump(scene(), handle, indent=2)
        handle.write("\n")


if __name__ == "__main__":
    main()
