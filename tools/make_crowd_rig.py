#!/usr/bin/env python3
"""Writes tests/fixtures/crowd_rig.gltf and skin_crowd.scene (HK1).

A square prism of 100 joints in a chain (a ring of four vertices per joint boundary, the whole ring weighted to one joint), with one clip,
"Sway", that bends it by 0.9 degrees a joint (89 degrees at the middle of the two seconds), and a scene of 13 of them: 1,300 joint matrices,
past the 1,024 the palette once held and well inside today's 8,192. The bytes depend on nothing but this file, so a run rewrites the same two
files; they are committed, and `tools/fixtures.py` renders the scene.

    python3 tools/make_crowd_rig.py          (from the repository root)
"""

import base64
import json
import math
import struct

JOINTS = 100
STEP = 0.04
RADIUS = 0.12
BEND = math.radians(0.9)
TOWERS = 13


def buffers():
    rings = JOINTS + 1
    positions, normals, joints, weights, indices = [], [], [], [], []
    corners = [(1, 1), (-1, 1), (-1, -1), (1, -1)]
    for i in range(rings):
        for cx, cz in corners:
            positions.append((cx * RADIUS, i * STEP, cz * RADIUS))
            normals.append((cx / math.sqrt(2.0), 0.0, cz / math.sqrt(2.0)))
            joints.append((min(i, JOINTS - 1), 0, 0, 0))
            weights.append((1.0, 0.0, 0.0, 0.0))
    for i in range(JOINTS):
        for s in range(4):
            a, b = i * 4 + s, i * 4 + (s + 1) % 4
            indices += [a, a + 4, b + 4, a, b + 4, b]
    top = JOINTS * 4
    indices += [top, top + 1, top + 2, top, top + 2, top + 3]
    inverse_bind = []
    for j in range(JOINTS):
        inverse_bind.append((1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -j * STEP, 0, 1))
    times = [0.0, 1.0, 2.0]
    half = BEND / 2.0
    rotations = [(0.0, 0.0, 0.0, 1.0), (0.0, 0.0, math.sin(half), math.cos(half)), (0.0, 0.0, 0.0, 1.0)]
    return positions, normals, joints, weights, indices, inverse_bind, times, rotations


def gltf():
    positions, normals, joints, weights, indices, inverse_bind, times, rotations = buffers()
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

    box = ([-RADIUS, 0.0, -RADIUS], [RADIUS, JOINTS * STEP, RADIUS])
    pos = add(positions, "3f", len(positions), 5126, "VEC3", 34962, box)
    nrm = add(normals, "3f", len(normals), 5126, "VEC3", 34962)
    jnt = add(joints, "4B", len(joints), 5121, "VEC4", 34962)
    wgt = add(weights, "4f", len(weights), 5126, "VEC4", 34962)
    idx = add([(i,) for i in indices], "H", len(indices), 5123, "SCALAR", 34963)
    ibm = add(inverse_bind, "16f", len(inverse_bind), 5126, "MAT4")
    tim = add([(t,) for t in times], "f", len(times), 5126, "SCALAR", None, ([times[0]], [times[-1]]))
    rot = add(rotations, "4f", len(rotations), 5126, "VEC4")

    nodes = [{"name": "Mesh", "mesh": 0, "skin": 0}]
    for j in range(JOINTS):
        node = {"name": "j%d" % j, "translation": [0.0, STEP if j else 0.0, 0.0]}
        if j + 1 < JOINTS:
            node["children"] = [j + 2]
        nodes.append(node)

    return {
        "asset": {"version": "2.0", "generator": "tools/make_crowd_rig.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1]}],
        "nodes": nodes,
        "meshes": [{"primitives": [{"attributes": {"POSITION": pos, "NORMAL": nrm, "JOINTS_0": jnt, "WEIGHTS_0": wgt},
                                    "indices": idx, "mode": 4}]}],
        "skins": [{"inverseBindMatrices": ibm, "joints": list(range(1, JOINTS + 1)), "skeleton": 1}],
        "animations": [{
            "name": "Sway",
            "samplers": [{"input": tim, "output": rot, "interpolation": "LINEAR"}],
            "channels": [{"sampler": 0, "target": {"node": j + 1, "path": "rotation"}} for j in range(1, JOINTS)],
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


def main():
    with open("tests/fixtures/crowd_rig.gltf", "w", encoding="utf-8", newline="\n") as handle:
        json.dump(gltf(), handle, separators=(",", ":"))
        handle.write("\n")
    with open("tests/fixtures/skin_crowd.scene", "w", encoding="utf-8", newline="\n") as handle:
        json.dump(scene(), handle, indent=2)
        handle.write("\n")


if __name__ == "__main__":
    main()
