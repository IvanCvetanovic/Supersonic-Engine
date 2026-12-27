#include "core/EffectsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "core/Accessibility.hpp"
#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/EntityIds.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PresentationRandom.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/VisionPresentation.hpp"

namespace Supersonic {

namespace {

// A casing that would leave the floor slower than this, metres a second, stays on it.
constexpr float kCasingRestSpeed = 0.25f;

// The cue id of the effects world's seeds in the presentation stream (any constant: it keeps them apart from the sounds').
constexpr std::uint64_t kSeedStream = 0x48503965u;   // "HP9e"

std::uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

// The root's `Lifetime` parameter in seconds, a second without one; a lifetime that is not above zero or not finite ends at once.
float lifetimeOf(const entt::registry& registry, entt::entity root) {
    float seconds = Effects::kDefaultLifetimeSeconds;
    if (const auto* script = registry.try_get<ScriptComponent>(root)) {
        for (const auto& [name, value] : script->parameters) {
            if (name == Effects::kLifetimeParameter) seconds = value;
        }
    }
    return seconds > 0.0f && std::isfinite(seconds) ? seconds : 0.0f;
}

} // namespace

EffectsWorld::EffectsWorld() : m_registry(std::make_unique<entt::registry>()) {}

void EffectsWorld::refresh(const entt::registry& simulation) {
    const std::uint64_t generation = generationOf(simulation);
    if (generation != m_generation) {
        Clear();
        m_generation = generation;
    }
}

EffectsWorld& EffectsWorld::For(entt::registry& simulation) {
    EffectsWorld* world = simulation.ctx().find<EffectsWorld>();
    if (world == nullptr) {
        world = &simulation.ctx().emplace<EffectsWorld>();
        world->m_generation = generationOf(simulation);
    }
    world->refresh(simulation);
    world->m_flashLimit = Accessibility::FlashLimit(simulation);
    return *world;
}

// A replaced scene (a load, an undo, a Stop) empties the world where it is asked for, not at the next Advance: the editor does not advance outside Play, and a load in a frame comes after
// the frame's Advance, so a caller that only asked and drew would show the old run's effects.
EffectsWorld* EffectsWorld::Find(entt::registry& simulation) {
    EffectsWorld* world = simulation.ctx().find<EffectsWorld>();
    if (world != nullptr) world->refresh(simulation);
    return world;
}

// Cannot empty it: a world made for a scene that has since been replaced has nothing to show, so it is as if there were none.
const EffectsWorld* EffectsWorld::Find(const entt::registry& simulation) {
    const EffectsWorld* world = simulation.ctx().find<EffectsWorld>();
    return world != nullptr && world->m_generation == generationOf(simulation) ? world : nullptr;
}

void EffectsWorld::Advance(entt::registry& simulation, float deltaTime, const AnimationLibrary* library) {
    if (EffectsWorld* world = Find(simulation)) world->advance(simulation, deltaTime, library);
}

void EffectsWorld::Clear() {
    m_registry = std::make_unique<entt::registry>();
    m_effects.clear();
    m_tables.clear();
}

void EffectsWorld::destroy(const Effect& effect) {
    if (m_registry->valid(effect.root)) TransformSystem::DestroySubtree(*m_registry, effect.root);
}

void EffectsWorld::add(Effect effect) {
    // A casing past the casings' own cap, or in a full world, takes the oldest casing's place: brass never costs a hit or a flash its place. (Casing() makes none when a full world holds no casing.)
    if (effect.casing) {
        std::size_t casings = 0;
        for (const Effect& live : m_effects) casings += live.casing ? 1 : 0;
        if (casings >= kMaxCasings || (casings > 0 && m_effects.size() >= kMaxEffects)) {
            const auto oldest = std::find_if(m_effects.begin(), m_effects.end(), [](const Effect& live) { return live.casing; });
            destroy(*oldest);
            m_effects.erase(oldest);
            ++m_dropped;
        }
    }
    if (m_effects.size() >= kMaxEffects) {
        destroy(m_effects.front());
        m_effects.erase(m_effects.begin());
        ++m_dropped;
    }
    m_effects.push_back(std::move(effect));
}

entt::entity EffectsWorld::Play(const std::string& prefab, const glm::vec3& position, const glm::vec3* rotation, const Effects::Parameters* parameters) {
    return play(prefab, position, rotation, parameters, nullptr);
}

entt::entity EffectsWorld::play(const std::string& prefab, const glm::vec3& position, const glm::vec3* rotation, const Effects::Parameters* parameters, const CasingMotion* casing) {
    const entt::entity root = Effects::Play(*m_registry, prefab, position, parameters);
    if (root == entt::null) return entt::null;
    if (rotation != nullptr) m_registry->get<TransformComponent>(root).rotation = *rotation;

    std::vector<entt::entity> members;
    TransformSystem::CollectSubtree(*m_registry, root, members);
    // A flash limit holds from the first frame it is drawn, not from the next Advance: an effect played by a layer's update is drawn before that one (HU10).
    if (m_flashLimit < 1.0f) {
        for (const entt::entity member : members) {
            auto* pulse = m_registry->try_get<LightPulseComponent>(member);
            auto* light = m_registry->try_get<LightComponent>(member);
            if (pulse == nullptr || light == nullptr) continue;
            pulse->base = light->intensity;
            light->intensity = pulse->base * m_flashLimit;
        }
    }
    std::uint64_t ordinal = 0;
    for (const entt::entity member : members) {
        auto* emitter = m_registry->try_get<ParticleEmitterComponent>(member);
        if (emitter == nullptr || emitter->seed != 0u) continue;
        const std::uint64_t key = PresentationRandom::Key(kSeedStream, m_plays, 0, ordinal++);
        emitter->seed = static_cast<std::uint32_t>(PresentationRandom::Draw(key, 0)) | 1u;
    }
    ++m_plays;
    // A child's world matrix now, so that a light or a beam below the root is where it belongs even if it is drawn before the next Advance.
    if (members.size() > 1) TransformSystem::UpdateWorldTransforms(*m_registry);

    Effect effect;
    effect.root = root;
    effect.lifetime = lifetimeOf(*m_registry, root);
    if (casing != nullptr) {
        effect.casing = true;
        effect.motion = *casing;
    }
    add(std::move(effect));
    return root;
}

entt::entity EffectsWorld::Tracer(const glm::vec3& from, const glm::vec3& to, float speed, const BeamComponent& style) {
    // A tracer half way down its path shows one that would: what is not a tracer at all is refused here, not made and dropped a frame later.
    if (!Beams::TracerSegment(from, to, speed, style.trail, 0.0f)) return entt::null;
    const entt::entity entity = m_registry->create();
    m_registry->emplace<TransformComponent>(entity);
    BeamComponent& beam = m_registry->emplace<BeamComponent>(entity, style);
    beam.start = from;
    beam.end = from;
    beam.trail = 0.0f;
    beam.textureID = 0;
    beam.quadMeshID = 0;

    Effect effect;
    effect.root = entity;
    effect.lifetime = std::numeric_limits<float>::infinity();
    effect.tracer = true;
    effect.from = from;
    effect.to = to;
    effect.speed = speed;
    effect.length = style.trail;
    add(std::move(effect));
    return entity;
}

entt::entity EffectsWorld::Casing(const std::string& prefab, const glm::vec3& position, const glm::vec3& rotation, const CasingMotion& motion) {
    // A full world with no casing to take the place of: this one is not made.
    if (m_effects.size() >= kMaxEffects && std::none_of(m_effects.begin(), m_effects.end(), [](const Effect& live) { return live.casing; })) {
        ++m_dropped;
        return entt::null;
    }
    return play(prefab, position, &rotation, nullptr, &motion);
}

// One step of a casing's flight: gravity, then the floor, which turns it back with less each time until it rests there, lying flat.
void EffectsWorld::fly(Effect& effect, float dt) {
    auto* transform = m_registry->try_get<TransformComponent>(effect.root);
    if (transform == nullptr) return;
    CasingMotion& motion = effect.motion;
    motion.velocity.y -= motion.gravity * dt;
    transform->position += motion.velocity * dt;
    transform->rotation += motion.spin * dt;
    const float rest = motion.floor + motion.radius;
    if (transform->position.y > rest || motion.velocity.y > 0.0f) return;
    transform->position.y = rest;
    motion.velocity = glm::vec3(motion.velocity.x * motion.friction, -motion.velocity.y * motion.bounce, motion.velocity.z * motion.friction);
    motion.spin *= motion.friction;
    if (motion.velocity.y < kCasingRestSpeed) {
        effect.resting = true;
        motion.velocity = glm::vec3(0.0f);
        motion.spin = glm::vec3(0.0f);
        transform->rotation.x = 0.0f;
        transform->rotation.z = 0.0f;
    }
}

bool EffectsWorld::Follow(const entt::registry& simulation, entt::entity effect, entt::entity target, std::string joint) {
    for (Effect& live : m_effects) {
        if (live.root != effect) continue;
        live.target = target;
        live.joint = std::move(joint);
        live.targetUnseen = FogHides(simulation, target);   // the target may be gone before the next Advance asks
        return true;
    }
    return false;
}

bool EffectsWorld::SetOwner(const entt::registry& simulation, entt::entity effect, entt::entity owner) {
    for (Effect& live : m_effects) {
        if (live.root != effect) continue;
        live.owner = owner;
        live.ownerUnseen = FogHides(simulation, owner);   // as above: a killing hit, a shooter that dies as it fires
        return true;
    }
    return false;
}

std::vector<entt::entity> EffectsWorld::HiddenByFog(const entt::registry& simulation, bool FogExtras::*part) const {
    std::vector<entt::entity> hidden;
    if (!FogAsks(simulation, part)) return hidden;
    const auto unseen = [&](entt::entity entity, bool last) {
        if (entity == entt::null) return false;
        return simulation.valid(entity) ? FogHides(simulation, entity) : last;
    };
    std::vector<entt::entity> members;
    for (const Effect& effect : m_effects) {
        if (!m_registry->valid(effect.root)) continue;
        if (!unseen(effect.target, effect.targetUnseen) && !unseen(effect.owner, effect.ownerUnseen)) continue;
        members.clear();
        TransformSystem::CollectSubtree(*m_registry, effect.root, members);
        hidden.insert(hidden.end(), members.begin(), members.end());
    }
    std::sort(hidden.begin(), hidden.end(), [](entt::entity a, entt::entity b) { return entt::to_integral(a) < entt::to_integral(b); });
    return hidden;
}

// The root moved to `world`'s position and orientation, keeping its own scale.
void EffectsWorld::place(entt::entity root, const glm::mat4& world) {
    const auto* transform = m_registry->try_get<TransformComponent>(root);
    const glm::vec3 scale = transform != nullptr ? transform->scale : glm::vec3(1.0f);
    glm::mat3 basis(world);
    for (int column = 0; column < 3; ++column) {
        const float length = glm::length(basis[column]);
        if (!(length > 1e-8f) || !std::isfinite(length)) return;
        basis[column] /= length;
    }
    glm::mat4 placed = glm::mat4(basis);
    placed[0] *= scale.x;
    placed[1] *= scale.y;
    placed[2] *= scale.z;
    placed[3] = glm::vec4(glm::vec3(world[3]), 1.0f);
    TransformSystem::SetWorldMatrix(*m_registry, root, placed);
}

void EffectsWorld::advance(entt::registry& simulation, float deltaTime, const AnimationLibrary* library) {
    const float dt = deltaTime > 0.0f && std::isfinite(deltaTime) ? deltaTime : 0.0f;
    const float flashLimit = Accessibility::FlashLimit(simulation);

    for (std::size_t i = 0; i < m_effects.size();) {
        Effect& effect = m_effects[i];
        effect.age += dt;
        bool ended = !m_registry->valid(effect.root) || !(effect.age < effect.lifetime);
        if (!ended && effect.tracer) {
            // The first frame it is drawn may be past the whole flight (a target nearer than a frame's travel, or a long frame): it is drawn as it arrived, so every tracer is seen once.
            const float age = effect.shown ? effect.age : std::min(effect.age, glm::distance(effect.from, effect.to) / effect.speed);
            const std::optional<Beams::Segment> segment = Beams::TracerSegment(effect.from, effect.to, effect.speed, effect.length, age);
            if (!segment) ended = true;
            else if (auto* beam = m_registry->try_get<BeamComponent>(effect.root)) {
                beam->start = segment->tail;
                beam->end = segment->head;
            }
            effect.shown = effect.shown || effect.age > 0.0f;
        }
        if (ended) {
            destroy(effect);
            m_effects.erase(m_effects.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (effect.casing && !effect.resting && dt > 0.0f) fly(effect, dt);

        if (effect.owner != entt::null && simulation.valid(effect.owner)) effect.ownerUnseen = FogHides(simulation, effect.owner);
        if (effect.target != entt::null && simulation.valid(effect.target)) {
            effect.targetUnseen = FogHides(simulation, effect.target);
            std::optional<glm::mat4> world;
            if (!effect.joint.empty()) {
                world = library != nullptr ? SocketSystem::JointWorld(simulation, *library, effect.target, effect.joint)
                                           : SocketSystem::JointWorld(simulation, effect.target, effect.joint);
            } else if (const auto* resolved = simulation.try_get<WorldTransformComponent>(effect.target)) {
                world = resolved->matrix;
            } else if (simulation.all_of<TransformComponent>(effect.target)) {
                world = TransformSystem::CurrentWorldMatrix(simulation, effect.target);
            }
            if (world) place(effect.root, *world);
        }

        // A pulse fades its light linearly from the authored intensity to nothing, drawn at most at the player's flash limit.
        std::vector<entt::entity> members;
        TransformSystem::CollectSubtree(*m_registry, effect.root, members);
        for (const entt::entity member : members) {
            auto* pulse = m_registry->try_get<LightPulseComponent>(member);
            auto* light = m_registry->try_get<LightComponent>(member);
            if (pulse == nullptr || light == nullptr) continue;
            if (pulse->base < 0.0f) pulse->base = light->intensity;
            const float left = pulse->duration > 0.0f ? 1.0f - effect.age / pulse->duration : 0.0f;
            light->intensity = pulse->base * std::max(0.0f, left) * flashLimit;
        }
        ++i;
    }

    TransformSystem::UpdateWorldTransforms(*m_registry);
    ParticleSystem::Update(*m_registry, dt, nullptr);
}

SurfaceLibrary& EffectsWorld::Table(const std::string& path) {
    SurfaceLibrary& library = m_tables[path];
    library.SetPath(path);
    return library;
}

bool EffectsWorld::ReloadTable(const std::string& path) {
    const auto found = m_tables.find(path);
    if (found == m_tables.end()) return false;
    found->second.Reload();   // read again by the next hit
    return true;
}

std::vector<entt::entity> EffectsWorld::Lights(std::size_t room, const std::vector<entt::entity>* skip) const {
    std::vector<entt::entity> lights;
    const bool anyInactive = Activation::Any(*m_registry);
    std::vector<entt::entity> members;
    for (auto it = m_effects.rbegin(); it != m_effects.rend() && lights.size() < room; ++it) {
        if (!m_registry->valid(it->root)) continue;
        members.clear();
        TransformSystem::CollectSubtree(*m_registry, it->root, members);
        for (const entt::entity member : members) {
            if (lights.size() >= room) break;
            const auto* light = m_registry->try_get<LightComponent>(member);
            if (light == nullptr || light->type == static_cast<int>(LightType::Directional)) continue;
            if (!(light->intensity > 0.0f)) continue;
            if (anyInactive && !Activation::IsActive(*m_registry, member)) continue;
            if (skip != nullptr && std::binary_search(skip->begin(), skip->end(), member,
                                                      [](entt::entity a, entt::entity b) { return entt::to_integral(a) < entt::to_integral(b); }))
                continue;
            lights.push_back(member);
        }
    }
    return lights;
}

} // namespace Supersonic
