#pragma once

#include <ostream>
#include <string>

#include <entt/entt.hpp>

#include "core/Json.hpp"

namespace Supersonic {

// The scene's words for the 3D camera rig (HU18, core/CameraRig3D.hpp): the `CameraRig3D` member of an entity.
//
// What is written is the AUTHORED half and nothing of the runtime one (`state`): Stop, a load, an undo and a duplicate start the rig from nothing, as S16's rig does. A field
// at its default is not written, and an entity with no rig writes nothing. A file is not trusted: a number that is not finite or outside what its field means, and a word
// this build does not know, read as the field's default, one field at a time.
namespace CameraRig3DCodec {

// The `CameraRig3D` block ending `},\n` at `indent`, or nothing.
void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent);

// Applies the node's `CameraRig3D` member, replacing the component. The runtime half is always cleared.
void Read(entt::registry& registry, entt::entity entity, const Json::Value& node);

} // namespace CameraRig3DCodec

} // namespace Supersonic
