#pragma once

#include <ostream>
#include <string>

#include <entt/entt.hpp>

#include "core/Json.hpp"

namespace Supersonic {

// The scene's words for the 2D camera rig (S16, core/CameraFollow.hpp): the `CameraFollow` and `Parallax` members of an entity.
//
// Its own file, and called from ComponentCodec::Write and ::Read by one line each, so that the codec's hot hunk stays small. What
// is written is the AUTHORED half of CameraFollowComponent and nothing of its runtime half (the position, velocity, look-ahead
// and trauma a tick leaves behind): Stop, a load, an undo and a duplicate start the rig from nothing, as a platform's segment
// and a character's state do. A scene that has no rig on any entity is the text it always was.
//
// A FILE IS NOT TRUSTED. A number that is not finite, not a number, or outside what its field means (a negative time, a zero
// frequency, a design size of nothing) reads as the component's own default for that field, one field at a time, and a name this
// build does not know reads as the default of that enum: a hostile or hand-edited scene loads, and never as a camera that
// divides by zero.
namespace CameraRigCodec {

// The members `CameraFollow` and `Parallax` the entity has, each a block ending `},\n` at `indent` (so a caller writes them
// above its last member, as every block of ComponentCodec::Write). Nothing for an entity that has neither. A value that is not
// finite is written as the default of its field, so the file stays loadable; the stream's precision is the caller's.
void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent);

// Applies the node's `CameraFollow` and `Parallax` members to the entity, replacing the component if it has one. The runtime
// half is always cleared.
void Read(entt::registry& registry, entt::entity entity, const Json::Value& node);

} // namespace CameraRigCodec

} // namespace Supersonic
