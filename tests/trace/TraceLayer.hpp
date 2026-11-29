#pragma once

// THE OBSERVER OF THE SIMULATION CORPUS (HU17, C0). FROZEN once C0 lands.
//
// A layer that writes down, as text, what a running world looked like at the points a refactor of the frame could
// disturb, so that two builds (the unmodified app, and the app with its tick moved into a driver) or two programs (the
// windowed app and a headless host, C6) can be compared LINE BY LINE. Shared by both hosts, as one text: a second
// copy for the headless host would be a second opinion about what "the same run" means. It includes nothing of the
// renderer, the window or the editor, which is also what lets C6's executable link none of them.
//
// WHAT IS NOT OBSERVED. Every column is a pure function of registry state (and of the input snapshot, for the pointer
// columns): this layer writes NOTHING into the world it reads. It does not call EventQueue::Emit (an accepted one would
// put an event in the hashed pending list, a refused one counts into Dropped() and logs); it asks the question Emit asks
// first, EventQueue::InTick. It adds no component and no ctx entry. A run with this layer pushed and a run without it
// have the same checkpoints; the corpus tool holds that.
//
// THE LINES (one per event, fields separated by one space, floats as the hex of their bits so that nothing is
// rounded, a hash as 16 hex digits):
//
//   H scripted=<n> unresolved=<m> [names=<a,b>]
//       once, from OnAttach, which runs after the startup load: how many entities carry a ScriptComponent and how many
//       DISTINCT script names ScriptRegistry cannot resolve. A run whose plugin is missing says so in its own trace and
//       not only in a log line: TimeStutter, RandomWalk and SignalDemo would otherwise run script-less and read green.
//   S <frame> <tick> <generation>
//       every scene replacement this layer is told of (EngineLayer::OnSceneChanged: once, before the first tick that
//       could read a stale handle, never for the scene the layer was pushed into). `tick` is the clock's AT THAT MOMENT,
//       so a SyncScene that moved below the simulate block shows as a larger tick. The only other sign of a scene change,
//       the SCENE_LOADED event in `ev`, is derived inside EventQueue::BeginTick from the generation, so it is the same
//       whether SyncScene ran before the tick or after it.
//   T <frame> <tick> <hash16> <fixedDelta-bits> <wm> <trk> <ev> <dial>
//       one per tick, from OnFixedUpdate, which runs after that tick's physics and after `++clock.tick`.
//         hash16          StateHash::Compute, read inside the layer.
//         fixedDelta-bits the float the tick was HANDED (the app reads the clock's once a frame).
//         wm              FNV-1a of every WorldTransformComponent matrix, in storage order: the cache the tick's physics
//                         read, because nothing refreshes it inside a tick.
//         trk             enter/stay/exit/tracked-entities/digest: the ContactTracker read through the registry's context,
//                         the digest over (entity stable id, other stable id, phase) in the order the lists hold them.
//         ev              size/digest of EventQueue::Current: the events this tick was delivered.
//         dial            inTick:held,physics,sprites,scripts,contacts,animation,particles (TimeControl and Plan()).
//   F <frame> <tick> <hash16> <alpha-bits> <dropped-bits> <heldTicks> <drawn> <emit> <ptr> <cur> <vp> <asp>
//       one per frame, from OnUpdate, which runs after InterpolationSystem::Apply and before transform pass 1.
//         hash16          the hash AFTER Apply: of the DRAWN pose when an entity is interpolated (HU17 H3).
//         drawn           FNV-1a of every TransformComponent: the pose a final checkpoint would hash.
//         emit            whether EventQueue::Emit would be accepted here, which it must not be after the tick's EndTick.
//         ptr, cur        Input::MousePosition() and Input::EffectiveCursorMode(), which no hash sees.
//         vp, asp         ViewportInfo's rectangle (or `-`), and the primary camera's aspect:yaw:pitch:fov.
//
// The host adds one more after Run returns: `final <tick> <hash16>`.

#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/Input.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/ViewportInfo.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iosfwd>
#include <ostream>
#include <set>
#include <string>

namespace Supersonic::Trace {

// FNV-1a, 64 bit. One text for every digest in the trace.
class Digest {
public:
    void Bytes(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            m_value ^= bytes[i];
            m_value *= 1099511628211ull;
        }
    }
    void U32(uint32_t value) { Bytes(&value, sizeof(value)); }
    void U64(uint64_t value) { Bytes(&value, sizeof(value)); }
    void Float(float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        U32(bits);
    }
    uint64_t Value() const { return m_value; }

private:
    uint64_t m_value{14695981039346656037ull};
};

inline uint32_t FloatBits(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

inline uint64_t DoubleBits(double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

inline std::string Hex16(uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

inline std::string Hex8(uint32_t value) {
    char text[9];
    std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned>(value));
    return text;
}

// An entity by its stable id when the registry hands them out, and by its handle's integer otherwise.
inline uint64_t IdentityOf(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null) return 0;
    const uint64_t stable = EntityIds::Of(registry, entity);
    return stable != EntityIds::kNone ? stable : (uint64_t{1} << 62) + static_cast<uint64_t>(entt::to_integral(entity));
}

// ---- The columns, each a pure function of the registry ----

inline std::string WorldMatrices(entt::registry& registry) {
    Digest digest;
    std::size_t count = 0;
    for (const auto entity : registry.view<WorldTransformComponent>()) {
        const glm::mat4& matrix = registry.get<WorldTransformComponent>(entity).matrix;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) digest.Float(matrix[column][row]);
        }
        ++count;
    }
    digest.U64(count);
    return Hex16(digest.Value());
}

inline std::string DrawnPoses(entt::registry& registry) {
    Digest digest;
    std::size_t count = 0;
    for (const auto entity : registry.view<TransformComponent>()) {
        const TransformComponent& transform = registry.get<TransformComponent>(entity);
        for (int axis = 0; axis < 3; ++axis) digest.Float(transform.position[axis]);
        for (int axis = 0; axis < 3; ++axis) digest.Float(transform.rotation[axis]);
        for (int axis = 0; axis < 3; ++axis) digest.Float(transform.scale[axis]);
        ++count;
    }
    digest.U64(count);
    return Hex16(digest.Value());
}

inline std::string Contacts(entt::registry& registry) {
    const auto* found = registry.ctx().find<ContactTracker*>();
    const ContactTracker* tracker = found != nullptr ? *found : nullptr;
    if (tracker == nullptr) return "-";
    unsigned enter = 0;
    unsigned stay = 0;
    unsigned exit = 0;
    Digest digest;
    for (const auto entity : registry.view<TransformComponent>()) {
        const auto* list = tracker->For(entity);
        if (list == nullptr) continue;
        for (const ContactTracker::Event& event : *list) {
            switch (event.phase) {
                case ContactTracker::Phase::Enter: ++enter; break;
                case ContactTracker::Phase::Stay: ++stay; break;
                case ContactTracker::Phase::Exit: ++exit; break;
            }
            digest.U64(IdentityOf(registry, entity));
            digest.U64(IdentityOf(registry, event.other));
            digest.U32(static_cast<uint32_t>(event.phase));
        }
    }
    return std::to_string(enter) + "/" + std::to_string(stay) + "/" + std::to_string(exit) + "/" +
           std::to_string(tracker->TrackedEntityCount()) + "/" + Hex16(digest.Value());
}

inline std::string Events(const entt::registry& registry) {
    const auto& current = EventQueue::Current(registry);
    Digest digest;
    for (const EventQueue::Event& event : current) {
        digest.U32(event.kind);
        digest.U32(event.name);
        digest.U64(event.source);
        digest.U64(event.target);
        for (float component : event.value) digest.Float(component);
    }
    return std::to_string(current.size()) + "/" + Hex16(digest.Value());
}

inline std::string Dial(const entt::registry& registry) {
    const TimeControl* dial = TimeControl::Find(registry);
    if (dial == nullptr) return "-";
    const TimeControl::TickPlan plan = dial->Plan();
    std::string text = dial->inTick ? "1:" : "0:";
    for (const bool flag : {plan.held, plan.runPhysics, plan.runSprites, plan.runScripts, plan.updateContacts,
                            plan.runAnimation, plan.runParticles}) {
        text += flag ? '1' : '0';
    }
    return text;
}

inline std::string Viewport(const entt::registry& registry) {
    const auto* viewport = registry.ctx().find<ViewportInfo>();
    if (viewport == nullptr) return "-";
    return Hex8(FloatBits(viewport->rect.min.x)) + ":" + Hex8(FloatBits(viewport->rect.min.y)) + ":" +
           Hex8(FloatBits(viewport->rect.max.x)) + ":" + Hex8(FloatBits(viewport->rect.max.y)) + ":" +
           (viewport->pointerOverGame ? "1" : "0");
}

inline std::string PrimaryCamera(entt::registry& registry) {
    for (const auto entity : registry.view<CameraComponent>()) {
        const CameraComponent& camera = registry.get<CameraComponent>(entity);
        if (!camera.isPrimary) continue;
        return Hex8(FloatBits(camera.aspect)) + ":" + Hex8(FloatBits(camera.yaw)) + ":" + Hex8(FloatBits(camera.pitch)) +
               ":" + Hex8(FloatBits(camera.fov));
    }
    return "-";
}

// The observer. Writes to a stream the host owns; null writes nothing (the layer is still pushed, so a run that asks for
// no trace is the same run).
class TraceLayer final : public EngineLayer {
public:
    explicit TraceLayer(std::ostream* out) : m_out(out) {}
    const char* Name() const override { return "SimTrace"; }

    void OnAttach(entt::registry& registry) override {
        std::size_t scripted = 0;
        std::set<std::string> unresolved;
        for (const auto entity : registry.view<ScriptComponent>()) {
            ++scripted;
            const std::string& name = registry.get<ScriptComponent>(entity).scriptName;
            if (ScriptRegistry::Get().Find(name) == nullptr) unresolved.insert(name);
        }
        std::string line = "H scripted=" + std::to_string(scripted) + " unresolved=" + std::to_string(unresolved.size());
        if (!unresolved.empty()) {
            line += " names=";
            bool first = true;
            for (const std::string& name : unresolved) {
                if (!first) line += ",";
                line += name;
                first = false;
            }
        }
        write(line);
    }

    void OnSceneChanged(entt::registry& registry) override {
        const auto* generation = registry.ctx().find<const SceneGeneration>();
        write("S " + std::to_string(m_frame) + " " + std::to_string(tickOf(registry)) + " " +
              std::to_string(generation != nullptr ? generation->value : 0));
    }

    void OnFixedUpdate(entt::registry& registry, float fixedDelta) override {
        write("T " + std::to_string(m_frame) + " " + std::to_string(tickOf(registry)) + " " +
              Hex16(StateHash::Compute(registry)) + " " + Hex8(FloatBits(fixedDelta)) + " " + WorldMatrices(registry) + " " +
              Contacts(registry) + " " + Events(registry) + " " + Dial(registry));
    }

    void OnUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        const double dropped = clock != nullptr ? clock->droppedSeconds : 0.0;
        const float alpha = clock != nullptr ? clock->alpha : 0.0f;
        const uint64_t held = clock != nullptr ? clock->heldTicks : 0;
        const glm::vec2 pointer = Input::MousePosition();
        write("F " + std::to_string(m_frame) + " " + std::to_string(tickOf(registry)) + " " +
              Hex16(StateHash::Compute(registry)) + " " + Hex8(FloatBits(alpha)) + " " + Hex16(DoubleBits(dropped)) + " " +
              std::to_string(held) + " " + DrawnPoses(registry) + " " + (EventQueue::InTick(registry) ? "1" : "0") + " " +
              Hex8(FloatBits(pointer.x)) + ":" + Hex8(FloatBits(pointer.y)) + " " +
              std::to_string(static_cast<int>(Input::EffectiveCursorMode())) + " " + Viewport(registry) + " " +
              PrimaryCamera(registry));
        if (m_out != nullptr) m_out->flush();
        ++m_frame;
    }

private:
    static uint64_t tickOf(const entt::registry& registry) {
        const auto* clock = registry.ctx().find<SimulationClock>();
        return clock != nullptr ? clock->tick : 0;
    }
    void write(const std::string& line) {
        if (m_out != nullptr) *m_out << line << '\n';
    }

    std::ostream* m_out;
    uint64_t m_frame{0};
};

} // namespace Supersonic::Trace
