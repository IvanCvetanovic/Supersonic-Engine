#pragma once

#include <ostream>
#include <string>

#include <entt/entt.hpp>

#include "core/Json.hpp"

namespace Supersonic {

// The scene's words for curves and path followers (HU8, core/SplineComponents.hpp): the `Spline` and `PathFollower` members of an entity. Its own file, and called from
// ComponentCodec::Write and ::Read by one line each.
//
// A FILE IS NOT TRUSTED. A number that is not finite or not a number, and a word this build does not know, reads as the component's own default for that field, one field
// at a time; a list longer than kMaxSplinePoints is truncated with a warning.
namespace SplineCodec {

// The members the entity has, each a block ending `},\n` at `indent`. Nothing for an entity that has neither.
void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent);

// Applies the node's `Spline` and `PathFollower` members, replacing the component if the entity has one.
void Read(entt::registry& registry, entt::entity entity, const Json::Value& node);

} // namespace SplineCodec

} // namespace Supersonic
