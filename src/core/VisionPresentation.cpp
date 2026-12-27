#include "core/VisionPresentation.hpp"

#include <algorithm>

#include "core/Components.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SpatialIndex.hpp"

namespace Supersonic {

namespace {

// How far a parent chain is walked for an ancestor the fog hides: a bound, so that a chain that loops ends.
constexpr int kMaxDepth = 64;

// The units the last Apply hid, ascending by handle, in the registry's context. Presentation: in no hash and no file.
struct HiddenUnits {
    std::vector<entt::entity> units;
    FogExtras extras;   // what they take with them (FogHider::extras at that Apply)
};

bool handleBefore(entt::entity a, entt::entity b) { return entt::to_integral(a) < entt::to_integral(b); }

// What an entity goes with, one step up: a ragdoll's bone body with the ragdoll's unit (it has no parent of its own, HP8), anything else with its hierarchy parent.
entt::entity above(const entt::registry& registry, entt::entity entity) {
    if (const auto* bone = registry.try_get<RagdollBoneComponent>(entity)) return bone->owner;
    const auto* link = registry.try_get<HierarchyComponent>(entity);
    return link != nullptr ? link->parent : entt::null;
}

} // namespace

bool FogHides(const entt::registry& registry, entt::entity entity) {
    const HiddenUnits* hidden = registry.ctx().find<const HiddenUnits>();
    if (hidden == nullptr || hidden->units.empty()) return false;
    for (int depth = 0; depth <= kMaxDepth && entity != entt::null && registry.valid(entity); ++depth) {
        if (std::binary_search(hidden->units.begin(), hidden->units.end(), entity, handleBefore)) return true;
        entity = above(registry, entity);
    }
    return false;
}

bool FogAsks(const entt::registry& registry, bool FogExtras::*part) {
    const HiddenUnits* hidden = registry.ctx().find<const HiddenUnits>();
    return hidden != nullptr && hidden->extras.*part;
}

bool FogHidesPart(const entt::registry& registry, entt::entity entity, bool FogExtras::*part) {
    return FogAsks(registry, part) && FogHides(registry, entity);
}

void FogHider::Apply(entt::registry& registry, uint32_t viewTeam) {
    const VisionState* state = VisionSystem::Find(registry);
    if (state == nullptr || viewTeam >= state->Config().teams) {
        Restore(registry);
        return;
    }
    const auto unseen = [&](entt::entity entity) {
        return registry.all_of<VisionComponent>(entity) && !VisionSystem::Sees(registry, viewTeam, entity);
    };
    const auto underUnseen = [&](entt::entity entity) {
        entt::entity up = above(registry, entity);
        for (int depth = 0; depth < kMaxDepth && up != entt::null && registry.valid(up); ++depth) {
            if (unseen(up)) return true;
            up = above(registry, up);
        }
        return false;
    };

    // An effect that belongs to a unit (FogOwnerComponent) is hidden while the unit is: asked again while the owner is there, kept once it is gone. Ascending by handle, for the walk below.
    std::vector<entt::entity> ownedUnseen;
    for (auto [entity, owned] : registry.view<FogOwnerComponent>().each()) {
        if (registry.valid(owned.owner)) owned.unseen = unseen(owned.owner) || underUnseen(owned.owner);
        if (owned.unseen) ownedUnseen.push_back(entity);
    }
    std::sort(ownedUnseen.begin(), ownedUnseen.end(), handleBefore);
    const auto underOwned = [&](entt::entity entity) {
        if (ownedUnseen.empty()) return false;
        for (int depth = 0; depth <= kMaxDepth && entity != entt::null && registry.valid(entity); ++depth) {
            if (std::binary_search(ownedUnseen.begin(), ownedUnseen.end(), entity, handleBefore)) return true;
            entity = above(registry, entity);
        }
        return false;
    };

    std::vector<Hidden> hidden;
    for (auto [entity, renderable] : registry.view<RenderableComponent>().each()) {
        const bool unit = registry.all_of<VisionComponent>(entity);
        const bool hide = underOwned(entity) || underUnseen(entity) || (unit && unseen(entity));
        const auto was = std::lower_bound(m_hidden.begin(), m_hidden.end(), entity,
                                          [](const Hidden& one, entt::entity e) { return entt::to_integral(one.entity) < entt::to_integral(e); });
        const bool mine = was != m_hidden.end() && was->entity == entity && was->key == SpatialKey(registry, entity);
        if (hide) {
            // What was already invisible is the game's, unless it is a unit, whose visibility is the fog's.
            if (unit || renderable.isVisible || mine) hidden.push_back({entity, SpatialKey(registry, entity)});
            renderable.isVisible = false;
        } else if (unit || mine) {
            renderable.isVisible = true;
        }
    }
    std::sort(hidden.begin(), hidden.end(), [](const Hidden& a, const Hidden& b) { return handleBefore(a.entity, b.entity); });
    m_hidden = std::move(hidden);

    HiddenUnits units;
    units.extras = extras;
    for (const entt::entity entity : registry.view<VisionComponent>()) {
        if (unseen(entity)) units.units.push_back(entity);
    }
    units.units.insert(units.units.end(), ownedUnseen.begin(), ownedUnseen.end());
    std::sort(units.units.begin(), units.units.end(), handleBefore);
    units.units.erase(std::unique(units.units.begin(), units.units.end()), units.units.end());
    registry.ctx().insert_or_assign<HiddenUnits>(std::move(units));
}

void FogHider::Restore(entt::registry& registry) {
    for (const Hidden& one : m_hidden) {
        if (!registry.valid(one.entity) || SpatialKey(registry, one.entity) != one.key) continue;
        if (auto* renderable = registry.try_get<RenderableComponent>(one.entity)) renderable->isVisible = true;
    }
    m_hidden.clear();
    registry.ctx().erase<HiddenUnits>();
}

bool ComposeFog(const VisionState& state, uint32_t team, const FogColours& colours, bool smooth, FogImage& out) {
    out = FogImage{};
    const VisionGrid& grid = state.Grid();
    if (team >= state.Config().teams) return false;
    const uint32_t width = grid.Width();
    const uint32_t height = grid.Height();
    std::vector<uint8_t> cells(static_cast<size_t>(width) * height * 4);
    size_t at = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const int32_t cx = static_cast<int32_t>(x);
            const int32_t cy = static_cast<int32_t>(y);
            const std::array<uint8_t, 4>& colour =
                grid.Visible(team, cx, cy) ? colours.visible : (grid.Explored(team, cx, cy) ? colours.explored : colours.unexplored);
            for (uint8_t channel : colour) cells[at++] = channel;
        }
    }
    if (!smooth) {
        out.width = width;
        out.height = height;
        out.rgba = std::move(cells);
        return true;
    }
    out.width = width * 2;
    out.height = height * 2;
    out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
    const int64_t lastX = static_cast<int64_t>(out.width) - 1;
    const int64_t lastY = static_cast<int64_t>(out.height) - 1;
    at = 0;
    for (int64_t y = 0; y <= lastY; ++y) {
        for (int64_t x = 0; x <= lastX; ++x) {
            uint32_t sum[4] = {0, 0, 0, 0};
            for (int64_t dy = -1; dy <= 1; ++dy) {
                const size_t row = static_cast<size_t>(std::clamp<int64_t>(y + dy, 0, lastY) / 2) * width;
                for (int64_t dx = -1; dx <= 1; ++dx) {
                    const uint8_t* cell = &cells[(row + static_cast<size_t>(std::clamp<int64_t>(x + dx, 0, lastX) / 2)) * 4];
                    for (int c = 0; c < 4; ++c) sum[c] += cell[c];
                }
            }
            for (int c = 0; c < 4; ++c) out.rgba[at++] = static_cast<uint8_t>((sum[c] + 4) / 9);
        }
    }
    return true;
}

void BuildFogOverlayMesh(const VisionState& state, float lift, MeshData& out) {
    out.clear();
    const VisionConfig& config = state.Config();
    const VisionGrid& grid = state.Grid();
    const uint32_t width = grid.Width();
    const uint32_t height = grid.Height();
    const bool xy = config.bounds.plane == NavBounds::Plane::XY;
    const float cell = config.bounds.cellSize;
    const glm::vec3 normal = xy ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    out.vertices.reserve(static_cast<size_t>(width + 1) * (height + 1));
    for (uint32_t j = 0; j <= height; ++j) {
        for (uint32_t i = 0; i <= width; ++i) {
            // The highest ground of the (up to four) cells that meet at this corner, so that the overlay does not sink into a slope.
            int32_t ground = INT32_MIN;
            for (int32_t y = static_cast<int32_t>(j) - 1; y <= static_cast<int32_t>(j); ++y) {
                for (int32_t x = static_cast<int32_t>(i) - 1; x <= static_cast<int32_t>(i); ++x) {
                    if (grid.Contains(x, y)) ground = std::max(ground, grid.GroundAt(x, y));
                }
            }
            Vertex v{};
            const float across = config.bounds.origin.x + static_cast<float>(i) * cell;
            v.pos = xy ? glm::vec3(across, config.bounds.origin.y - static_cast<float>(j) * cell, config.bounds.origin.z + lift)
                       : glm::vec3(across, static_cast<float>(ground) / 1000.0f + lift, config.bounds.origin.z + static_cast<float>(j) * cell);
            v.normal = normal;
            v.texCoord = glm::vec2(static_cast<float>(i) / static_cast<float>(width), static_cast<float>(j) / static_cast<float>(height));
            v.color = glm::vec4(1.0f);
            out.vertices.push_back(v);
        }
    }
    out.indices.reserve(static_cast<size_t>(width) * height * 6);
    for (uint32_t j = 0; j < height; ++j) {
        for (uint32_t i = 0; i < width; ++i) {
            const uint32_t topLeft = j * (width + 1) + i;
            const uint32_t bottomLeft = topLeft + width + 1;
            for (const uint32_t index : {topLeft, bottomLeft, topLeft + 1, topLeft + 1, bottomLeft, bottomLeft + 1}) out.indices.push_back(index);
        }
    }
    out.computeTangents();
    out.computeBounds();
}

} // namespace Supersonic
