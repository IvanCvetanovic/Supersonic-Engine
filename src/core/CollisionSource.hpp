#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

// The positions and triangle indices a collider is built from: a model file (`path`, a .gltf or .glb with every submesh merged into one index space,
// or a .obj), else one of the built-in primitives ("Cube", "Box", "Sphere", "Plane") at the sizes the visible mesh is generated at. False when the
// source cannot be read or is not one of these, said in the log under `who`. Shared by the hull cache and the triangle-mesh cache (HP11), so the two
// colliders read the same geometry from the same file.
//
// The materials a model file names, for a mesh collider (HP14): `names` (the first is "", no material), and for every three of the indices the place in it of that triangle's material. Both
// empty for a primitive and for a file that names none.
struct CollisionMaterials {
    std::vector<std::string> names;
    std::vector<uint32_t> triangles;
};

// `keepFronts` is for a collider whose faces are one-sided: the triangles of a glTF node that mirrors its mesh are wound back, so that their fronts
// face where the file says. (A hull has no use for it: it is made of the points.)
bool LoadCollisionPoints(const char* who, const std::string& primitive, const std::string& path, std::vector<glm::vec3>& out,
                         std::vector<uint32_t>& outIndices, bool keepFronts = false, CollisionMaterials* materials = nullptr);

} // namespace Supersonic
