#include "core/AiDebug.hpp"

#include "core/Activation.hpp"
#include "core/AtomicFile.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/SpatialIndex.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>

namespace Supersonic::AiDebug {

namespace {

const char* statusName(AiStatus status) {
    switch (status) {
        case AiStatus::Idle: return "Idle";
        case AiStatus::Running: return "Running";
        case AiStatus::Success: return "Success";
        case AiStatus::Failure: return "Failure";
    }
    return "?";
}

const char* typeName(AiNodeType type) {
    switch (type) {
        case AiNodeType::Sequence: return "Sequence";
        case AiNodeType::Selector: return "Selector";
        case AiNodeType::Parallel: return "Parallel";
        case AiNodeType::Inverter: return "Inverter";
        case AiNodeType::Repeater: return "Repeater";
        case AiNodeType::Cooldown: return "Cooldown";
        case AiNodeType::Wait: return "Wait";
        case AiNodeType::Condition: return "Condition";
        case AiNodeType::Action: return "Action";
    }
    return "?";
}

const char* typeName(AiType type) {
    switch (type) {
        case AiType::Int: return "Int";
        case AiType::Float: return "Float";
        case AiType::Id: return "Id";
        case AiType::Vec3: return "Vec3";
    }
    return "?";
}

std::string commandName(uint8_t type) {
    switch (static_cast<CommandType>(type)) {
        case CommandType::Stop: return "Stop";
        case CommandType::Move: return "Move";
        case CommandType::Hold: return "Hold";
        case CommandType::Patrol: return "Patrol";
        case CommandType::AttackMove: return "AttackMove";
    }
    return "Type" + std::to_string(type);
}

// The classic locale and nine digits, so that a float reads back as the one it was and no desktop's locale changes the file.
std::ostringstream text() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9);
    return out;
}

void value(std::ostringstream& out, AiType type, const AiCell& cell) {
    switch (type) {
        case AiType::Int: out << static_cast<int32_t>(cell[0]); break;
        case AiType::Float: out << std::bit_cast<float>(cell[0]); break;
        case AiType::Id: out << (static_cast<uint64_t>(cell[0]) | (static_cast<uint64_t>(cell[1]) << 32)); break;
        case AiType::Vec3: out << '(' << std::bit_cast<float>(cell[0]) << ' ' << std::bit_cast<float>(cell[1]) << ' ' << std::bit_cast<float>(cell[2]) << ')'; break;
    }
}

// "3 Condition wants", a node as a line says it.
void node(std::ostringstream& out, const AiBrain& brain, size_t n) {
    out << n << ' ';
    if (n >= brain.nodes.size()) {
        out << '?';
        return;
    }
    const AiNode& at = brain.nodes[n];
    out << typeName(at.type);
    if (at.leaf >= 0 && static_cast<size_t>(at.leaf) < brain.leaves.size()) out << ' ' << brain.leaves[static_cast<size_t>(at.leaf)].name;
}

std::string_view stateName(const AiBrain& brain, size_t state) {
    return state < brain.states.size() ? std::string_view(brain.states[state].name) : std::string_view("?");
}

void tree(std::ostringstream& out, const AiAgentView& view, size_t n, size_t depth) {
    const AiNode& at = view.data->nodes[n];
    out << std::string(2 * depth + 2, ' ');
    node(out, *view.data, n);
    if (at.reactive) out << " reactive";
    out << " [" << statusName(n < view.nodes.size() ? view.nodes[n] : AiStatus::Idle) << "]\n";
    for (size_t i = 0; i < at.count; ++i) tree(out, view, at.first + i, depth + 1);
}

void think(std::ostringstream& out, const AiBrain& brain, const AiTraceThink& t) {
    out << "think tick " << t.tick << " run " << t.run << " status " << statusName(t.status);
    if (!brain.IsTree()) {
        out << " state " << stateName(brain, t.fromState);
        if (t.state != t.fromState) out << " -> " << stateName(brain, t.state);
    }
    out << '\n';
    for (const AiTraceStep& step : t.steps) {
        out << "  ";
        switch (step.kind) {
            case AiTraceStep::Kind::Node:
                out << "node ";
                node(out, brain, step.index);
                out << ' ' << statusName(step.status);
                break;
            case AiTraceStep::Kind::Abort:
                out << "abandoned ";
                node(out, brain, step.index);
                break;
            case AiTraceStep::Kind::Transition: {
                out << "transition " << step.index << ' ' << stateName(brain, t.fromState) << " -> ";
                const bool known = t.fromState < brain.states.size() && step.index < brain.states[t.fromState].transitions.size();
                out << (known ? stateName(brain, brain.states[t.fromState].transitions[step.index].to) : std::string_view("?"));
                out << (step.status == AiStatus::Success ? " taken" : step.status == AiStatus::Failure ? " refused" : " too early");
                break;
            }
            case AiTraceStep::Kind::Enter:
            case AiTraceStep::Kind::Update:
            case AiTraceStep::Kind::Exit:
                out << (step.kind == AiTraceStep::Kind::Enter ? "enter " : step.kind == AiTraceStep::Kind::Update ? "update " : "exit ") << stateName(brain, step.index) << ' '
                    << statusName(step.status);
                break;
        }
        out << '\n';
    }
    for (const AiTraceChange& change : t.changes) {
        const bool known = change.key < brain.keys.size();
        const AiType type = known ? brain.keys[change.key].type : AiType::Int;
        out << "  " << (change.byThink ? "wrote " : "set ") << (known ? brain.keys[change.key].name : std::string("?")) << ' ' << typeName(type) << ' ';
        value(out, type, change.before);
        out << " -> ";
        value(out, type, change.after);
        out << '\n';
    }
    for (const Command& command : t.commands) {
        const glm::vec3 point = Commands::Position(command.point);
        out << "  issued " << commandName(command.type) << " point " << point.x << ' ' << point.y << ' ' << point.z << " target " << command.target << " flags "
            << static_cast<int>(command.flags) << " units";
        for (const uint64_t unit : command.units) out << ' ' << unit;
        out << '\n';
    }
}

void writeWorld(std::ostringstream& out, const AiWorld& world, std::string_view label) {
    out << "world " << label << '\n';
    const AiTrace& trace = world.Trace();
    for (const uint64_t id : trace.Watched()) {
        AiAgentView view;
        if (!world.Inspect(id, view)) continue;   // gone: its history went with it
        out << "agent " << id << " brain " << view.brainName << " thinks " << trace.Thinks(id) << '\n';
        for (size_t i = 0; i < trace.Thinks(id); ++i) {
            const AiTraceThink& t = *trace.Think(id, i);
            const AiBrain* brain = world.BrainData(t.brain);
            if (brain != nullptr) think(out, *brain, t);
        }
    }
}

const char* const kHeading = "# Supersonic AI trace 1\n";

// ---- in the world ---------------------------------------------------------------------------------------------------------------------------

// The agents a picture is of: the watched ones of every published world, or, when none is watched anywhere, all of them.
struct Shown {
    const AiWorld* world{nullptr};
    uint64_t id{0};
    entt::entity entity{entt::null};
};

std::vector<Shown> shownAgents(const entt::registry& registry, bool watchedOnly) {
    const auto published = AiWorld::Published(registry);
    bool anyWatched = false;
    for (const auto& [name, at] : published) anyWatched = anyWatched || !at->Trace().Empty();
    std::vector<Shown> out;
    for (const auto& [name, at] : published) {
        const std::vector<uint64_t> ids = watchedOnly || anyWatched ? at->Trace().Watched() : at->Agents();
        for (const uint64_t id : ids) {
            if (!at->Has(id)) continue;
            const entt::entity entity = EntityIds::Find(registry, id);
            if (entity == entt::null || !registry.all_of<TransformComponent>(entity) || !Activation::IsActive(registry, entity)) continue;
            out.push_back({at, id, entity});
        }
    }
    return out;
}

glm::vec3 positionOf(const entt::registry& registry, entt::entity entity) { return glm::vec3(TransformSystem::GetWorldMatrix(registry, entity)[3]); }

glm::vec2 planeOf(NavBounds::Plane plane, const glm::vec3& at) { return plane == NavBounds::Plane::XY ? glm::vec2(at.x, at.y) : glm::vec2(at.x, at.z); }

// The point of the plane `at`, at the height of `from`.
glm::vec3 onPlane(NavBounds::Plane plane, const glm::vec3& from, const glm::vec2& at) {
    return plane == NavBounds::Plane::XY ? glm::vec3(at.x, at.y, from.z) : glm::vec3(at.x, from.y, at.y);
}

// Where the unit faces: the NavAgent's heading once it has one, else its transform's yaw, as NavAgentSystem reads it.
glm::vec2 headingOf(const entt::registry& registry, entt::entity entity, NavBounds::Plane plane) {
    if (const auto* agent = registry.try_get<NavAgentComponent>(entity)) {
        if (agent->state.heading.x != 0.0f || agent->state.heading.y != 0.0f) return agent->state.heading;
    }
    const glm::vec3 rotation = registry.get<TransformComponent>(entity).rotation;
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(plane == NavBounds::Plane::XY ? rotation.z : rotation.y, s, c);
    return plane == NavBounds::Plane::XY ? glm::vec2(c, s) : glm::vec2(s, c);
}

glm::vec2 turned(const glm::vec2& v, float radians) {
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(radians, s, c);
    return glm::vec2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// The Float key `name`'s value, or 0 when the brain has no such key or one of another type.
float floatKey(const AiAgentView& view, const std::string& name) {
    for (size_t k = 0; k < view.data->keys.size() && k < view.values.size(); ++k) {
        const AiKeyDecl& key = view.data->keys[k];
        if (key.name == name) return key.type == AiType::Float ? std::bit_cast<float>(view.values[k][0]) : 0.0f;
    }
    return 0.0f;
}

constexpr float kMarkHalf = 0.2f;
constexpr float kEndRadius = 0.25f;
constexpr int kEndSegments = 12;
constexpr int kConeSegments = 16;
constexpr int kCircleSegments = 32;

struct Painter {
    WorldShapes& shapes;
    WorldShapePass pass;
    const DebugDrawPalette& palette;
    const Settings& settings;
    glm::vec3 up;   // the plane's normal

    glm::vec3 lifted(const glm::vec3& at) const { return at + up * settings.lift; }
    void line(const glm::vec3& from, const glm::vec3& to, const glm::vec4& colour) { shapes.AddLine(lifted(from), lifted(to), colour, pass); }
    void ring(const glm::vec3& at, const glm::vec4& colour) { shapes.AddCircle(lifted(at), kEndRadius, colour, kEndSegments, up, pass); }

    void route(const glm::vec3& from, const NavAgentComponent::State& state) {
        using Goal = NavAgentComponent::Goal;
        using Status = NavAgentComponent::Status;
        if (state.goal == Goal::None || state.status == Status::Idle || state.status == Status::Arrived) return;
        glm::vec3 at = from;
        if (state.goal == Goal::Path && state.cursor < state.path.size()) {
            for (size_t i = state.cursor; i < state.path.size(); ++i) {
                line(at, state.path[i], palette.aiPath);
                at = state.path[i];
            }
        } else {
            at = state.target;
            line(from, at, palette.aiPath);
        }
        ring(at, palette.aiPath);
    }

    void velocity(const glm::vec3& from, const glm::vec2& planar, const glm::vec4& colour) {
        if (!(std::fabs(planar.x) + std::fabs(planar.y) > 1e-4f)) return;
        const glm::vec3 to = onPlane(settings.plane, from, planeOf(settings.plane, from) + planar * settings.velocitySeconds);
        shapes.AddArrow(lifted(from), lifted(to), colour, 0.15f, pass);
    }

    void blackboard(const entt::registry& registry, const glm::vec3& from, const AiAgentView& view) {
        for (size_t k = 0; k < view.data->keys.size() && k < view.values.size(); ++k) {
            const AiKeyDecl& key = view.data->keys[k];
            const AiCell& cell = view.values[k];
            if (key.type == AiType::Id) {
                const uint64_t id = static_cast<uint64_t>(cell[0]) | (static_cast<uint64_t>(cell[1]) << 32);
                if (id == 0) continue;
                const entt::entity named = EntityIds::Find(registry, id);
                if (named != entt::null && registry.all_of<TransformComponent>(named)) line(from, positionOf(registry, named), palette.aiLink);
            } else if (key.type == AiType::Vec3 && cell != key.initial) {
                shapes.AddCross(lifted(glm::vec3(std::bit_cast<float>(cell[0]), std::bit_cast<float>(cell[1]), std::bit_cast<float>(cell[2]))), kMarkHalf, palette.aiPoint, pass);
            }
        }
    }

    void perception(const glm::vec3& from, const glm::vec2& heading, float range, float degrees) {
        if (!(range > 0.0f) || !std::isfinite(range)) return;
        if (!(degrees > 0.0f && degrees < 360.0f)) {
            shapes.AddCircle(lifted(from), range, palette.aiPerception, kCircleSegments, up, pass);
            return;
        }
        const float half = glm::radians(degrees) * 0.5f;
        for (const float side : {-half, half}) {
            const glm::vec2 edge = turned(heading, side) * range;
            line(from, onPlane(settings.plane, from, planeOf(settings.plane, from) + edge), palette.aiPerception);
        }
        const glm::vec3 ahead = onPlane(settings.plane, from, planeOf(settings.plane, from) + heading) - from;
        shapes.AddArc(lifted(from), range, up, ahead, -half, half, palette.aiPerception, kConeSegments, pass);
    }
};

const Settings& settingsOf(const entt::registry& registry, const Settings& fallback) {
    const Settings* found = registry.ctx().find<const Settings>();
    return found != nullptr ? *found : fallback;
}

} // namespace

std::string Describe(const AiWorld& source, uint64_t id) {
    AiAgentView view;
    if (!source.Inspect(id, view)) return {};
    const AiBrain& brain = *view.data;
    std::ostringstream out = text();
    out << "agent " << id << " brain " << view.brainName << ", " << (brain.IsTree() ? "tree" : "states") << ", status " << statusName(view.status) << ", period "
        << view.period;
    if (view.waiting) out << ", waiting for the cap";
    if (!view.resolved) out << ", leaves missing";
    out << '\n';
    if (brain.IsTree()) {
        if (!brain.nodes.empty()) tree(out, view, 0, 0);
    } else {
        for (size_t i = 0; i < brain.states.size(); ++i) {
            const bool current = view.entered && i == view.state;
            out << "  " << (current ? "> " : "  ") << brain.states[i].name;
            if (current) out << " (since tick " << view.enteredAt << ')';
            out << '\n';
        }
    }
    out << "blackboard\n";
    for (size_t k = 0; k < brain.keys.size() && k < view.values.size(); ++k) {
        out << "  " << brain.keys[k].name << ' ' << typeName(brain.keys[k].type) << ' ';
        value(out, brain.keys[k].type, view.values[k]);
        out << '\n';
    }
    return out.str();
}

std::string Dump(const AiWorld& source, std::string_view label) {
    std::ostringstream out = text();
    out << kHeading;
    writeWorld(out, source, label);
    return out.str();
}

std::string Dump(const entt::registry& registry) {
    std::ostringstream out = text();
    out << kHeading;
    for (const auto& [name, published] : AiWorld::Published(registry)) writeWorld(out, *published, name);
    return out.str();
}

std::string History(const AiWorld& source, uint64_t id, size_t last) {
    std::ostringstream out = text();
    const size_t kept = source.Trace().Thinks(id);
    for (size_t i = kept > last ? kept - last : 0; i < kept; ++i) {
        const AiTraceThink& t = *source.Trace().Think(id, i);
        if (const AiBrain* brain = source.BrainData(t.brain)) think(out, *brain, t);
    }
    return out.str();
}

bool WriteDump(const std::string& path, const std::string& contents) {
    AtomicFile file(path, true);   // binary: the same bytes on every desktop
    if (file.IsOpen()) file.Stream() << contents;
    if (!file.IsOpen() || !file.Commit()) {
        SUPERSONIC_LOG_WARN("Ai") << "[AiDebug] could not write the trace to " << path << std::endl;
        return false;
    }
    SUPERSONIC_LOG_INFO("Ai") << "[AiDebug] wrote the trace to " << path << std::endl;
    return true;
}

uint32_t Emit(const entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& draw, const DebugDrawPalette& palette) {
    const Settings defaults;
    const Settings& settings = settingsOf(registry, defaults);
    const size_t before = shapes.LineCount();
    Painter paint{shapes, draw.throughGeometry ? WorldShapePass::Overlay : WorldShapePass::DepthTested, palette, settings,
                  settings.plane == NavBounds::Plane::XY ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f)};

    // What each unit wanted, by the key the crowd knows it by.
    std::unordered_map<uint64_t, size_t> crowd;
    if (settings.crowd != nullptr) {
        for (size_t slot = 0; slot < settings.crowd->Size(); ++slot) crowd.emplace(settings.crowd->Key(slot), slot);
    }

    for (const Shown& shown : shownAgents(registry, false)) {
        if (!draw.Shows(registry, shown.entity)) continue;
        AiAgentView view;
        if (!shown.world->Inspect(shown.id, view)) continue;
        const glm::vec3 at = positionOf(registry, shown.entity);
        shapes.AddCross(paint.lifted(at), kMarkHalf, palette.aiAgent, paint.pass);
        if (const auto* agent = registry.try_get<NavAgentComponent>(shown.entity)) {
            paint.route(at, agent->state);
            paint.velocity(at, agent->state.velocity, palette.aiVelocity);
        }
        if (const auto found = crowd.find(SpatialKey(registry, shown.entity)); found != crowd.end()) {
            paint.velocity(at, settings.crowd->Preferred(found->second), palette.aiPreferred);
        }
        paint.blackboard(registry, at, view);
        const float range = floatKey(view, settings.rangeKey);
        paint.perception(at, headingOf(registry, shown.entity, settings.plane), range, floatKey(view, settings.angleKey));
    }
    return static_cast<uint32_t>(shapes.LineCount() - before);
}

std::vector<Label> CollectLabels(const entt::registry& registry) {
    const Settings defaults;
    const Settings& settings = settingsOf(registry, defaults);
    std::vector<Label> out;
    for (const Shown& shown : shownAgents(registry, true)) {
        AiAgentView view;
        if (!shown.world->Inspect(shown.id, view)) continue;
        const AiBrain& brain = *view.data;
        std::string what;
        if (brain.IsTree()) {
            // The running nodes are a path from the root; the last one of it says what the agent is doing.
            size_t node = 0;
            if (!view.nodes.empty() && view.nodes[0] == AiStatus::Running) {
                for (bool deeper = true; deeper;) {
                    deeper = false;
                    const AiNode& at = brain.nodes[node];
                    for (size_t i = 0; i < at.count; ++i) {
                        if (view.nodes[at.first + i] != AiStatus::Running) continue;
                        node = at.first + i;
                        deeper = true;
                        break;
                    }
                }
                const AiNode& at = brain.nodes[node];
                what = at.leaf >= 0 ? brain.leaves[static_cast<size_t>(at.leaf)].name : std::string(typeName(at.type));
                what += ' ';
            }
        } else if (view.entered && view.state < brain.states.size()) {
            what = brain.states[view.state].name + " ";
        }
        Label label;
        label.id = shown.id;
        label.position = positionOf(registry, shown.entity) + glm::vec3(0.0f, settings.labelHeight, 0.0f);
        const TagComponent* tag = registry.try_get<TagComponent>(shown.entity);
        label.text = (tag != nullptr && !tag->tag.empty() ? tag->tag : "#" + std::to_string(shown.id)) + " | " + std::string(view.brainName) + ": " + what + "[" +
                     statusName(view.status) + "]";
        out.push_back(std::move(label));
    }
    return out;
}

} // namespace Supersonic::AiDebug
