#!/usr/bin/env python3
"""A scene of N quads, each with its OWN albedo file (a 4x4 PNG copied N times), so the asset watcher has N distinct paths to look at.
usage: make_many_textures.py <count> <texture-dir> <scene-path> [invisible]
The paths written into the scene are the ones given (relative to the working directory the engine will run from, or absolute). With `invisible`, every quad but the first is
switched off (`Visible: false`): the textures are still named by the scene, acquired and WATCHED, but the frame draws one quad, so the frame is short and the watcher's row is not
lost in a software rasteriser's time."""
import json, os, struct, sys, zlib
count, texdir, scene = int(sys.argv[1]), sys.argv[2], sys.argv[3]
invisible = len(sys.argv) > 4 and sys.argv[4] == 'invisible'

def png(rgba, w=4, h=4):
    raw = b''.join(b'\x00' + bytes(rgba) * w for _ in range(h))
    def chunk(tag, data):
        c = struct.pack('>I', len(data)) + tag + data
        return c + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')

os.makedirs(texdir, exist_ok=True)
data = png((200, 120, 40, 255))
entities = [{
    "Tag": "Main Camera",
    "Transform": {"Position": [0, 0, 40], "Rotation": [0, 0, 0], "Scale": [1, 1, 1]},
    "Camera": {"FOV": 50, "NearPlane": 0.1, "FarPlane": 200, "Position": [0, 0, 40], "Yaw": -90, "Pitch": 0, "IsPrimary": True, "FlyControls": False, "Orthographic": True, "OrthoHeight": 20},
    "HasRenderable": False}]
side = max(1, int(count ** 0.5))
for i in range(count):
    rel = os.path.join(texdir, 'tex_%04d.png' % i).replace('\\', '/')
    open(rel, 'wb').write(data)
    entities.append({
        "Tag": "Quad %d" % i,
        "Transform": {"Position": [(i % side) * 0.9 - side * 0.45, (i // side) * 0.9 - side * 0.45, 0], "Rotation": [0, 0, 0], "Scale": [0.8, 0.8, 1]},
        "Mesh": {"Primitive": "Quad", "Path": ""},
        "Material": {"Albedo": [1, 1, 1, 1], "AlbedoTexture": rel, "NormalTexture": "", "OrmTexture": "", "OcclusionStrength": 1, "Roughness": 0.5, "Metallic": 0.0, "AO": 1,
                     "Emissive": [0, 0, 0], "EmissiveStrength": 0, "Transparent": False, "AlphaCutoff": 0, "Unlit": True, "Blend": "Alpha", "ClampToEdge": True},
        "Renderable": {"Visible": not (invisible and i > 0), "CastsShadow": False}, "HasRenderable": True})
json.dump({"Version": 3, "Scene": "many_textures", "Physics": {"Gravity": [0, -9.81, 0], "GroundPlane": False, "GroundPlaneY": 0}, "Environment": {"Hdri": "", "Intensity": 1},
           "Rendering": {"BackgroundColor": [0.1, 0.1, 0.15]}, "Entities": entities}, open(scene, 'w'), indent=1)
print('wrote', scene, 'with', count, 'distinct textures in', texdir)
