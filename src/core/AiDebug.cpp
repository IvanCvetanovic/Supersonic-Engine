#include "core/AiDebug.hpp"

#include "core/AtomicFile.hpp"
#include "core/Log.hpp"

#include <bit>
#include <iomanip>
#include <locale>
#include <sstream>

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

void world(std::ostringstream& out, const AiWorld& world, std::string_view label) {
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
    world(out, source, label);
    return out.str();
}

std::string Dump(const entt::registry& registry) {
    std::ostringstream out = text();
    out << kHeading;
    for (const auto& [name, published] : AiWorld::Published(registry)) world(out, *published, name);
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

} // namespace Supersonic::AiDebug
