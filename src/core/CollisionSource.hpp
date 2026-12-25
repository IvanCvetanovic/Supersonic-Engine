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
bool LoadCollisionPoints(const char* who, const std::string& primitive, const std::string& path, std::vector<glm::vec3>& out,
                         std::vector<uint32_t>& outIndices);

} // namespace Supersonic
