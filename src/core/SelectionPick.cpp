#include "core/SelectionPick.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/VisionPresentation.hpp"

namespace Supersonic {

namespace {

bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

entt::entity entityOf(const SpatialGrid::Entry& entry) {
    return static_cast<entt::entity>(entry.handle);
}

// The entity an entry stands for, if the filter takes it and it is still there.
entt::entity accepted(const SpatialGrid::Entry& entry, const entt::registry& registry, const SelectionFilter& filter, bool anyOff) {
    if ((filter.layerMask & entry.mask) == 0u) return entt::null;
    const entt::entity entity = entityOf(entry);
    if (!registry.valid(entity)) return entt::null;
    if (anyOff && !Activation::IsActive(registry, entity)) return entt::null;
    if (FogHides(registry, entity)) return entt::null;
    if (filter.accept && !filter.accept(entity)) return entt::null;
    return entity;
}

// Every accepted entry whose centre is seen inside [lo, hi] in screen pixels, ascending by id.
void inRect(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera, const UIRect& view,
            const glm::vec2& lo, const glm::vec2& hi, const SelectionFilter& filter, std::vector<entt::entity>& out) {
    if (!(lo.x <= hi.x && lo.y <= hi.y)) return;   // empty, or not numbers
    const glm::mat4 viewProj = camera.getProjectionMatrix() * camera.getViewMatrix();
    const bool anyOff = Activation::Any(registry);

    struct Seen {
        uint64_t id;
        entt::entity entity;
    };
    std::vector<Seen> seen;
    for (const SpatialGrid::Entry& entry : index.Grid().Entries()) {
        glm::vec3 screen{};
        if (!UICanvas::ProjectToScreen(viewProj, entry.position + filter.centreOffset, view, screen)) continue;
        if (!(screen.x >= lo.x && screen.x <= hi.x && screen.y >= lo.y && screen.y <= hi.y)) continue;
        const entt::entity entity = accepted(entry, registry, filter, anyOff);
        if (entity != entt::null) seen.push_back({entry.id, entity});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) {
        return a.id != b.id ? a.id < b.id : entt::to_integral(a.entity) < entt::to_integral(b.entity);
    });
    // An entity the index was built with twice is one unit.
    entt::entity last = entt::null;
    for (const Seen& s : seen) {
        if (s.entity != last) out.push_back(s.entity);
        last = s.entity;
    }
}

bool usable(const UIRect& view) {
    return view.max.x > view.min.x && view.max.y > view.min.y;
}

} // namespace

std::optional<SelectionHit> SelectionPick::ClickPick(const SpatialIndex& index, const entt::registry& registry, const Ray& ray,
                                                     const SelectionFilter& filter) {
    if (!finite(ray.origin) || !finite(ray.direction)) return std::nullopt;
    const float length = glm::length(ray.direction);
    if (!(length > 1e-8f)) return std::nullopt;
    const glm::vec3 direction = ray.direction / length;
    const bool anyOff = Activation::Any(registry);

    std::optional<SelectionHit> best;
    uint64_t bestId = 0;
    for (const SpatialGrid::Entry& entry : index.Grid().Entries()) {
        const float radius = std::max(entry.radius, filter.minRadius);
        if (!(radius > 0.0f)) continue;
        float tNear = 0.0f;
        float tFar = 0.0f;
        if (!Raycast::IntersectRaySphere(ray.origin, direction, entry.position + filter.centreOffset, radius, tNear, tFar)) continue;
        const float distance = std::max(tNear, 0.0f);
        if (!(distance <= filter.maxDistance)) continue;
        if (best && !(distance < best->distance || (distance == best->distance && entry.id < bestId))) continue;
        const entt::entity entity = accepted(entry, registry, filter, anyOff);
        if (entity == entt::null) continue;
        best = SelectionHit{entity, distance};
        bestId = entry.id;
    }
    return best;
}

std::optional<SelectionHit> SelectionPick::ClickPickAt(const SpatialIndex& index, const entt::registry& registry,
                                                       const CameraComponent& camera, const UIRect& view, const glm::vec2& screenPoint,
                                                       const SelectionFilter& filter) {
    if (!usable(view)) return std::nullopt;
    if (!(screenPoint.x >= view.min.x && screenPoint.x <= view.max.x && screenPoint.y >= view.min.y && screenPoint.y <= view.max.y)) {
        return std::nullopt;
    }
    return ClickPick(index, registry, Raycast::ScreenPointToRay(screenPoint - view.min, view.size(), camera), filter);
}

void SelectionPick::BoxPick(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera, const UIRect& view,
                            const glm::vec2& cornerA, const glm::vec2& cornerB, std::vector<entt::entity>& out,
                            const SelectionFilter& filter) {
    if (!usable(view)) return;
    // min and max of a NaN are whichever is not, so a corner that is not numbers is refused before them.
    if (!(std::isfinite(cornerA.x) && std::isfinite(cornerA.y) && std::isfinite(cornerB.x) && std::isfinite(cornerB.y))) return;
    const glm::vec2 lo = glm::max(glm::min(cornerA, cornerB), view.min);
    const glm::vec2 hi = glm::min(glm::max(cornerA, cornerB), view.max);
    inRect(index, registry, camera, view, lo, hi, filter, out);
}

void SelectionPick::SameTypeOnScreen(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera,
                                     const UIRect& view, entt::entity of, const std::function<uint64_t(entt::entity)>& typeOf,
                                     std::vector<entt::entity>& out, const SelectionFilter& filter) {
    if (!usable(view) || !typeOf || !registry.valid(of)) return;
    const uint64_t type = typeOf(of);
    SelectionFilter same = filter;
    same.accept = [&](entt::entity entity) { return (!filter.accept || filter.accept(entity)) && typeOf(entity) == type; };
    inRect(index, registry, camera, view, view.min, view.max, same, out);
}

} // namespace Supersonic
