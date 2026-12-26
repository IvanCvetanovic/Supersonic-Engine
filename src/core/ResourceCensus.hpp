#pragma once

#include <entt/entt.hpp>

#include "core/ResourceLedger.hpp"

namespace Supersonic {

namespace ResourceCensus {

// Who names each asset of the loaded world (card HU13): every scene in the registry, switched-off entities included, and the effects world beside it. Paths come from
// core/AssetRefs.hpp (every path field, the Bulk tier and a cue's clips), ids from what draws: renderables, levels of detail, emitters, beams and decals, plus the
// screen overlay's quads. Read only; it makes the registry's sound cue library if a cue has to be read.
ResourceReferences Collect(entt::registry& registry);

} // namespace ResourceCensus

} // namespace Supersonic
