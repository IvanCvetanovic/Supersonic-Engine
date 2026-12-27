#include "core/Decals.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/DetMath.hpp"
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
// no decal. Neither does a bone of a ragdoll (HP8): nothing draws it, so a mark on it would hang in the air beside the skin. A model whose file has a rig with clips is refused by the RIG too,
// not only by the animator it carries: AnimationSystem::SyncSkeletons gives such a model a frame-clock animator in the windowed app and in no headless one, and both must say the same.
// A rig is read for the surface and for what hangs below it, which is walked up to first: nothing else is read.
bool carriesASkin(const entt::registry& registry, entt::entity on) {
    if (registry.any_of<SkinnedMeshComponent, AnimatorComponent, HitboxSetComponent, RagdollBoneComponent>(on)) return true;
    AnimationLibrary* const* held = registry.ctx().find<AnimationLibrary*>();
    AnimationLibrary* const library = held != nullptr ? *held : nullptr;
    const auto rigged = [&registry, library](entt::entity entity) {
        const auto* mesh = library != nullptr ? registry.try_get<MeshComponent>(entity) : nullptr;
        if (mesh == nullptr || mesh->filePath.empty()) return false;
        const std::vector<AnimationClip>* clips = library->GetClips(library->Acquire(mesh->filePath));
        return clips != nullptr && !clips->empty();
    };
    if (rigged(on)) return true;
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
    if (library != nullptr) {
        for (const entt::entity entity : registry.view<const HierarchyComponent, const MeshComponent>()) {
            if (under(entity) && rigged(entity)) return true;
        }
    }
    return false;
}

// What a component decal hangs from: the parent it names, or entt::null. `gone` for a parent that has been destroyed: the decal goes with it (the transform system would otherwise put it
// where its own numbers say in the world).
entt::entity anchorOf(const entt::registry& registry, entt::entity decal, bool& gone) {
    gone = false;
    const auto* link = registry.try_get<HierarchyComponent>(decal);
    if (link == nullptr || link->parent == entt::null) return entt::null;
    if (!registry.valid(link->parent)) {
        gone = true;
        return entt::null;
    }
    return link->parent;
}

// The unit Quad mesh's matrix of a component decal on an entity whose world matrix is `world`; nothing for one that cannot be drawn.
std::optional<glm::mat4> componentPlacement(const glm::mat4& world, const DecalComponent& decal) {
    if (!(decal.size.x > 0.0f) || !(decal.size.y > 0.0f)) return std::nullopt;
    const glm::mat3 basis(world);
    const glm::vec3 a = basis * (decal.axisU * decal.size.x);
    const glm::vec3 b = basis * (decal.axisV * decal.size.y);
    glm::vec3 n = glm::cross(a, b);
    const float length = glm::length(n);
    if (!(length > 0.0f) || !std::isfinite(length)) return std::nullopt;
    n /= length;
    // Mirroring turns the winding round, and the face still looks out of the surface: flip only when the basis is mirrored differently from the one the axes were written in (none, for an
    // authored decal).
    if ((glm::determinant(basis) < 0.0f) != decal.mirrored) n = -n;
    glm::mat4 model(1.0f);
    model[0] = glm::vec4(a, 0.0f);
    model[1] = glm::vec4(b, 0.0f);
    model[2] = glm::vec4(n * glm::length(a), 0.0f);
    model[3] = glm::vec4(glm::vec3(world[3]) + n * decal.offset, 1.0f);
    if (!finite(model)) return std::nullopt;
    return model;
}

// The unit Quad mesh's matrix of a component decal as it is drawn now, and what it hangs on in `anchor`; nothing while it cannot be: no transform, its parent gone, switched off, hidden by the
// fog (itself or what it hangs on) or a size or place that cannot be used.
std::optional<glm::mat4> drawnModel(const entt::registry& registry, entt::entity entity, const DecalComponent& decal, entt::entity& anchor) {
    bool gone = false;
    anchor = anchorOf(registry, entity, gone);
    if (gone || !registry.all_of<TransformComponent>(entity) || !Activation::IsActive(registry, entity) || FogHides(registry, entity) || (anchor != entt::null && FogHides(registry, anchor))) {
        return std::nullopt;
    }
    const auto* resolved = registry.try_get<WorldTransformComponent>(entity);
    return componentPlacement(resolved != nullptr ? resolved->matrix : TransformSystem::CurrentWorldMatrix(registry, entity), decal);
}

// The age at `now` of a decal born on a tick of its own (-1 has none): since `born`, or, below -1, what it had lived when the clock started again and what this clock has run since.
std::uint64_t ageOf(std::int64_t born, std::uint64_t now) {
    if (born >= 0) return now - std::min(static_cast<std::uint64_t>(born), now);
    return now + static_cast<std::uint64_t>(-(born + 1));
}

// Whether a decal of a tick of its own is past its life now.
bool over(const DecalComponent& decal, std::uint64_t now) {
    return decal.born != -1 && !Decals::Fade(ageOf(decal.born, now), decal.lifetimeTicks, decal.fadeTicks);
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
    m_firstSeen.clear();
    m_looks.clear();
    m_materials = MaterialLibrary{};
    m_spawned = 0;
    m_evicted = 0;
}

std::optional<std::size_t> DecalPool::findLook(const std::string& material) const {
    for (std::size_t i = 0; i < m_looks.size(); ++i)
        if (m_looks[i].material == material) return i;
    return std::nullopt;
}

std::optional<std::size_t> DecalPool::lookOf(const std::string& material) {
    if (const std::optional<std::size_t> found = findLook(material)) return found;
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

    // The DecalComponents: their materials read, and when those born at no tick of their own were first seen.
    std::erase_if(m_firstSeen, [&](const auto& seen) { return !simulation.valid(seen.first) || !simulation.all_of<DecalComponent>(seen.first); });
    for (const entt::entity entity : simulation.view<const DecalComponent>()) {
        const DecalComponent& decal = simulation.get<DecalComponent>(entity);
        const std::optional<std::size_t> look = lookOf(decal.materialPath);
        if (decal.born != -1) continue;
        if (const auto seen = m_firstSeen.find(entity); seen != m_firstSeen.end()) {
            if (seen->second > now) seen->second = now;   // a clock turned back
            continue;
        }
        // A life starts when there is something to draw, not while the decal is switched off or hidden.
        entt::entity anchor{entt::null};
        if (look && drawnModel(simulation, entity, decal, anchor)) m_firstSeen.emplace(entity, now);
    }
}

void DecalPool::Gather(const entt::registry& simulation, std::vector<DecalDraw>& out) const {
    out.clear();
    if (stale(simulation)) return;
    gatherComponents(simulation, out);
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

void DecalPool::gatherComponents(const entt::registry& simulation, std::vector<DecalDraw>& out) const {
    const auto view = simulation.view<const DecalComponent, const TransformComponent>();
    std::vector<entt::entity> decals(view.begin(), view.end());
    if (decals.empty()) return;
    // Authored first, then what Decals::Place made oldest first, so that the newest is drawn on top; a tie by the stable id, not by where storage holds them.
    std::sort(decals.begin(), decals.end(), [&](entt::entity a, entt::entity b) {
        const std::uint64_t first = view.get<const DecalComponent>(a).placed;
        const std::uint64_t second = view.get<const DecalComponent>(b).placed;
        return first != second ? first < second : EntityIds::Before(simulation, a, b);
    });
    const std::uint64_t now = Decals::WorldTick(simulation);
    for (const entt::entity entity : decals) {
        const DecalComponent& decal = view.get<const DecalComponent>(entity);
        std::uint64_t age = 0;
        if (decal.born != -1) age = ageOf(decal.born, now);
        else if (const std::optional<std::uint64_t> seen = FirstSeen(entity)) age = now - std::min(*seen, now);
        const std::optional<float> alpha = Decals::Fade(age, decal.lifetimeTicks, decal.fadeTicks);
        const std::optional<std::size_t> look = findLook(decal.materialPath);
        if (!alpha || !look) continue;
        entt::entity anchor{entt::null};
        const std::optional<glm::mat4> model = drawnModel(simulation, entity, decal, anchor);
        if (!model) continue;
        DecalDraw draw;
        draw.model = *model;
        draw.color = decal.color * m_looks[*look].asset.albedoColor;
        draw.color.a *= *alpha;
        draw.look = *look;
        draw.blend = decal.blend;
        draw.unlit = decal.unlit;
        draw.on = anchor != entt::null ? anchor : entity;   // the render layers of what it lies on
        out.push_back(draw);
    }
}

bool DecalPool::Any(const entt::registry& simulation) {
    if (const DecalPool* pool = Find(simulation); pool != nullptr && pool->Live() > 0) return true;
    const auto* storage = simulation.storage<DecalComponent>();
    return storage != nullptr && !storage->empty();
}

namespace Decals {

entt::entity Place(entt::registry& simulation, const DecalSpawn& spawn, std::size_t capacity) {
    if (capacity == 0) return entt::null;
    if (spawn.on != entt::null && (!simulation.valid(spawn.on) || carriesASkin(simulation, spawn.on))) return entt::null;
    const DecalSettings defaults;
    const float size = spawn.size == 0.0f ? defaults.size : spawn.size;
    if (!(size > 0.0f) || !std::isfinite(size)) return entt::null;
    const std::optional<glm::mat4> where = Placement(spawn.point, spawn.normal, 1.0f, spawn.roll, 0.0f);   // the square's unit edges, out in the world
    if (!where) return entt::null;

    // Into the surface's space, the edges as they are: a parent scaled unevenly skews them, and the draw composes them back to a square.
    entt::entity parent = spawn.on;
    glm::vec3 position = spawn.point;
    glm::vec3 axisU = glm::vec3((*where)[0]);
    glm::vec3 axisV = glm::vec3((*where)[1]);
    bool mirrored = false;
    if (parent != entt::null) {
        const glm::mat4 world = TransformSystem::CurrentWorldMatrix(simulation, parent);
        const glm::mat4 inverse = glm::inverse(world);
        if (finite(inverse)) {
            mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
            position = glm::vec3(inverse * glm::vec4(position, 1.0f));
            axisU = glm::mat3(inverse) * axisU;
            axisV = glm::mat3(inverse) * axisV;
        } else {
            parent = entt::null;   // a surface scaled to nothing cannot carry it: it stays in the world
        }
    }

    // What Place has made, oldest first.
    std::vector<entt::entity> made;
    for (const entt::entity entity : simulation.view<const DecalComponent>()) {
        if (simulation.get<DecalComponent>(entity).placed > 0) made.push_back(entity);
    }
    std::sort(made.begin(), made.end(), [&](entt::entity a, entt::entity b) {
        const std::uint64_t first = simulation.get<DecalComponent>(a).placed;
        const std::uint64_t second = simulation.get<DecalComponent>(b).placed;
        return first != second ? first < second : EntityIds::Before(simulation, a, b);
    });
    const std::uint64_t serial = made.empty() ? 1 : simulation.get<DecalComponent>(made.back()).placed + 1;
    const std::uint64_t now = WorldTick(simulation);

    // The entity to take: one that is over, or whose surface is gone, else the oldest when there are as many as the capacity allows. Any past the capacity are destroyed.
    entt::entity reuse = entt::null;
    for (const entt::entity entity : made) {
        bool gone = false;
        anchorOf(simulation, entity, gone);
        if (gone || over(simulation.get<DecalComponent>(entity), now)) {
            reuse = entity;
            break;
        }
    }
    if (reuse == entt::null && made.size() >= capacity) reuse = made.front();
    std::size_t count = made.size();
    for (const entt::entity entity : made) {
        if (count <= capacity) break;
        if (entity == reuse) continue;
        simulation.destroy(entity);
        --count;
    }

    const bool fresh = reuse == entt::null;
    const entt::entity entity = fresh ? simulation.create() : reuse;
    TransformComponent transform{};
    transform.position = position;
    simulation.emplace_or_replace<TransformComponent>(entity, transform);
    if (parent != entt::null) simulation.emplace_or_replace<HierarchyComponent>(entity, parent);
    else simulation.remove<HierarchyComponent>(entity);
    if (!fresh) Activation::SetActive(simulation, entity, true);
    DecalComponent decal;
    decal.materialPath = spawn.material;
    decal.color = spawn.color;
    decal.size = glm::vec2(size);
    decal.axisU = axisU;
    decal.axisV = axisV;
    decal.mirrored = mirrored;
    decal.offset = defaults.offset;
    decal.lifetimeTicks = spawn.lifetimeTicks.value_or(defaults.lifetimeTicks);
    decal.fadeTicks = spawn.fadeTicks.value_or(std::min(defaults.fadeTicks, decal.lifetimeTicks));
    decal.born = static_cast<std::int64_t>(now);
    decal.placed = serial;
    decal.blend = spawn.blend;
    decal.unlit = spawn.unlit;
    simulation.emplace_or_replace<DecalComponent>(entity, std::move(decal));
    if (fresh) EntityIds::AssignIfInUse(simulation, entity);
    return entity;
}

void CarryAge(entt::registry& registry, entt::entity entity) {
    DecalComponent* decal = registry.valid(entity) ? registry.try_get<DecalComponent>(entity) : nullptr;
    if (decal == nullptr) return;
    const std::uint64_t now = WorldTick(registry);
    std::optional<std::uint64_t> age;
    if (decal->born != -1) {
        age = ageOf(decal->born, now);
    } else if (decal->placed == 0) {
        // Born when first drawn, which only the pool knows. What the pool saw is presentation and differs with and without a renderer, so a placed decal, which is hashed, is not written.
        if (const DecalPool* pool = DecalPool::Find(registry)) {
            if (const std::optional<std::uint64_t> seen = pool->FirstSeen(entity)) age = now - std::min(*seen, now);
        }
    }
    if (!age) return;
    const std::uint64_t most = EntityIds::kMax - 1;   // what the scene's number holds exactly
    decal->born = *age == 0 ? 0 : -1 - static_cast<std::int64_t>(std::min(*age, most));
}

void ClampBorn(entt::registry& registry, entt::entity entity) {
    DecalComponent* decal = registry.valid(entity) ? registry.try_get<DecalComponent>(entity) : nullptr;
    if (decal == nullptr) return;
    const std::int64_t now = static_cast<std::int64_t>(WorldTick(registry));
    if (decal->born > now) decal->born = now;
}

bool BeyondDistance(const glm::mat4& model, const glm::vec3& eye, float maxDistance) {
    return maxDistance > 0.0f && glm::length(glm::vec3(model[3]) - eye) > maxDistance;
}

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
    // DetMath: a placed decal's transform is hashed state.
    float s = 0.0f, c = 1.0f;
    DetMath::sincos(roll, s, c);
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
