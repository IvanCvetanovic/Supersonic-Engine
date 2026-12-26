#!/usr/bin/env python3
"""Writes tests/fixtures/crowd_rig.gltf and skin_crowd.scene (HK1).

A square prism of 100 joints in a chain (a ring of four vertices per joint boundary, the whole ring weighted to one joint), with one clip,
"Sway", that bends it by 0.9 degrees a joint (89 degrees at the middle of the two seconds), and a scene of 13 of them: 1,300 joint matrices,
past the 1,024 the palette once held and well inside today's 8,192. The bytes depend on nothing but this file, so a run rewrites the same two
files; they are committed, and `tools/fixtures.py` renders the scene.

    python3 tools/make_crowd_rig.py          (from the repository root)

With --budget it writes only tests/smoke/anim_budget.scene, the scene of the animation budget's picture check (HS14).

With --crowd it writes nothing of that: it makes a skinned crowd to TIME and look at on a real GPU (the card HK1's local rows),
<out>/crowd_rig.gltf and <out>/crowd_<N>.scene, N units of --joints joints each (20 by default, so N times 20 matrices) in a
grid, swaying out of step, under one sun. The paths in the scene are relative to the repository root, so <out> is inside it.

    python3 tools/make_crowd_rig.py --crowd 400 --out skin_crowd_out
    ./build/SupersonicEngine --hidden --fixed-step --frames 300 --window 1920x1080 --gpu-timers --scene skin_crowd_out/crowd_400.scene
"""

import argparse
import base64
import json
import math
import os
import struct

JOINTS = 100
STEP = 0.04
RADIUS = 0.12
BEND = math.radians(0.9)
TOWERS = 13


def buffers(count=JOINTS, step=STEP, radius=RADIUS, bend=BEND):
    rings = count + 1
    positions, normals, joints, weights, indices = [], [], [], [], []
    corners = [(1, 1), (-1, 1), (-1, -1), (1, -1)]
    for i in range(rings):
        for cx, cz in corners:
            positions.append((cx * radius, i * step, cz * radius))
            normals.append((cx / math.sqrt(2.0), 0.0, cz / math.sqrt(2.0)))
            joints.append((min(i, count - 1), 0, 0, 0))
            weights.append((1.0, 0.0, 0.0, 0.0))
    for i in range(count):
        for s in range(4):
            a, b = i * 4 + s, i * 4 + (s + 1) % 4
            indices += [a, a + 4, b + 4, a, b + 4, b]
    top = count * 4
    indices += [top, top + 1, top + 2, top, top + 2, top + 3]
    inverse_bind = []
    for j in range(count):
        inverse_bind.append((1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -j * step, 0, 1))
    times = [0.0, 1.0, 2.0]
    half = bend / 2.0
    rotations = [(0.0, 0.0, 0.0, 1.0), (0.0, 0.0, math.sin(half), math.cos(half)), (0.0, 0.0, 0.0, 1.0)]
    return positions, normals, joints, weights, indices, inverse_bind, times, rotations


def gltf(count=JOINTS, step=STEP, radius=RADIUS, bend=BEND):
    positions, normals, joints, weights, indices, inverse_bind, times, rotations = buffers(count, step, radius, bend)
    blob = bytearray()
    views, accessors = [], []

    def add(data, fmt, count, component, kind, target=None, minmax=None):
        while len(blob) % 4:
            blob.append(0)
        start = len(blob)
        for item in data:
            blob.extend(struct.pack("<" + fmt, *item))
        view = {"buffer": 0, "byteOffset": start, "byteLength": len(blob) - start}
        if target:
            view["target"] = target
        views.append(view)
        accessor = {"bufferView": len(views) - 1, "componentType": component, "count": count, "type": kind}
        if minmax:
            accessor["min"], accessor["max"] = minmax
        accessors.append(accessor)
        return len(accessors) - 1

    box = ([-radius, 0.0, -radius], [radius, count * step, radius])
    pos = add(positions, "3f", len(positions), 5126, "VEC3", 34962, box)
    nrm = add(normals, "3f", len(normals), 5126, "VEC3", 34962)
    jnt = add(joints, "4B", len(joints), 5121, "VEC4", 34962)
    wgt = add(weights, "4f", len(weights), 5126, "VEC4", 34962)
    idx = add([(i,) for i in indices], "H", len(indices), 5123, "SCALAR", 34963)
    ibm = add(inverse_bind, "16f", len(inverse_bind), 5126, "MAT4")
    tim = add([(t,) for t in times], "f", len(times), 5126, "SCALAR", None, ([times[0]], [times[-1]]))
    rot = add(rotations, "4f", len(rotations), 5126, "VEC4")

    nodes = [{"name": "Mesh", "mesh": 0, "skin": 0}]
    for j in range(count):
        node = {"name": "j%d" % j, "translation": [0.0, step if j else 0.0, 0.0]}
        if j + 1 < count:
            node["children"] = [j + 2]
        nodes.append(node)

    return {
        "asset": {"version": "2.0", "generator": "tools/make_crowd_rig.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1]}],
        "nodes": nodes,
        "meshes": [{"primitives": [{"attributes": {"POSITION": pos, "NORMAL": nrm, "JOINTS_0": jnt, "WEIGHTS_0": wgt},
                                    "indices": idx, "mode": 4}]}],
        "skins": [{"inverseBindMatrices": ibm, "joints": list(range(1, count + 1)), "skeleton": 1}],
        "animations": [{
            "name": "Sway",
            "samplers": [{"input": tim, "output": rot, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": j + 1, "path": "rotation"}} for j in range(1, count)],
        }],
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


def scene():
    entities = [
        entity("Main Camera", [0, 4.0, 15.0], {
            "Camera": {"FOV": 45, "NearPlane": 0.1, "FarPlane": 100, "Position": [0, 4.0, 15.0], "Yaw": -90, "Pitch": -10,
                       "IsPrimary": True, "FlyControls": False},
            "HasRenderable": False}),
        entity("Sun", [0, 0, 0], {
            "Light": {"Type": 0, "Direction": [0.55, 0.8, 0.5], "Color": [1, 0.97, 0.9], "Ambient": [0.05, 0.055, 0.07],
                      "AmbientGround": [0.04, 0.035, 0.03], "Intensity": 1.8, "Range": 40, "InnerAngle": 0.35, "OuterAngle": 0.52,
                      "CastsShadow": True},
            "HasRenderable": False}),
        entity("Floor", [0, 0, 0], {
            "Transform": {"Position": [0, 0, 0], "Rotation": [0, 0, 0], "Scale": [30, 1, 30]},
            "Mesh": {"Primitive": "Plane", "Path": ""}, "Material": material([0.62, 0.62, 0.64, 1], 0.7),
            "Renderable": {"Visible": True, "CastsShadow": True}, "HasRenderable": True}),
    ]
    for i in range(TOWERS):
        entities.append(entity("Tower %d" % i, [round((i - (TOWERS - 1) / 2) * 1.4, 2), 0, 0], {
            "Mesh": {"Primitive": "", "Path": "tests/fixtures/crowd_rig.gltf"},
            "Material": material([0.85, 0.55, 0.25, 1] if i % 2 else [0.3, 0.6, 0.85, 1], 0.45),
            "Renderable": {"Visible": True, "CastsShadow": True}, "HasRenderable": True,
            "Animator": {"Clip": "Sway", "Time": 1.0, "Speed": 1, "Loop": True, "BlendDuration": 0.25, "Playing": True}}))
    return {
        "Version": 3, "Scene": "skin_crowd",
        "Physics": {"Gravity": [0, -9.81, 0], "GroundPlane": False, "GroundPlaneY": 0},
        "Environment": {"Hdri": "", "Intensity": 1},
        "Rendering": {"BloomThreshold": 1, "BloomSoftKnee": 0.5, "BloomIntensity": 0.0, "Exposure": 1, "FogDensity": 0,
                      "FogColor": [0.55, 0.6, 0.68]},
        "Entities": entities,
    }


def write_rig(path, rig):
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(rig, handle, separators=(",", ":"))
        handle.write("\n")


def write_scene(path, contents):
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(contents, handle, indent=2)
        handle.write("\n")


def crowd(count, joints, out):
    """N units of `joints` joints, 1.6 units tall, one unit apart, in a grid wider than it is deep, in the camera's view."""
    os.makedirs(out, exist_ok=True)
    rig = "%s/crowd_rig.gltf" % out.replace("\\", "/").rstrip("/")
    write_rig(rig, gltf(joints, 1.6 / joints, 0.15, math.radians(90.0 / joints)))
    columns = int(math.ceil(math.sqrt(count * 2)))
    rows = (count + columns - 1) // columns
    width, depth = columns - 1.0, rows - 1.0
    # Behind the near row, high enough to see over it, pitched at the middle of the grid; a 16:9 window holds every unit.
    distance = 0.75 * width + 4.0
    height = 0.5 * distance + 2.0
    pitch = -math.degrees(math.atan2(height - 0.8, distance + depth / 2.0))
    base = scene()
    camera, sun, floor = base["Entities"][:3]
    for where in (camera["Transform"], camera["Camera"]):
        where["Position"] = [0, round(height, 2), round(distance, 2)]
    camera["Camera"]["Pitch"] = round(pitch, 2)
    camera["Camera"]["FarPlane"] = 200
    floor["Transform"]["Scale"] = [width + 20.0, 1, depth * 2.0 + 20.0]
    units = []
    for i in range(count):
        units.append(entity("Unit %d" % i, [round(i % columns - width / 2.0, 2), 0, -(i // columns)], {
            "Mesh": {"Primitive": "", "Path": rig},
            "Material": material([0.85, 0.55, 0.25, 1] if i % 2 else [0.3, 0.6, 0.85, 1], 0.45),
            "Renderable": {"Visible": True, "CastsShadow": True}, "HasRenderable": True,
            "Animator": {"Clip": "Sway", "Time": round((i % 17) * 0.11, 2), "Speed": 1, "Loop": True, "BlendDuration": 0.25,
                         "Playing": True}}))
    base["Scene"] = "crowd_%d" % count
    base["Entities"] = [camera, sun, floor] + units
    path = "%s/crowd_%d.scene" % (out.replace("\\", "/").rstrip("/"), count)
    write_scene(path, base)
    print("%s: %d units of %d joints, %d matrices" % (path, count, joints, count * joints))


def budget_scene():
    """The scene tools/verify-anim-budget.sh renders (HS14): eight towers in view in two clock groups, and six far to the side that no shadow of theirs reaches."""
    base = scene()
    camera, sun, floor = base["Entities"][:3]
    units = []
    def tower(i, x, z, time, casts):
        units.append(entity("Tower %d" % i, [x, 0, z], {
            "Mesh": {"Primitive": "", "Path": "tests/fixtures/crowd_rig.gltf"},
            "Material": material([0.85, 0.55, 0.25, 1] if i % 2 else [0.3, 0.6, 0.85, 1], 0.45),
            "Renderable": {"Visible": True, "CastsShadow": casts}, "HasRenderable": True,
            "Animator": {"Clip": "Sway", "Time": time, "Speed": 1, "Loop": True, "BlendDuration": 0.25, "Playing": True}}))
    for i in range(8):
        tower(i, round((i - 3.5) * 1.6, 2), 0, 0.6 if i < 4 else 1.3, True)
    for i in range(6):
        tower(8 + i, 60.0 + 1.6 * i, 0, 0.25 if i < 3 else 1.75, False)
    base["Scene"] = "anim_budget"
    base["Entities"] = [camera, sun, floor] + units
    return base


def main():
    parser = argparse.ArgumentParser(description="The skin_crowd fixture, or (--crowd) a skinned crowd to time on a real GPU.")
    parser.add_argument("--crowd", type=int, metavar="N", help="write a crowd of N units into --out instead of the fixture")
    parser.add_argument("--joints", type=int, default=20, help="joints in each unit of the crowd (default 20, 2 to 255)")
    parser.add_argument("--out", default="skin_crowd_out", help="the crowd's folder, relative to the repository root")
    parser.add_argument("--budget", action="store_true", help="write tests/smoke/anim_budget.scene (tools/verify-anim-budget.sh) instead of the fixture")
    arguments = parser.parse_args()
    if arguments.budget:
        write_scene("tests/smoke/anim_budget.scene", budget_scene())
        return
    if arguments.crowd is not None:
        if arguments.crowd < 1 or not 2 <= arguments.joints <= 255:
            parser.error("--crowd takes at least 1 unit and --joints 2 to 255 (a vertex's joint is one byte)")
        crowd(arguments.crowd, arguments.joints, arguments.out)
        return
    write_rig("tests/fixtures/crowd_rig.gltf", gltf())
    write_scene("tests/fixtures/skin_crowd.scene", scene())


if __name__ == "__main__":
    main()
