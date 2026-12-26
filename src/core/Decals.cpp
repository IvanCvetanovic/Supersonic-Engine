#include "core/Decals.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/HitboxSystem.hpp"
#include "core/PresentationRandom.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SimulationClock.hpp"
#include "core/SurfaceTable.hpp"
#include "core/TransformSystem.hpp"
#include "core/VisionPresentation.hpp"

namespace Supersonic {

namespace {

std::uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool finite(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    return true;
}

// Where the surface a decal is on stands: there, switched off, or gone (destroyed, or the handle now names something else).
enum class Surface { Here, Hidden, Gone };

Surface surfaceOf(const entt::registry& registry, entt::entity on, EntityIds::Id id) {
    if (on == entt::null) return Surface::Here;
    if (!registry.valid(on)) return Surface::Gone;
    if (id != EntityIds::kNone && EntityIds::Of(registry, on) != id) return Surface::Gone;
    return Activation::IsActive(registry, on) ? Surface::Here : Surface::Hidden;
}

// The stream of the rolls in PresentationRandom (any constant: it keeps them apart from the sounds' and the effects').
constexpr std::uint64_t kRollStream = 0x48503464u;   // "HP4d"

// A flat quad cannot follow a skin. What has one, or has one below it (a character whose capsule is its root and whose mesh is a child), or has hit zones (which only a character has), takes
// no decal. Neither does a bone of a ragdoll (HP8): nothing draws it, so a mark on it would hang in the air beside the skin. Only the animated are walked up, which is a few entities:
// nothing else is read.
bool carriesASkin(const entt::registry& registry, entt::entity on) {
    if (registry.any_of<SkinnedMeshComponent, AnimatorComponent, HitboxSetComponent, RagdollBoneComponent>(on)) return true;
    const auto under = [&registry, on](entt::entity entity) {
        for (int depth = 0; depth < 64; ++depth) {   // bounded: a malformed hierarchy may loop
            const auto* link = registry.try_get<HierarchyComponent>(entity);
            if (link == nullptr || !registry.valid(link->parent)) return false;
            entity = link->parent;
            if (entity == on) return true;
        }
        return false;
    };
    for (const entt::entity entity : registry.view<const HierarchyComponent, const AnimatorComponent>()) {
        if (under(entity)) return true;
    }
    for (const entt::entity entity : registry.view<const HierarchyComponent, const SkinnedMeshComponent>()) {
        if (under(entity)) return true;
    }
    return false;
}

} // namespace

DecalPool& DecalPool::For(entt::registry& simulation) {
    DecalPool* pool = simulation.ctx().find<DecalPool>();
    if (pool == nullptr) {
        pool = &simulation.ctx().emplace<DecalPool>();
        pool->m_generation = generationOf(simulation);
    }
    pool->refresh(simulation);
    return *pool;
}

DecalPool* DecalPool::Find(entt::registry& simulation) {
    DecalPool* pool = simulation.ctx().find<DecalPool>();
    if (pool != nullptr) pool->refresh(simulation);
    return pool;
}

const DecalPool* DecalPool::Find(const entt::registry& simulation) { return simulation.ctx().find<DecalPool>(); }

bool DecalPool::stale(const entt::registry& simulation) const { return m_generation != generationOf(simulation); }

void DecalPool::refresh(const entt::registry& simulation) {
    if (!stale(simulation)) return;
    Clear();
    m_generation = generationOf(simulation);
}

void DecalPool::Clear() {
    m_decals.clear();
    m_looks.clear();
    m_materials = MaterialLibrary{};
    m_spawned = 0;
    m_evicted = 0;
}

std::optional<std::size_t> DecalPool::lookOf(const std::string& material) {
    for (std::size_t i = 0; i < m_looks.size(); ++i)
        if (m_looks[i].material == material) return i;
    DecalLook look;
    look.material = material;
    if (!material.empty()) {
        const MaterialAsset* asset = m_materials.Get(m_materials.Acquire(material));   // a miss is remembered, and logged once
        if (asset == nullptr) return std::nullopt;
        look.asset = *asset;
    }
    m_looks.push_back(std::move(look));
    return m_looks.size() - 1;
}

bool DecalPool::Spawn(entt::registry& simulation, const DecalSpawn& spawn) {
    refresh(simulation);
    if (settings.capacity == 0) return false;
    if (spawn.on != entt::null) {
        if (!simulation.valid(spawn.on) || carriesASkin(simulation, spawn.on)) return false;
    }
    const float size = spawn.size == 0.0f ? settings.size : spawn.size;
    const std::optional<glm::mat4> where = Decals::Placement(spawn.point, spawn.normal, size, spawn.roll, settings.offset);
    if (!where) return false;
    const std::optional<std::size_t> look = lookOf(spawn.material);
    if (!look) return false;

    Record record;
    record.local = *where;
    if (spawn.on != entt::null) {
        const glm::mat4 local = glm::inverse(TransformSystem::CurrentWorldMatrix(simulation, spawn.on)) * *where;
        if (finite(local)) {   // a surface scaled to nothing cannot carry it: it stays in the world
            record.on = spawn.on;
            record.onId = EntityIds::Of(simulation, spawn.on);
            record.local = local;
        }
    }
    record.color = spawn.color;
    record.born = Decals::WorldTick(simulation);
    record.lifetime = spawn.lifetimeTicks.value_or(settings.lifetimeTicks);
    // The pool's fade is never longer than the life (a short one would be born see-through: a surface's DecalTicks has no fade key of its own); a fade the spawn asks for is kept.
    record.fade = spawn.fadeTicks.value_or(std::min(settings.fadeTicks, record.lifetime));
    record.look = *look;
    record.blend = spawn.blend;
    record.unlit = spawn.unlit;

    Prune(simulation);
    if (m_decals.size() >= settings.capacity) {
        const std::size_t over = m_decals.size() + 1 - settings.capacity;
        m_decals.erase(m_decals.begin(), m_decals.begin() + static_cast<std::ptrdiff_t>(over));
        m_evicted += over;
    }
    m_decals.push_back(record);
    ++m_spawned;
    return true;
}

void DecalPool::Prune(const entt::registry& simulation) {
    refresh(simulation);
    const std::uint64_t now = Decals::WorldTick(simulation);
    std::erase_if(m_decals, [&](const Record& r) {
        return now < r.born || !Decals::Fade(now - r.born, r.lifetime, r.fade) || surfaceOf(simulation, r.on, r.onId) == Surface::Gone;
    });
    if (m_decals.size() > settings.capacity) {
        const std::size_t over = m_decals.size() - settings.capacity;
        m_decals.erase(m_decals.begin(), m_decals.begin() + static_cast<std::ptrdiff_t>(over));
        m_evicted += over;
    }
}

void DecalPool::Gather(const entt::registry& simulation, std::vector<DecalDraw>& out) const {
    out.clear();
    if (stale(simulation)) return;
    const std::uint64_t now = Decals::WorldTick(simulation);
    for (const Record& r : m_decals) {
        if (now < r.born) continue;
        const std::optional<float> alpha = Decals::Fade(now - r.born, r.lifetime, r.fade);
        if (!alpha || surfaceOf(simulation, r.on, r.onId) != Surface::Here || FogHides(simulation, r.on)) continue;
        DecalDraw draw;
        if (r.on == entt::null) {
            draw.model = r.local;
        } else {
            // The drawn matrix where there is one (interpolated between ticks), so a decal on a moving door does not lag or lead it.
            const auto* resolved = simulation.try_get<WorldTransformComponent>(r.on);
            draw.model = (resolved != nullptr ? resolved->matrix : TransformSystem::CurrentWorldMatrix(simulation, r.on)) * r.local;
        }
        if (!finite(draw.model)) continue;
        draw.color = r.color * m_looks[r.look].asset.albedoColor;
        draw.color.a *= *alpha;
        draw.look = r.look;
        draw.blend = r.blend;
        draw.unlit = r.unlit;
        draw.on = r.on;
        out.push_back(draw);
    }
}

namespace Decals {

bool SpawnForSurface(entt::registry& simulation, const SurfaceEntry& entry, const DecalSite& site) {
    if (entry.decal.empty()) return false;
    DecalPool& pool = DecalPool::For(simulation);
    DecalSpawn spawn;
    spawn.material = entry.decal;
    spawn.point = site.point;
    spawn.normal = site.normal;
    spawn.on = site.on;
    spawn.size = entry.decalSize;
    if (entry.decalTicks != 0u) spawn.lifetimeTicks = entry.decalTicks;
    // Drawn from the site and the pool's count of spawns, so two hits of one tick by one shooter turn two ways and a replayed history turns the same way again.
    const std::uint64_t draw = PresentationRandom::Draw(PresentationRandom::Key(kRollStream, site.counter, site.key, pool.Spawned()), 0);
    spawn.roll = RandomService::UnitFloat(draw) * 6.2831853f;
    return pool.Spawn(simulation, spawn);
}

bool SpawnForHit(entt::registry& simulation, const PhysicsSystem::RayHit& hit, std::uint64_t counter, std::uint64_t key) {
    if (!hit.hit || hit.isTrigger || hit.startsInside) return false;
    const SurfaceEntry entry = SurfaceLibrary::Lookup(simulation, hit.surface);   // copied: a later load may move the table
    DecalSite site;
    site.point = hit.point;
    site.normal = hit.normal;
    site.on = hit.entity;
    site.counter = counter;
    site.key = key;
    return SpawnForSurface(simulation, entry, site);
}

std::optional<glm::mat4> Placement(const glm::vec3& point, const glm::vec3& normal, float size, float roll, float offset) {
    const float length = glm::length(normal);
    if (!(length > 0.0f) || !std::isfinite(length) || !finite(point) || !(size > 0.0f) || !std::isfinite(size) || !std::isfinite(roll) || !std::isfinite(offset)) return std::nullopt;
    const glm::vec3 n = normal / length;
    // Level and up on a wall; on a floor or a ceiling, where there is no up, the world's +X laid into the surface.
    const glm::vec3 level = std::fabs(n.y) > 0.99f ? glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f) - n * n.x) : glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), n));
    const glm::vec3 up = glm::cross(n, level);
    const float c = std::cos(roll);
    const float s = std::sin(roll);
    glm::mat4 model(1.0f);
    model[0] = glm::vec4((level * c + up * s) * size, 0.0f);
    model[1] = glm::vec4((up * c - level * s) * size, 0.0f);
    model[2] = glm::vec4(n * size, 0.0f);
    model[3] = glm::vec4(point + n * offset, 1.0f);
    return model;
}

std::uint64_t WorldTick(const entt::registry& registry) {
    const auto* clock = registry.ctx().find<SimulationClock>();
    return clock != nullptr ? clock->tick - std::min<std::uint64_t>(clock->heldTicks, clock->tick) : 0;
}

std::optional<float> Fade(std::uint64_t age, std::uint32_t lifetime, std::uint32_t fade) {
    if (lifetime == 0) return 1.0f;
    if (age >= lifetime) return std::nullopt;
    if (fade == 0) return 1.0f;
    return std::min(1.0f, static_cast<float>(lifetime - age) / static_cast<float>(fade));
}

} // namespace Decals

} // namespace Supersonic
