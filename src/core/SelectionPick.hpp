#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/Raycast.hpp"
#include "core/SpatialIndex.hpp"
#include "core/UICanvas.hpp"

namespace Supersonic {

// Picking units for a selection, over a SpatialIndex the game rebuilt (card HS11). These replace Raycast::PickEntity for a game:
// that one walks every drawable and tests render bounds, which is what the editor wants.
//
// PRESENTATION ONLY. They read the registry, the index and the camera and write nothing; what a game does with the answer
// (core/SelectionSet, a command) is its own. The index is a SNAPSHOT: a unit is picked where the last Rebuild saw it (a game
// may Rebuild right before it picks, when the drawn positions are wanted), and one destroyed or switched off since is not
// picked at all.
//
// ELIGIBILITY is what the game puts in the index: its Rebuild leaves the unselectable out, gives each entry a mask of its
// team or kind, and a radius. So there is no SelectableComponent. A unit the fog hides (core/VisionPresentation.hpp,
// FogHides) is never picked, whatever the index holds.

// The view a game draws: ViewportInfo::rect, in the coordinates the pointer is reported in. The camera is used as it stands,
// which is how the renderer draws it (the engine gives it the view's aspect).

// What a pick is allowed to take. Namespace scope: see SelectionPruneRules in SelectionSet.hpp.
struct SelectionFilter {
    // Matched against SpatialShape::mask: the game's team or type bits.
    uint32_t layerMask{kQueryAllLayers};

    // Anything else the game knows (team, type, a garrisoned unit). Empty takes all.
    std::function<bool(entt::entity)> accept;

    // Added to every entry's position, for a unit whose origin is at its feet.
    glm::vec3 centreOffset{0.0f};

    // Click only: the sphere is at least this big, in world units, so a point entry or a tiny one can be clicked.
    float minRadius{0.0f};

    // Click only: units whose sphere is met farther than this along the ray are not picked (the distance of a terrain
    // pick, so a unit behind a hill is not). World units.
    float maxDistance{std::numeric_limits<float>::infinity()};
};

struct SelectionHit {
    entt::entity entity{entt::null};
    // Along the ray to the sphere's surface; 0 when the ray starts inside it.
    float distance{0.0f};
};

class SelectionPick {
public:
    // The nearest unit whose sphere (the entry's radius, at least filter.minRadius) the ray meets, ties by stable id. A point
    // entry with no minRadius has no sphere. The direction need not be unit length.
    static std::optional<SelectionHit> ClickPick(const SpatialIndex& index, const entt::registry& registry, const Ray& ray,
                                                 const SelectionFilter& filter = SelectionFilter{});

    // ClickPick through the pixel `screenPoint` of the view. Nothing for a point outside the view or a view with no size.
    static std::optional<SelectionHit> ClickPickAt(const SpatialIndex& index, const entt::registry& registry,
                                                   const CameraComponent& camera, const UIRect& view, const glm::vec2& screenPoint,
                                                   const SelectionFilter& filter = SelectionFilter{});

    // Appends every unit whose centre is seen inside the screen rectangle between the two corners (given in either order),
    // and inside the view, ascending by stable id. A unit behind the camera or outside its near and far planes is not seen.
    static void BoxPick(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera, const UIRect& view,
                        const glm::vec2& cornerA, const glm::vec2& cornerB, std::vector<entt::entity>& out,
                        const SelectionFilter& filter = SelectionFilter{});

    // Appends every unit in the view whose `typeOf` is that of `of` (the double click), ascending by stable id. Nothing when
    // `of` is not a live unit or there is no typeOf.
    static void SameTypeOnScreen(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera,
                                 const UIRect& view, entt::entity of, const std::function<uint64_t(entt::entity)>& typeOf,
                                 std::vector<entt::entity>& out, const SelectionFilter& filter = SelectionFilter{});
};

} // namespace Supersonic
