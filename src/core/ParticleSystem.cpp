#include "core/Activation.hpp"
#include "core/DetMath.hpp"
#include "core/ParticleSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"
#include "core/RandomService.hpp"
#include "core/SimCounts.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace Supersonic {

namespace {

// The columns of a world matrix, normalised: where the emitter's X, Y and Z point. Scale is not applied. A column that has no direction
// (zero, or not a number: a scale of zero, a NaN position) is the unit axis it should have been, so a degenerate matrix gives an
// orientation that is still a rotation of the world's axes and never a NaN.
glm::mat3 OrientationOf(const glm::mat4& world) {
    glm::mat3 orientation(1.0f);
    for (int column = 0; column < 3; ++column) {
        const glm::vec3 axis(world[column]);
        const float lengthSquared = axis.x * axis.x + axis.y * axis.y + axis.z * axis.z;
        if (std::isfinite(lengthSquared) && lengthSquared > 1.0e-24f) orientation[column] = axis / std::sqrt(lengthSquared);
    }
    return orientation;
}

} // namespace

uint64_t ParticleSystem::DrawKey(const ParticleEmitterComponent& emitter, uint64_t rootSeed, uint64_t emitterSalt) {
    // An emitter with a seed of its own is that number's fountain wherever it is: no run seed and no entity in the key, so the same
    // scene under another run seed, or the same emitter on another entity, throws the same particles. The counter slot is 0 because
    // `Hash` wants one; nothing else is drawn from this key (the draws hang from it by their own counters).
    if (emitter.seed != 0u) {
        return RandomService::Hash(RandomService::Mix64(uint64_t{emitter.seed} ^ RandomService::NameKey("particles.seed")), 0u);
    }
    return RandomService::Hash(RandomService::Mix64(rootSeed ^ RandomService::NameKey("particles")), emitterSalt);
}

namespace {

// The Legacy direction: x and z centred on 0 and scaled, y in [0.5, 0.5 + range), in WORLD axes. One key per (seed, emitter), then one
// hash per draw: the counter is 3 * spawn + axis, so no two draws of an emitter share a number. The three draws are made in the order
// x, y, z by construction; the expression this replaces took them as the three arguments of one constructor call, whose evaluation order
// C++ leaves unspecified (GCC evaluates right to left, MSVC left to right), so the same seed gave a different fountain on two
// compilers before the draws were ever different.
glm::vec3 LegacyVelocity(const ParticleEmitterComponent& emitter, uint64_t key, uint64_t spawnIndex) {
    const float ux = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 0u));
    const float uy = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 1u));
    const float uz = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 2u));
    return glm::vec3((ux - 0.5f) * emitter.velocityRange.x,
                     uy * emitter.velocityRange.y + 0.5f,
                     (uz - 0.5f) * emitter.velocityRange.z);
}

} // namespace

glm::vec3 ParticleSystem::InitialVelocity(const ParticleEmitterComponent& emitter, uint64_t rootSeed,
                                          uint64_t emitterSalt, uint64_t spawnIndex) {
    return LegacyVelocity(emitter, DrawKey(emitter, rootSeed, emitterSalt), spawnIndex);
}

std::array<float, 8> ParticleSystem::ShapeDraws(uint64_t key, uint64_t spawnIndex) {
    static const uint64_t kShapeName = RandomService::NameKey("particles.shape");
    const uint64_t shapeKey = RandomService::Mix64(key ^ kShapeName);
    std::array<float, 8> draws{};
    for (uint64_t i = 0; i < 8; ++i) {
        draws[i] = RandomService::UnitFloat(RandomService::Hash(shapeKey, 8u * spawnIndex + i));
    }
    return draws;
}

namespace {

constexpr float kTwoPi = 6.2831853071795864769f;
constexpr float kDegreesToRadians = 0.017453292519943295769f;

// A number a scene wrote, made safe to compute with: not a number or an infinity is `fallback`.
float finiteOr(float value, float fallback) { return std::isfinite(value) ? value : fallback; }

glm::vec3 lengthsOf(const glm::vec3& size) {
    return glm::vec3(std::fabs(finiteOr(size.x, 0.0f)), std::fabs(finiteOr(size.y, 0.0f)), std::fabs(finiteOr(size.z, 0.0f)));
}

// The unit vector whose cosine to +Y is `c` and whose azimuth about +Y is `phi`.
glm::vec3 unitAbout(float c, float phi) {
    float sinPhi = 0.0f, cosPhi = 1.0f;
    DetMath::sincos(phi, sinPhi, cosPhi);
    const float s = std::sqrt(std::max(0.0f, 1.0f - c * c));
    return glm::vec3(s * cosPhi, c, s * sinPhi);
}

glm::vec3 normalisedOr(const glm::vec3& v, const glm::vec3& fallback) {
    const float lengthSquared = v.x * v.x + v.y * v.y + v.z * v.z;
    if (!std::isfinite(lengthSquared) || !(lengthSquared > 1.0e-24f)) return fallback;
    return v / std::sqrt(lengthSquared);
}

// A shape's sample in the emitter's own frame, and the direction "outward" means there (zero where the shape has none).
struct ShapeSample {
    glm::vec3 position{0.0f};
    glm::vec3 outward{0.0f};
};

ShapeSample SampleShape(const ParticleEmitterComponent& emitter, const std::array<float, 8>& u) {
    ShapeSample sample;
    const glm::vec3 size = lengthsOf(emitter.shapeSize);
    const bool shell = emitter.shapeShell;
    switch (emitter.shape) {
    case EmitterShape::Point:
        break;

    case EmitterShape::Sphere:
    case EmitterShape::Hemisphere: {
        // The polar cosine is uniform on [-1, 1] (a hemisphere: [0, 1)), which is uniform by AREA on the sphere; a filled one
        // takes the cube root of its radius draw, which is uniform by VOLUME.
        const float c = emitter.shape == EmitterShape::Sphere ? 2.0f * u[0] - 1.0f : u[0];
        const glm::vec3 unit = unitAbout(c, kTwoPi * u[1]);
        const float radius = shell ? size.x : size.x * DetMath::pow(u[2], 1.0f / 3.0f);
        sample.position = unit * radius;
        sample.outward = unit;
        break;
    }

    case EmitterShape::Cone: {
        // A disc in XZ (uniform by area: the root of the draw), and the direction from a point of it tilts from +Y by the cone's
        // angle scaled by how far from the centre it is, so the rim leaves along the wall and the centre straight up.
        const float rho = shell ? 1.0f : std::sqrt(u[0]);
        const float phi = kTwoPi * u[1];
        float sinPhi = 0.0f, cosPhi = 1.0f;
        DetMath::sincos(phi, sinPhi, cosPhi);
        sample.position = glm::vec3(size.x * rho * cosPhi, 0.0f, size.x * rho * sinPhi);
        const float angle = std::min(180.0f, std::max(0.0f, finiteOr(emitter.coneAngle, 0.0f))) * kDegreesToRadians;
        float sinTilt = 0.0f, cosTilt = 1.0f;
        DetMath::sincos(angle * rho, sinTilt, cosTilt);
        sample.outward = glm::vec3(sinTilt * cosPhi, cosTilt, sinTilt * sinPhi);
        break;
    }

    case EmitterShape::Box: {
        const float total = size.y * size.z + size.x * size.z + size.x * size.y;
        if (!shell || !(total > 0.0f)) {
            sample.position = glm::vec3((2.0f * u[0] - 1.0f) * size.x, (2.0f * u[1] - 1.0f) * size.y, (2.0f * u[2] - 1.0f) * size.z);
        } else {
            // A face is chosen by its share of the area, from draw 2, which then also says which of the face's two sides: its
            // position inside the face's segment of [0, total) is spread over [0, 1) and the lower half is the negative side.
            const float areaX = size.y * size.z, areaY = size.x * size.z, areaZ = size.x * size.y;
            const float t = u[2] * total;
            int axis = t < areaX ? 0 : (t < areaX + areaY ? 1 : 2);
            if (axis == 2 && !(areaZ > 0.0f)) axis = areaY > 0.0f ? 1 : 0;
            const float start = axis == 0 ? 0.0f : (axis == 1 ? areaX : areaX + areaY);
            const float length = axis == 0 ? areaX : (axis == 1 ? areaY : areaZ);
            const float within = length > 0.0f ? std::min(1.0f, std::max(0.0f, (t - start) / length)) : 0.5f;
            const float side = within < 0.5f ? -1.0f : 1.0f;
            const float a = 2.0f * u[0] - 1.0f, b = 2.0f * u[1] - 1.0f;
            if (axis == 0) sample.position = glm::vec3(side * size.x, a * size.y, b * size.z);
            else if (axis == 1) sample.position = glm::vec3(a * size.x, side * size.y, b * size.z);
            else sample.position = glm::vec3(a * size.x, b * size.y, side * size.z);
        }
        sample.outward = normalisedOr(sample.position, glm::vec3(0.0f));
        break;
    }

    case EmitterShape::Circle: {
        const float rho = shell ? 1.0f : std::sqrt(u[0]);
        float sinPhi = 0.0f, cosPhi = 1.0f;
        DetMath::sincos(kTwoPi * u[1], sinPhi, cosPhi);
        sample.position = glm::vec3(size.x * rho * cosPhi, size.x * rho * sinPhi, 0.0f);
        sample.outward = glm::vec3(cosPhi, sinPhi, 0.0f);
        break;
    }

    case EmitterShape::Rectangle: {
        if (!shell) {
            sample.position = glm::vec3((2.0f * u[0] - 1.0f) * size.x, (2.0f * u[1] - 1.0f) * size.y, 0.0f);
        } else {
            // The perimeter by length: the two edges parallel to X take `size.x` of the `size.x + size.y` half-perimeter.
            const float t = u[2] * (size.x + size.y);
            if (t < size.x) {
                const float within = size.x > 0.0f ? t / size.x : 0.5f;
                sample.position = glm::vec3((2.0f * u[0] - 1.0f) * size.x, (within < 0.5f ? -1.0f : 1.0f) * size.y, 0.0f);
            } else {
                const float within = size.y > 0.0f ? std::min(1.0f, (t - size.x) / size.y) : 0.5f;
                sample.position = glm::vec3((within < 0.5f ? -1.0f : 1.0f) * size.x, (2.0f * u[1] - 1.0f) * size.y, 0.0f);
            }
        }
        sample.outward = normalisedOr(sample.position, glm::vec3(0.0f));
        break;
    }

    case EmitterShape::Edge:
        sample.position = glm::vec3((2.0f * u[0] - 1.0f) * size.x, 0.0f, 0.0f);
        if (sample.position.x != 0.0f) sample.outward = glm::vec3(sample.position.x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
        break;
    }
    return sample;
}

} // namespace

ParticleSystem::Spawn ParticleSystem::SpawnParticle(const ParticleEmitterComponent& emitter, const Placement& placement,
                                                    uint64_t key, uint64_t spawnIndex) {
    Spawn spawn;
    const bool legacy = emitter.direction == EmitterDirection::Legacy;
    if (emitter.shape == EmitterShape::Point && legacy) {
        // Every emitter that existed before X6: the position is the emitter's, with no arithmetic done to it.
        spawn.position = placement.origin;
        spawn.velocity = LegacyVelocity(emitter, key, spawnIndex);
        return spawn;
    }

    const std::array<float, 8> u = ShapeDraws(key, spawnIndex);
    const ShapeSample sample = SampleShape(emitter, u);
    spawn.position = emitter.shape == EmitterShape::Point ? placement.origin : placement.origin + placement.orientation * sample.position;
    if (legacy) {
        spawn.velocity = LegacyVelocity(emitter, key, spawnIndex);
        return spawn;
    }

    glm::vec3 direction(0.0f, 1.0f, 0.0f);
    switch (emitter.direction) {
    case EmitterDirection::Legacy:
        break;  // handled above

    case EmitterDirection::Outward:
        // Away from the shape's centre; where the shape has no such direction (a point, the middle of a box) one is drawn.
        direction = sample.outward.x != 0.0f || sample.outward.y != 0.0f || sample.outward.z != 0.0f
                        ? sample.outward
                        : unitAbout(2.0f * u[3] - 1.0f, kTwoPi * u[4]);
        break;

    case EmitterDirection::Axis:
        direction = normalisedOr(glm::vec3(finiteOr(emitter.directionAxis.x, 0.0f), finiteOr(emitter.directionAxis.y, 0.0f),
                                           finiteOr(emitter.directionAxis.z, 0.0f)),
                                 glm::vec3(0.0f, 1.0f, 0.0f));
        break;

    case EmitterDirection::Spread: {
        // Uniform in solid angle over the cap: the cosine of the polar angle is uniform between 1 and cos(half-angle).
        const glm::vec3 axis = normalisedOr(glm::vec3(finiteOr(emitter.directionAxis.x, 0.0f), finiteOr(emitter.directionAxis.y, 0.0f),
                                                      finiteOr(emitter.directionAxis.z, 0.0f)),
                                            glm::vec3(0.0f, 1.0f, 0.0f));
        const float half = std::min(180.0f, std::max(0.0f, finiteOr(emitter.coneAngle, 0.0f))) * kDegreesToRadians;
        const float c = 1.0f - u[3] * (1.0f - DetMath::cos(half));
        const float s = std::sqrt(std::max(0.0f, 1.0f - c * c));
        float sinPhi = 0.0f, cosPhi = 1.0f;
        DetMath::sincos(kTwoPi * u[4], sinPhi, cosPhi);
        // A basis with `axis` as its Y: a helper axis that is not near it, crossed twice.
        const glm::vec3 helper = std::fabs(axis.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 t1 = normalisedOr(glm::cross(helper, axis), glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::vec3 t2 = glm::cross(axis, t1);
        direction = t1 * (s * cosPhi) + axis * c + t2 * (s * sinPhi);
        break;
    }
    }

    const float low = finiteOr(emitter.speedMin, 0.0f);
    const float high = finiteOr(emitter.speedMax, 0.0f);
    const float speed = low + u[6] * (high - low);
    spawn.velocity = placement.orientation * (direction * speed);
    return spawn;
}

namespace {

// ---- bursts, duration, play control (X6, step 4) -----------------------------------------------------------------------------------

// A duration that is not a duration is no duration: zero, below zero and not a number are for ever.
float RunLength(const ParticleEmitterComponent& emitter) {
    return std::isfinite(emitter.duration) && emitter.duration > 0.0f ? emitter.duration : 0.0f;
}

// A new run: the time starts over, the accumulator is empty, and a run that has no end (or goes round) is owed its prewarm.
void BeginRun(ParticleEmitterComponent& emitter) {
    emitter.playState = EmitterPlayState::Playing;
    emitter.systemTime = 0.0f;
    emitter.emitAccumulator = 0.0f;
    emitter.prewarmPending = emitter.prewarm && (RunLength(emitter) <= 0.0f || emitter.loop);
}

// The particles the bursts spawn in the half-open window [from, to) of the run's time. Each cycle's time is evaluated, as `time + c *
// interval` (the first is `time` itself, so an interval that is not a number does not take it away), and a burst is in the window when
// that time is: so a time is in exactly one of any windows that partition the run, whatever the arithmetic rounded to. Cycles are capped
// (a hand-edited four billion is a stalled frame), and zero is one.
uint64_t BurstSpawns(const std::vector<EmitterBurst>& bursts, float from, float to) {
    if (!(from < to)) return 0;
    uint64_t total = 0;
    for (const EmitterBurst& burst : bursts) {
        const uint32_t cycles = std::min(std::max(burst.cycles, 1u), ParticleSystem::kMaxBurstCycles);
        for (uint32_t c = 0; c < cycles; ++c) {
            const float at = c == 0 ? burst.time : burst.time + static_cast<float>(c) * burst.interval;
            if (at >= from && at < to) total += burst.count;
        }
    }
    return total;
}

// What the spawn loop needs to know about where an emitter is. Built the first time a spawn happens, and only then (the identity lookup
// and the world matrix are not free, and most frames of most emitters spawn nothing).
struct EmitterContext {
    entt::registry& registry;
    entt::entity entity;
    const TransformComponent& transform;
    uint64_t rootSeed;
    const AnimationLibrary* library;   // null: no emitter is placed at a joint (HK2)
    bool ready{false};
    uint64_t key{0};
    ParticleSystem::Placement placement{};
};

// Spawns `count` particles into the free slots, in slot order, until the pool is full. Each is the next spawn of the emitter's own
// counter, so the particle a spawn makes does not depend on how the spawns were grouped into frames.
void SpawnInto(EmitterContext& context, ParticleEmitterComponent& emitter, uint64_t count) {
    for (auto& particle : emitter.particles) {
        if (count == 0) break;
        if (particle.active) continue;

        if (!context.ready) {
            // The key is the emitter's identity for the draws (its stable id when it has one, its slot when it has none), unless it has
            // a seed of its own. WHERE IT IS is a world position: a parented emitter's TransformComponent is local to its parent, and
            // used to be read as if it were world space. An emitter with no parent is its own local position, read directly (no matrix,
            // no resolved cache: that is last frame's here, the transform pass runs after this one), which is what it always did, to the
            // bit; a parented one is its chain composed as it stands now. The ORIENTATION is read only by an emitter that uses it (a
            // shape, or a direction that is not Legacy), from the same matrix.
            context.key = ParticleSystem::DrawKey(
                emitter, context.rootSeed, emitter.seed != 0u ? 0u : RandomService::EntitySalt(context.registry, context.entity));
            context.placement.origin = context.transform.position;
            const bool parented = context.registry.all_of<HierarchyComponent>(context.entity);
            const bool oriented = emitter.shape != EmitterShape::Point || emitter.direction != EmitterDirection::Legacy;
            // AT A SOCKET (HK2): an emitter that rides a joint, or hangs under one that does, is where the socket puts it at the last
            // evaluated pose (one frame behind, as a layer's query is), not where its transforms would have it. Every other emitter takes
            // the path below, unchanged.
            const std::optional<glm::mat4> socket =
                context.library != nullptr ? SocketSystem::SocketedWorld(context.registry, *context.library, context.entity) : std::nullopt;
            if (socket) {
                context.placement.origin = glm::vec3((*socket)[3]);
                if (oriented) context.placement.orientation = OrientationOf(*socket);
            } else if (parented || oriented) {
                const glm::mat4 world = parented ? TransformSystem::CurrentWorldMatrix(context.registry, context.entity)
                                                 : context.transform.getModelMatrix();
                if (parented) context.placement.origin = glm::vec3(world[3]);
                if (oriented) context.placement.orientation = OrientationOf(world);
            }
            context.ready = true;
        }
        const ParticleSystem::Spawn born = ParticleSystem::SpawnParticle(emitter, context.placement, context.key, emitter.spawnCount++);
        particle.position = born.position;
        particle.velocity = born.velocity;
        particle.color = emitter.startColor;
        particle.lifetime = emitter.particleLifetime;
        particle.maxLifetime = std::max(0.0001f, emitter.particleLifetime);
        particle.active = true;
        --count;
    }
}

// One particle's frame. The same arithmetic whether the integration runs on the job system (the frame's pass) or serially (a prewarm,
// the Edit-mode preview), which is why a previewed emitter is the emitter an update makes.
void IntegrateParticle(const ParticleEmitterComponent& emitter, Particle& particle, float deltaTime) {
    if (!particle.active) return;

    particle.lifetime -= deltaTime;
    if (particle.lifetime <= 0.0f) {
        particle.active = false;
        return;
    }

    particle.velocity.y -= 1.5f * deltaTime; // light gravity
    particle.position += particle.velocity * deltaTime;

    // endColor is now actually used, rather than being dead data.
    const float t = 1.0f - (particle.lifetime / particle.maxLifetime);
    particle.color = glm::mix(emitter.startColor, emitter.endColor, glm::clamp(t, 0.0f, 1.0f));
}

void IntegrateSerially(ParticleEmitterComponent& emitter, float deltaTime) {
    for (Particle& particle : emitter.particles) IntegrateParticle(emitter, particle, deltaTime);
}

// The most times one frame goes round a run that is shorter than it. A duration of a microsecond is not worth a million passes of a frame.
constexpr int kMaxRunsPerFrame = 64;

// A Playing emitter's frame: advances the run by `deltaTime` and returns how many particles that spawns (the rate's, by the
// accumulator, and the bursts whose time the frame carried). A run that ends inside the frame spends only the part inside it.
uint64_t StepPlaying(ParticleEmitterComponent& emitter, float deltaTime) {
    float time = emitter.systemTime;
    const float length = RunLength(emitter);
    uint64_t bursts = 0;

    if (length <= 0.0f) {
        // For ever: one window, the frame's whole delta in one multiply (so a default emitter's arithmetic is the arithmetic it always was).
        bursts += BurstSpawns(emitter.bursts, time, time + deltaTime);
        emitter.emitAccumulator += emitter.emitRate * deltaTime;
        time += deltaTime;
    } else {
        float remaining = deltaTime;
        for (int pass = 0; pass < kMaxRunsPerFrame && remaining > 0.0f; ++pass) {
            const float room = length - time;
            float take = 0.0f;
            float end = length;
            const bool atEnd = !(remaining < room);
            if (atEnd) {
                take = std::max(0.0f, room);
            } else {
                take = remaining;
                end = time + remaining;
            }
            bursts += BurstSpawns(emitter.bursts, time, end);
            emitter.emitAccumulator += emitter.emitRate * take;
            remaining -= take;
            time = end;
            if (atEnd) {
                if (!emitter.loop) {
                    emitter.playState = EmitterPlayState::Stopped;
                    break;
                }
                time = 0.0f;
            }
        }
    }
    emitter.systemTime = time;

    // emitRate is particles per second; the accumulator turns that into whole spawns without tying emission to frame rate.
    //
    // The arithmetic is what it always was for every finite, non-negative value. What it was not safe for: a NaN rate or an infinite
    // delta (a NaN or an infinity, converted to an int: undefined), a negative rate (a debt that the next positive rate had to repay
    // before the first spawn) and a backlog past an int (the same conversion). Each is now no spawn, no debt, and a bounded count.
    if (!std::isfinite(emitter.emitAccumulator) || emitter.emitAccumulator < 0.0f) emitter.emitAccumulator = 0.0f;
    const int whole = static_cast<int>(std::min(emitter.emitAccumulator, 2.0e9f));
    emitter.emitAccumulator -= static_cast<float>(whole);
    return static_cast<uint64_t>(whole) + bursts;
}

// A run that has no end, or goes round, begins as full as it would be a lifetime in: the same step (rate, bursts, spawns, integration)
// played serially over `particleLifetime` seconds in at most 600 equal steps, ahead of the update that asked for it.
void Prewarm(EmitterContext& context, ParticleEmitterComponent& emitter) {
    const ParticleSystem::PrewarmPlan plan = ParticleSystem::PlanPrewarm(emitter.particleLifetime, emitter.particles.size());
    for (int i = 0; i < plan.steps; ++i) {
        SpawnInto(context, emitter, StepPlaying(emitter, plan.stepTime));
        IntegrateSerially(emitter, plan.stepTime);
    }
}

// An emitter's emission for the frame, up to (not including) the integration. Returns whether its pool is to be integrated: not when it
// is paused. `autoStart` is `Update`'s: an Idle emitter that plays on awake starts here, and the preview's is false.
bool Emit(EmitterContext& context, ParticleEmitterComponent& emitter, float deltaTime, bool autoStart) {
    // A ceiling, not a rounding: every size an effect really uses is exactly what it asked for. maxParticles is a uint32 out of a scene
    // file, and the vector was sized from it as it stood.
    const size_t requested = std::max<size_t>(1, emitter.maxParticles);
    const size_t capacity = std::min(requested, ParticleSystem::kMaxParticlesPerEmitter);
    if (emitter.particles.size() != capacity) {
        // Inside the resize, so a clamped emitter says so once and not on every frame.
        if (requested > capacity) {
            SUPERSONIC_LOG_WARN("ParticleSystem") << "An emitter asks for " << requested
                << " particles; keeping " << capacity << "." << std::endl;
        }
        emitter.particles.resize(capacity);
    }

    if (autoStart && emitter.playState == EmitterPlayState::Idle && emitter.playOnAwake) BeginRun(emitter);
    if (emitter.playState == EmitterPlayState::Paused) return false;

    uint64_t toSpawn = 0;
    if (emitter.playState == EmitterPlayState::Playing) {
        if (emitter.prewarmPending) {
            emitter.prewarmPending = false;
            Prewarm(context, emitter);
        }
        toSpawn += StepPlaying(emitter, deltaTime);
    }
    // Asked for, not emitted: spent by whatever is not paused, whether or not the emitter is playing.
    toSpawn += emitter.pendingBurst;
    emitter.pendingBurst = 0;
    SpawnInto(context, emitter, toSpawn);
    return true;
}

} // namespace

ParticleSystem::PrewarmPlan ParticleSystem::PlanPrewarm(float lifetime, size_t capacity) {
    if (!(lifetime > 0.0f) || !std::isfinite(lifetime)) return {};
    // The span: a lifetime past ten minutes plays ten minutes. Before the cap a step was lifetime / 600 seconds whatever the lifetime, so one
    // of 1e30 integrated every particle for 1.6e27 seconds and left a pool of infinities.
    const float span = std::min(lifetime, kMaxPrewarmSeconds);
    int steps = static_cast<int>(std::min(600.0f, std::max(1.0f, std::ceil(span * 60.0f))));
    // The work: every step walks the whole pool, so steps times slots is what a prewarm costs. A pool the budget cannot give 600 steps (it
    // can for up to 55,924 slots) gets as many as it can, and at least one (the pool alone may be over the budget; that is one walk).
    const uint64_t slots = std::max<uint64_t>(1u, capacity);
    const uint64_t affordable = std::max<uint64_t>(1u, kMaxPrewarmWork / slots);
    if (static_cast<uint64_t>(steps) > affordable) steps = static_cast<int>(affordable);
    return {steps, span / static_cast<float>(steps)};
}

void ParticleSystem::Play(ParticleEmitterComponent& emitter) {
    switch (emitter.playState) {
    case EmitterPlayState::Paused: emitter.playState = EmitterPlayState::Playing; break;
    case EmitterPlayState::Idle:
    case EmitterPlayState::Stopped: BeginRun(emitter); break;
    case EmitterPlayState::Playing: break;
    }
}

void ParticleSystem::Pause(ParticleEmitterComponent& emitter) {
    if (emitter.playState == EmitterPlayState::Playing) emitter.playState = EmitterPlayState::Paused;
}

void ParticleSystem::Stop(ParticleEmitterComponent& emitter) {
    emitter.playState = EmitterPlayState::Stopped;
    emitter.prewarmPending = false;
}

void ParticleSystem::Clear(ParticleEmitterComponent& emitter) {
    for (Particle& particle : emitter.particles) particle.active = false;
}

void ParticleSystem::Burst(ParticleEmitterComponent& emitter, uint32_t count) {
    const uint64_t total = uint64_t{emitter.pendingBurst} + count;
    emitter.pendingBurst = total > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(total);
}

void ParticleSystem::ResetRuntime(ParticleEmitterComponent& emitter) {
    emitter.particles.clear();
    emitter.emitAccumulator = 0.0f;
    emitter.spawnCount = 0;
    emitter.playState = EmitterPlayState::Idle;
    emitter.systemTime = 0.0f;
    emitter.pendingBurst = 0;
    emitter.prewarmPending = false;
}

void ParticleSystem::Preview(entt::registry& registry, entt::entity entity, float deltaTime, const AnimationLibrary* library) {
    if (!(deltaTime > 0.0f)) return;
    // The same rule `Update` has: a switched-off emitter (or one under a switched-off parent) neither emits nor moves what it has, and
    // RenderSystem draws none of it, so previewing it would only fill a pool nobody sees.
    if (!Activation::IsActive(registry, entity)) return;
    auto* emitter = registry.try_get<ParticleEmitterComponent>(entity);
    const auto* transform = registry.try_get<TransformComponent>(entity);
    if (emitter == nullptr || transform == nullptr) return;

    const RandomService* random = RandomService::Find(static_cast<const entt::registry&>(registry));
    EmitterContext context{registry, entity, *transform, random != nullptr ? random->RootSeed() : 0u, library};
    if (Emit(context, *emitter, deltaTime, false)) IntegrateSerially(*emitter, deltaTime);
}

void ParticleSystem::Update(entt::registry& registry, float deltaTime, const AnimationLibrary* library) {
    // `!(x > 0)` and not `x <= 0`: a NaN delta is no time either, and used to run (a NaN accumulator, then a NaN converted to an int).
    if (!(deltaTime > 0.0f)) return;

    // Split into a serial pass and a parallel one.
    //
    // Spawning cannot be spread across threads: it resizes the particle vector (and it used to draw
    // from a shared RNG, which is gone; the draws are stateless now, see InitialVelocity). Integration can - each particle reads and
    // writes only itself, and the emitter fields it consults are read-only by
    // then. That is where the cost is, since it touches every live particle
    // every frame while only a handful spawn.
    std::vector<ParticleEmitterComponent*> emitters;  // every emitter that is on: what the gauges count
    std::vector<ParticleEmitterComponent*> moving;    // and of those, the ones not paused: what is integrated

    // The run's root seed, if a game or a script made a RandomService, else 0: read, never created, so a
    // registry with only engine emitters in it has no service and nothing in its hash.
    const RandomService* random = RandomService::Find(static_cast<const entt::registry&>(registry));
    const uint64_t rootSeed = random != nullptr ? random->RootSeed() : 0u;

    const bool anyInactive = Activation::Any(registry);

    auto view = registry.view<TransformComponent, ParticleEmitterComponent>();
    for (auto entity : view) {
        // A switched-off emitter neither emits nor moves what it has: its particles freeze where they were, and they
        // are not drawn either (RenderSystem). Skipped BEFORE it joins the list the integration pass walks.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        auto& emitter = view.get<ParticleEmitterComponent>(entity);
        emitters.push_back(&emitter);

        EmitterContext context{registry, entity, view.get<TransformComponent>(entity), rootSeed, library};
        if (Emit(context, emitter, deltaTime, true)) moving.push_back(&emitter);
    }

    // Every emitter's integration is dispatched before anything is waited on, so
    // several emitters overlap rather than being handled one after another. Each
    // job writes only into its own emitter's vector, which is why this is safe
    // and the ECS iteration above is not.
    //
    // The fence is these dispatches' own, one handle each (X4, step 3), and not the pool's: a frame's particles
    // never wait for a prefetch decode that is running on a worker for the level after this one, and the wait runs only these dispatches' own groups: a decode queued ahead of them is
    // left to a worker and not run on this thread (JobHandle::Wait; review pass, finding 5).
    std::vector<JobHandle> integrations;
    integrations.reserve(moving.size());
    for (ParticleEmitterComponent* emitter : moving) {
        const uint32_t count = static_cast<uint32_t>(emitter->particles.size());
        integrations.push_back(JobSystem::Dispatch(count, 512u, [emitter, deltaTime](JobSystem::JobArgs args) {
            IntegrateParticle(*emitter, emitter->particles[args.jobIndex], deltaTime);
        }));
    }
    for (const JobHandle& integration : integrations) integration.Wait();

    // What is alive now that the integration is done, for SimCounts when somebody asked (gauges: assigned, not added). Counted
    // after the wait because the jobs retire particles, and by one pass that exists only for the caller who asked.
    if (SimCounts* const sim = registry.ctx().find<SimCounts>()) {
        uint32_t live = 0;
        for (const ParticleEmitterComponent* emitter : emitters) {
            for (const Particle& particle : emitter->particles) {
                if (particle.active) ++live;
            }
        }
        sim->particleEmitters = static_cast<uint32_t>(emitters.size());
        sim->particlesLive = live;
    }
}

} // namespace Supersonic
