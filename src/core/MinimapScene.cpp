#include "core/MinimapScene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/Log.hpp"
#include "core/Raycast.hpp"
#include "core/SpatialIndex.hpp"
#include "core/TerrainGround.hpp"
#include "core/TerrainPick.hpp"
#include "core/VisionSystem.hpp"

namespace Supersonic {

namespace {

// Whole millimetres of a number of metres, kept inside what an int holds; not a number is 0.
int32_t millimetres(float metres) {
    const double mm = static_cast<double>(metres) * 1000.0;
    if (std::isnan(mm)) return 0;
    return static_cast<int32_t>(std::floor(std::clamp(mm, -1.0e9, 1.0e9) + 0.5));
}

constexpr int kMaxDepth = 64;   // as far up a hierarchy as is walked

// The rays through the four corners of a view: top left, top right, bottom right, bottom left.
bool cornerRays(const CameraComponent& camera, const glm::vec2& viewSize, float maxDistance, std::array<Ray, 4>& rays) {
    if (!(viewSize.x > 0.0f && viewSize.y > 0.0f) || !(maxDistance > 0.0f) || !std::isfinite(maxDistance)) return false;
    CameraComponent seen = camera;
    seen.aspect = viewSize.x / viewSize.y;
    const std::array<glm::vec2, 4> corners{glm::vec2(0.0f), glm::vec2(viewSize.x, 0.0f), viewSize, glm::vec2(0.0f, viewSize.y)};
    for (size_t i = 0; i < corners.size(); ++i) rays[i] = Raycast::ScreenPointToRay(corners[i], viewSize, seen);
    return true;
}

// Where a ray meets the plane within maxDistance (XZ from above only), else the point that far along it, put on the plane.
glm::vec3 onPlane(const Ray& ray, NavBounds::Plane plane, float height, float maxDistance) {
    const int off = plane == NavBounds::Plane::XY ? 2 : 1;
    const glm::vec3 direction = glm::normalize(ray.direction);
    const float gap = height - ray.origin[off];
    float distance = maxDistance;
    if (direction[off] != 0.0f && (plane == NavBounds::Plane::XY || (direction[off] < 0.0f && gap <= 0.0f))) {
        const float met = gap / direction[off];
        if (met >= 0.0f && met <= maxDistance) distance = met;
    }
    glm::vec3 point = ray.origin + direction * distance;
    point[off] = height;
    return point;
}

} // namespace

namespace MinimapScene {

bool BakeTerrain(entt::registry& registry, const MinimapArea& area, uint32_t width, uint32_t height, const MinimapTerrainStyle& style, MinimapImage& out,
                 uint32_t layerMask) {
    out = {};
    if (!area.Usable() || area.plane != NavBounds::Plane::XZ) return false;
    if (width == 0 || height == 0 || width > MinimapMapping::kMaxSide || height > MinimapMapping::kMaxSide) return false;
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<int32_t> ground(count, 0);
    std::vector<uint8_t> covered(count, 0);
    const double across = static_cast<double>(area.extent.x) / width;
    const double along = static_cast<double>(area.extent.y) / height;
    TerrainGround::ForEach(
        registry, layerMask,
        [&](const Heightfield& field, const TerrainGround::Frame& frame) {
            size_t i = 0;
            for (uint32_t y = 0; y < height; ++y) {
                const float z = static_cast<float>(area.origin.z + (y + 0.5) * along);
                for (uint32_t x = 0; x < width; ++x, ++i) {
                    float metres = 0.0f;
                    if (!TerrainGround::HeightAt(field, frame, static_cast<float>(area.origin.x + (x + 0.5) * across), z, metres)) continue;
                    const int32_t mm = millimetres(metres);
                    ground[i] = covered[i] ? std::max(ground[i], mm) : mm;
                    covered[i] = 1;
                }
            }
        },
        [] { SUPERSONIC_LOG_WARN("MinimapScene") << "a terrain that is tilted, mirrored or sheared is not baked: only an upright one is."; });
    MinimapBuilder::ColourHeights(ground, covered, width, height, {static_cast<float>(across), static_cast<float>(along)}, style, out);
    return true;
}

void UnitDots(const SpatialIndex& index, const entt::registry& registry, const MinimapMarkOf& markOf, std::optional<uint32_t> viewTeam, std::vector<MinimapDot>& out) {
    const VisionState* vision = VisionSystem::Find(registry);
    const bool hiding = viewTeam && vision != nullptr && *viewTeam < vision->Config().teams;
    const bool anyOff = Activation::Any(registry);
    // A unit the team does not see, or anything under one.
    const auto unseen = [&](entt::entity entity) {
        for (int depth = 0; depth < kMaxDepth; ++depth) {
            if (registry.all_of<VisionComponent>(entity) && !VisionSystem::Sees(registry, *viewTeam, entity)) return true;
            const auto* link = registry.try_get<HierarchyComponent>(entity);
            if (link == nullptr || link->parent == entt::null || !registry.valid(link->parent)) return false;
            entity = link->parent;
        }
        return false;
    };
    struct Found {
        uint64_t id;
        MinimapDot dot;
    };
    std::vector<Found> found;
    for (const SpatialGrid::Entry& entry : index.Grid().Entries()) {
        const auto entity = static_cast<entt::entity>(entry.handle);
        if (!registry.valid(entity) || SpatialKey(registry, entity) != entry.id) continue;
        if (anyOff && !Activation::IsActive(registry, entity)) continue;
        if (hiding && unseen(entity)) continue;
        if (const std::optional<MinimapMark> mark = markOf(registry, entity)) found.push_back({entry.id, {entry.position, mark->colour, mark->radius}});
    }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return a.dot.radius != b.dot.radius ? a.dot.radius > b.dot.radius : a.id < b.id;
    });
    for (const Found& one : found) out.push_back(one.dot);
}

bool FogLayer(const entt::registry& registry, uint32_t team, const FogColours& colours, bool smooth, MinimapImage& out, MinimapArea& area) {
    const VisionState* state = VisionSystem::Find(registry);
    FogImage fog;
    if (state == nullptr || !ComposeFog(*state, team, colours, smooth, fog)) return false;
    out.width = fog.width;
    out.height = fog.height;
    out.rgba = std::move(fog.rgba);
    area = MinimapArea::Of(state->Config().bounds, state->Config().width, state->Config().height);
    return true;
}

bool CameraOnGround(const CameraComponent& camera, const glm::vec2& viewSize, const MinimapArea& area, float planeHeight, float maxDistance,
                    std::vector<glm::vec3>& out) {
    out.clear();
    std::array<Ray, 4> rays;
    if (!cornerRays(camera, viewSize, maxDistance, rays)) return false;
    for (const Ray& ray : rays) out.push_back(onPlane(ray, area.plane, planeHeight, maxDistance));
    return true;
}

bool CameraOnTerrain(entt::registry& registry, const CameraComponent& camera, const glm::vec2& viewSize, float planeHeight, float maxDistance,
                     std::vector<glm::vec3>& out) {
    out.clear();
    std::array<Ray, 4> rays;
    if (!cornerRays(camera, viewSize, maxDistance, rays)) return false;
    for (const Ray& ray : rays) {
        const std::optional<GroundHit> hit = TerrainPick::Raycast(registry, ray, maxDistance);
        out.push_back(hit ? hit->point : onPlane(ray, NavBounds::Plane::XZ, planeHeight, maxDistance));
    }
    return true;
}

std::optional<UIRect> ImageRect(const entt::registry& registry, entt::entity entity, const UIRect& gameRect) {
    const glm::vec2 size = gameRect.size();
    if (!(size.x > 0.0f && size.y > 0.0f) || !UICanvas::HudVisible(registry) || !registry.valid(entity)) return std::nullopt;
    const auto* image = registry.try_get<UIImageComponent>(entity);
    if (image == nullptr || !image->visible || (Activation::Any(registry) && !Activation::IsActive(registry, entity))) return std::nullopt;
    const auto* link = registry.try_get<HierarchyComponent>(entity);
    for (int depth = 0; depth < kMaxDepth && link != nullptr && link->parent != entt::null && registry.valid(link->parent); ++depth) {
        if (registry.all_of<UIStackComponent>(link->parent)) return std::nullopt;
        if (const auto* panel = registry.try_get<UIPanelComponent>(link->parent); panel != nullptr && panel->clipsChildren) return std::nullopt;
        link = registry.try_get<HierarchyComponent>(link->parent);
    }
    // As UISystem places an element in no stack: scaled, anchored, mirrored right to left, then stretched.
    const float scale = UICanvas::ScaleOf(registry, gameRect);
    UIRect rect = UICanvas::Place(image->anchor, image->offset * scale, image->size * scale, gameRect);
    if (UICanvas::FlowOf(registry).rightToLeft) rect = UICanvas::Mirrored(rect, gameRect);
    return UICanvas::Stretch(rect, gameRect, image->fillWidth, image->fillHeight);
}

std::optional<glm::vec3> PickPoint(entt::registry& registry, const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax,
                                   const glm::vec2& pointer, bool clamp) {
    std::optional<glm::vec3> point = MinimapPicker::ScreenToWorld(mapping, shown, uvMin, uvMax, pointer, clamp);
    if (point && mapping.Area().plane == NavBounds::Plane::XZ) {
        if (const std::optional<float> height = TerrainPick::HeightUnder(registry, point->x, point->z)) point->y = *height;
    }
    return point;
}

} // namespace MinimapScene

} // namespace Supersonic
