#include "core/AiWorld.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/OrderSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace Supersonic {

namespace {

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

AiCell cellOf(int32_t v) { return {static_cast<uint32_t>(v), 0u, 0u}; }
AiCell cellOf(float v) { return {std::bit_cast<uint32_t>(v), 0u, 0u}; }
AiCell cellOf(uint64_t id) { return {static_cast<uint32_t>(id), static_cast<uint32_t>(id >> 32), 0u}; }
AiCell cellOf(const glm::vec3& v) { return {std::bit_cast<uint32_t>(v.x), std::bit_cast<uint32_t>(v.y), std::bit_cast<uint32_t>(v.z)}; }

int32_t asInt(const AiCell& c) { return static_cast<int32_t>(c[0]); }
float asFloat(const AiCell& c) { return std::bit_cast<float>(c[0]); }
uint64_t asId(const AiCell& c) { return static_cast<uint64_t>(c[0]) | (static_cast<uint64_t>(c[1]) << 32); }
glm::vec3 asVec3(const AiCell& c) { return glm::vec3(std::bit_cast<float>(c[0]), std::bit_cast<float>(c[1]), std::bit_cast<float>(c[2])); }

constexpr uint8_t kBytesVersion = 1;
// Set in an agent's encoded period when it was added with a period of its own, which a brain loaded again leaves alone.
constexpr uint32_t kOwnPeriod = 0x80000000u;

// The state's two readers: the bytes of a checkpoint and the state hash's named writes.
struct BytesSink {
    std::string out;
    void raw(uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>(static_cast<uint8_t>(v >> (8 * i))));
    }
    void u8(const char*, uint64_t, uint8_t v) { raw(v, 1); }
    void u32(const char*, uint64_t, uint32_t v) { raw(v, 4); }
    void u64(const char*, uint64_t, uint64_t v) { raw(v, 8); }
    void text(const char*, uint64_t, const std::string& s) {
        raw(s.size(), 4);
        out += s;
    }
};

struct HashSink {
    StateHash::Mixer& out;
    void u8(const char* name, uint64_t index, uint8_t v) { out.Named(name, index).U64(v); }
    void u32(const char* name, uint64_t index, uint32_t v) { out.Named(name, index).U64(v); }
    void u64(const char* name, uint64_t index, uint64_t v) { out.Named(name, index).U64(v); }
    void text(const char* name, uint64_t index, const std::string& s) { out.Named(name, index).Text(s); }
};

// Reads what BytesSink wrote; `ok` goes false, and stays false, at the first thing that is not there or is not allowed.
struct Reader {
    const std::string& in;
    size_t at{0};
    bool ok{true};

    size_t left() const { return in.size() - at; }
    uint64_t raw(int bytes) {
        if (!ok || left() < static_cast<size_t>(bytes)) {
            ok = false;
            return 0;
        }
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(static_cast<uint8_t>(in[at++])) << (8 * i);
        return v;
    }
    uint8_t u8() { return static_cast<uint8_t>(raw(1)); }
    uint32_t u32() { return static_cast<uint32_t>(raw(4)); }
    uint64_t u64() { return raw(8); }
    bool require(bool holds) {
        ok = ok && holds;
        return ok;
    }
};

// Whether a stored cell is one a write of `type` makes.
bool cellHolds(AiType type, const AiCell& c) {
    switch (type) {
        case AiType::Int: return c[1] == 0 && c[2] == 0;
        case AiType::Float: return c[1] == 0 && c[2] == 0 && std::isfinite(asFloat(c));
        case AiType::Id: return c[2] == 0 && asId(c) <= EntityIds::kMax;
        case AiType::Vec3: return finite(asVec3(c));
    }
    return false;
}

struct PublishedAi {
    std::map<std::string, AiWorld*> worlds;
};

AiWorld* publishedWorld(const entt::registry& registry, const std::string& name) {
    const auto* directory = registry.ctx().find<PublishedAi>();
    if (directory == nullptr) return nullptr;
    const auto found = directory->worlds.find(name);
    return found == directory->worlds.end() ? nullptr : found->second;
}

} // namespace

// ---- what a leaf is handed ------------------------------------------------------------------------------------------------------------------

size_t AiContext::ArgCount() const { return m_leaf->args.size(); }
double AiContext::Arg(size_t index, double fallback) const { return index < m_leaf->args.size() ? m_leaf->args[index] : fallback; }
size_t AiContext::KeyCount() const { return m_leaf->keys.size(); }
AiKey AiContext::KeyArg(size_t index) const {
    return index < m_leaf->keys.size() ? m_world->m_brains[m_brain].keys[m_leaf->keys[index]] : kAiNoKey;
}
AiKey AiContext::Key(std::string_view name) const { return m_world->Key(name); }

int32_t AiContext::Int(AiKey key, int32_t fallback) const {
    const AiCell* c = m_world->cell(m_brain, m_slot, key, AiType::Int);
    return c != nullptr ? asInt(*c) : fallback;
}
float AiContext::Float(AiKey key, float fallback) const {
    const AiCell* c = m_world->cell(m_brain, m_slot, key, AiType::Float);
    return c != nullptr ? asFloat(*c) : fallback;
}
uint64_t AiContext::Id(AiKey key, uint64_t fallback) const {
    const AiCell* c = m_world->cell(m_brain, m_slot, key, AiType::Id);
    return c != nullptr ? asId(*c) : fallback;
}
glm::vec3 AiContext::Vec3(AiKey key, const glm::vec3& fallback) const {
    const AiCell* c = m_world->cell(m_brain, m_slot, key, AiType::Vec3);
    return c != nullptr ? asVec3(*c) : fallback;
}

bool AiContext::SetInt(AiKey key, int32_t value) { return m_world->write(m_brain, m_slot, key, AiType::Int, cellOf(value)); }
bool AiContext::SetFloat(AiKey key, float value) { return std::isfinite(value) && m_world->write(m_brain, m_slot, key, AiType::Float, cellOf(value)); }
bool AiContext::SetId(AiKey key, uint64_t value) { return value <= EntityIds::kMax && m_world->write(m_brain, m_slot, key, AiType::Id, cellOf(value)); }
bool AiContext::SetVec3(AiKey key, const glm::vec3& value) { return finite(value) && m_world->write(m_brain, m_slot, key, AiType::Vec3, cellOf(value)); }

glm::vec3 AiContext::Position() const { return glm::vec3(TransformSystem::CurrentWorldMatrix(*m_registry, m_entity)[3]); }

bool AiContext::PositionOf(uint64_t id, glm::vec3& out) const {
    const entt::entity entity = EntityIds::Find(*m_registry, id);
    if (entity == entt::null || !m_registry->all_of<TransformComponent>(entity)) return false;
    out = glm::vec3(TransformSystem::CurrentWorldMatrix(*m_registry, entity)[3]);
    return true;
}

const SpatialGrid* AiContext::Grid() const { return m_inputs->spatial != nullptr ? &m_inputs->spatial->Grid() : nullptr; }

size_t AiContext::Nearby(float radius, std::vector<uint64_t>& out, uint32_t layerMask) const {
    const SpatialGrid* grid = Grid();
    if (grid == nullptr) return 0;
    SpatialGrid::Filter filter;
    filter.layerMask = layerMask;
    filter.ignore = m_self;
    std::vector<SpatialGrid::Found> found;
    grid->OverlapSphere(Position(), radius, filter, found);
    size_t added = 0;
    for (const SpatialGrid::Found& f : found) {
        if (f.id == 0 || f.id > EntityIds::kMax) continue;   // an entry with no stable id names nobody a leaf could hold on to
        out.push_back(f.id);
        ++added;
    }
    return added;
}

uint64_t AiContext::Nearest(float radius, uint32_t layerMask) const {
    const SpatialGrid* grid = Grid();
    if (grid == nullptr) return 0;
    SpatialGrid::Filter filter;
    filter.layerMask = layerMask;
    filter.ignore = m_self;
    std::vector<SpatialGrid::Found> found;
    grid->OverlapSphere(Position(), radius, filter, found);
    uint64_t best = 0;
    double distance = 0.0;
    for (const SpatialGrid::Found& f : found) {   // ascending by id, so the lower id keeps a tie
        if (f.id == 0 || f.id > EntityIds::kMax || (best != 0 && f.distanceSquared >= distance)) continue;
        best = f.id;
        distance = f.distanceSquared;
    }
    return best;
}

RandomStream& AiContext::Random() {
    return RandomService::Get(*m_registry).Stream(m_world->m_settings.randomStream, RandomService::EntitySalt(*m_registry, m_entity));
}

bool AiContext::Issue(uint8_t type, const glm::vec3& point, uint64_t target, uint8_t flags) {
    Command command;
    if (m_inputs->commands == nullptr || type == 0 || target > EntityIds::kMax || !Commands::Quantise(point, command.point)) return false;
    command.type = type;
    command.flags = flags;
    command.target = target;
    const OwnerComponent* owner = m_registry->try_get<OwnerComponent>(m_entity);
    command.player = owner != nullptr ? owner->player : PlayerId{0};
    command.sequence = m_world->m_sequence++;
    command.units = {m_self};
    if (m_record != nullptr) m_record->commands.push_back(command);
    m_inputs->commands->push_back(std::move(command));
    return true;
}

// ---- the world -----------------------------------------------------------------------------------------------------------------------------

AiWorld::AiWorld(const AiLeafRegistry& leaves, AiSettings settings)
    : m_leaves(leaves), m_settings(settings), m_resolvedVersion(leaves.Version()) {}

int AiWorld::brainIndex(std::string_view name) const {
    for (size_t i = 0; i < m_brains.size(); ++i) {
        if (m_brains[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

bool AiWorld::HasBrain(std::string_view name) const { return brainIndex(name) >= 0; }

bool AiWorld::resolve(Brain& brain, std::string* missing, int* line) const {
    const std::vector<AiLeafRef>& refs = brain.data.leaves;
    brain.actions.assign(refs.size(), nullptr);
    brain.conditions.assign(refs.size(), nullptr);
    brain.resolved = true;
    for (size_t i = 0; i < refs.size(); ++i) {
        const AiLeafRef& ref = refs[i];
        if (ref.condition) brain.conditions[i] = m_leaves.FindCondition(ref.name);
        else brain.actions[i] = m_leaves.FindAction(ref.name);
        if (brain.conditions[i] != nullptr || brain.actions[i] != nullptr) continue;
        if (brain.resolved) {
            if (missing != nullptr) *missing = (ref.condition ? std::string("condition \"") : std::string("action \"")) + ref.name + "\"";
            if (line != nullptr) *line = ref.line;
        }
        brain.resolved = false;
    }
    return brain.resolved;
}

bool AiWorld::LoadBrain(const std::string& name, std::string_view text, std::string& error) {
    error.clear();
    if (m_updating) {
        error = name + ": a brain cannot be loaded while the agents are thinking";
        return false;
    }
    if (name.empty() || name.size() > kMaxBrainName) {
        error = name + ": a brain's name is 1 to " + std::to_string(kMaxBrainName) + " bytes";
        return false;
    }
    Brain brain;
    brain.name = name;
    if (!ParseAiBrain(name, text, brain.data, error)) return false;
    std::string missing;
    int line = 0;
    if (!resolve(brain, &missing, &line)) {
        error = name + ":" + std::to_string(line) + ": there is no " + missing;
        return false;
    }
    brain.fingerprint = brain.data.Fingerprint();
    for (const AiKeyDecl& key : brain.data.keys) {
        const auto [found, added] = m_keys.emplace(key.name, static_cast<AiKey>(m_keyNames.size()));
        if (added) m_keyNames.push_back(key.name);
        brain.keys.push_back(found->second);
    }
    const int existing = brainIndex(name);
    if (existing < 0) m_brains.push_back(std::move(brain));
    else replaceBrain(static_cast<size_t>(existing), std::move(brain));
    return true;
}

void AiWorld::replaceBrain(size_t index, Brain brain) {
    Brain old = std::move(m_brains[index]);
    m_brains[index] = std::move(brain);
    // The agents of the old brain start over in the new one, keeping the values of the keys whose name and type are unchanged.
    Brain& fresh = m_brains[index];
    for (Agent& agent : m_agents) {
        if (agent.brain != index) continue;
        const uint32_t oldSlot = agent.slot;
        agent.slot = takeSlot(fresh);
        for (size_t k = 0; k < fresh.keys.size(); ++k) {
            for (size_t o = 0; o < old.keys.size(); ++o) {
                if (old.keys[o] != fresh.keys[k] || old.data.keys[o].type != fresh.data.keys[k].type) continue;
                fresh.values[agent.slot * fresh.keys.size() + k] = old.values[oldSlot * old.keys.size() + o];
            }
        }
        if (!agent.ownPeriod) agent.period = fresh.data.period;
        start(agent);
        m_trace.Forget(agent.id);
    }
}

uint32_t AiWorld::takeSlot(Brain& brain) {
    uint32_t slot = 0;
    if (!brain.freeSlots.empty()) {
        slot = brain.freeSlots.back();
        brain.freeSlots.pop_back();
    } else {
        slot = brain.slots++;
        brain.values.resize(static_cast<size_t>(brain.slots) * brain.keys.size());
        brain.nodeStatus.resize(static_cast<size_t>(brain.slots) * brain.data.nodes.size());
        brain.memo.resize(static_cast<size_t>(brain.slots) * brain.data.nodes.size());
    }
    for (size_t k = 0; k < brain.keys.size(); ++k) brain.values[slot * brain.keys.size() + k] = brain.data.keys[k].initial;
    return slot;
}

void AiWorld::releaseSlot(Brain& brain, uint32_t slot) { brain.freeSlots.push_back(slot); }

void AiWorld::start(Agent& agent) {
    Brain& brain = m_brains[agent.brain];
    const size_t nodes = brain.data.nodes.size();
    std::fill_n(brain.nodeStatus.begin() + static_cast<std::ptrdiff_t>(agent.slot * nodes), nodes, static_cast<uint8_t>(AiStatus::Idle));
    std::fill_n(brain.memo.begin() + static_cast<std::ptrdiff_t>(agent.slot * nodes), nodes, uint64_t{0});
    agent.due = 0;
    agent.enteredAt = 0;
    agent.state = 0;
    agent.entered = false;
    agent.status = static_cast<uint8_t>(AiStatus::Idle);
}

AiWorld::Agent* AiWorld::find(uint64_t id) {
    const auto at = std::lower_bound(m_agents.begin(), m_agents.end(), id, [](const Agent& a, uint64_t wanted) { return a.id < wanted; });
    return at != m_agents.end() && at->id == id ? &*at : nullptr;
}

const AiWorld::Agent* AiWorld::find(uint64_t id) const { return const_cast<AiWorld*>(this)->find(id); }

bool AiWorld::Add(entt::registry& registry, entt::entity entity, std::string_view brain, uint32_t period) {
    const int index = brainIndex(brain);
    if (m_updating || index < 0 || period > kMaxBrainPeriod || !registry.valid(entity)) return false;
    const EntityIds::Id id = EntityIds::Assign(registry, entity);
    if (id == EntityIds::kNone) return false;
    if (const Agent* old = find(id)) releaseSlot(m_brains[old->brain], old->slot);

    Brain& chosen = m_brains[static_cast<size_t>(index)];
    Agent agent;
    agent.id = id;
    agent.brain = static_cast<uint16_t>(index);
    agent.slot = takeSlot(chosen);
    agent.ownPeriod = period != 0;
    agent.period = period != 0 ? period : chosen.data.period;
    agent.held = entity;
    agent.heldIn = SceneGenerationOf(registry);
    start(agent);
    const auto at = std::lower_bound(m_agents.begin(), m_agents.end(), agent.id, [](const Agent& a, uint64_t wanted) { return a.id < wanted; });
    if (at != m_agents.end() && at->id == agent.id) *at = agent;
    else m_agents.insert(at, agent);
    m_trace.Forget(id);   // added again it starts over, and so does its history: the node numbers and keys are this brain's
    return true;
}

bool AiWorld::Remove(uint64_t id) {
    if (m_updating) return false;
    const Agent* agent = find(id);
    if (agent == nullptr) return false;
    releaseSlot(m_brains[agent->brain], agent->slot);
    m_agents.erase(m_agents.begin() + (agent - m_agents.data()));
    return true;
}

std::vector<uint64_t> AiWorld::Agents() const {
    std::vector<uint64_t> out;
    out.reserve(m_agents.size());
    for (const Agent& agent : m_agents) out.push_back(agent.id);
    return out;
}

void AiWorld::Clear() {
    if (m_updating) return;
    m_agents.clear();
    for (Brain& brain : m_brains) {
        brain.values.clear();
        brain.nodeStatus.clear();
        brain.memo.clear();
        brain.freeSlots.clear();
        brain.slots = 0;
    }
    m_tick = 0;
    m_sequence = 0;
    m_trace.Clear();
}

void AiWorld::resolveIfMoved() {
    if (m_resolvedVersion == m_leaves.Version()) return;
    m_resolvedVersion = m_leaves.Version();
    for (Brain& brain : m_brains) resolve(brain, nullptr, nullptr);
}

AiReport AiWorld::Update(entt::registry& registry, const AiInputs& inputs) {
    AiReport report;
    if (m_updating) return report;
    resolveIfMoved();

    // Who is gone, who comes due, and who is waiting.
    const bool anyOff = Activation::Any(registry);
    m_scratch.clear();
    const uint64_t generation = SceneGenerationOf(registry);
    size_t kept = 0;
    for (size_t i = 0; i < m_agents.size(); ++i) {
        Agent agent = m_agents[i];
        const entt::entity entity = EntityIds::Find(registry, agent.id);
        // An id can be handed to another entity without the scene being replaced (an additive scene unloaded and one loaded at the same boundary places its file's
        // numbers): that entity is not the agent. A scene replaced or restored keeps agents by their ids.
        const bool another = agent.held != entt::null && agent.heldIn == generation && agent.held != entity;
        agent.held = entity;
        agent.heldIn = generation;
        if (entity == entt::null || another) {
            releaseSlot(m_brains[agent.brain], agent.slot);
            ++report.removed;
            continue;
        }
        if (anyOff && !Activation::IsActive(registry, entity)) {
            agent.due = 0;
        } else if (!m_brains[agent.brain].resolved) {
            agent.due = 0;
            ++report.unresolved;
        } else {
            if (agent.due == 0 && m_tick % agent.period == agent.id % agent.period) agent.due = m_tick + 1;
            if (agent.due != 0) m_scratch.push_back(kept);
        }
        m_agents[kept++] = agent;
    }
    m_agents.resize(kept);

    // Up to the cap, the longest waiting first (by id among those of one tick), run in ascending id order, which is the agents' own.
    const size_t cap = m_settings.maxThinksPerTick;
    if (cap != 0 && m_scratch.size() > cap) {
        report.waiting = static_cast<uint32_t>(m_scratch.size() - cap);
        std::nth_element(m_scratch.begin(), m_scratch.begin() + static_cast<std::ptrdiff_t>(cap), m_scratch.end(), [this](size_t a, size_t b) {
            return m_agents[a].due != m_agents[b].due ? m_agents[a].due < m_agents[b].due : a < b;
        });
        m_scratch.resize(cap);
        std::sort(m_scratch.begin(), m_scratch.end());
    }

    m_updating = true;
    for (const size_t index : m_scratch) {
        Agent& agent = m_agents[index];
        think(agent, registry, inputs);
        agent.due = 0;
        ++report.thought;
    }
    m_updating = false;
    ++m_tick;
    return report;
}

void AiWorld::think(Agent& agent, entt::registry& registry, const AiInputs& inputs) {
    Brain& brain = m_brains[agent.brain];
    AiContext context;
    context.m_world = this;
    context.m_self = agent.id;
    context.m_tick = m_tick;
    context.m_brain = agent.brain;
    context.m_slot = agent.slot;
    context.m_registry = &registry;
    context.m_entity = EntityIds::Find(registry, agent.id);
    context.m_inputs = &inputs;
    // The history of a watched agent (core/AiTrace.hpp) is recorded into a record of the world's own and handed over at the end.
    const size_t keys = brain.keys.size();
    if (!m_trace.Empty() && m_trace.Watching(agent.id)) {
        m_recording.Reset();
        m_recording.fromState = brain.data.IsTree() ? uint16_t{0} : (agent.entered ? agent.state : brain.data.initial);
        m_before.assign(brain.values.begin() + static_cast<std::ptrdiff_t>(agent.slot * keys), brain.values.begin() + static_cast<std::ptrdiff_t>((agent.slot + 1) * keys));
        context.m_record = &m_recording;
    }
    if (brain.data.IsTree()) {
        const size_t at = agent.slot * brain.data.nodes.size();
        agent.status = static_cast<uint8_t>(tickNode(brain, brain.nodeStatus.data() + at, brain.memo.data() + at, context, 0));
    } else {
        stepStates(agent, context);
    }
    if (context.m_record != nullptr) {
        m_recording.tick = m_tick;
        const SimulationClock* clock = registry.ctx().find<const SimulationClock>();
        m_recording.run = clock != nullptr ? clock->runTick : 0;
        m_recording.brain = agent.brain;
        m_recording.state = brain.data.IsTree() ? uint16_t{0} : agent.state;
        m_recording.status = static_cast<AiStatus>(agent.status);
        m_trace.Commit(agent.id, m_recording, m_before, std::span<const AiCell>(brain.values.data() + agent.slot * keys, keys));
    }
}

AiStatus AiWorld::callAction(const Brain& brain, AiContext& context, int32_t leaf, bool entering) {
    context.m_leaf = &brain.data.leaves[static_cast<size_t>(leaf)];
    context.m_entering = entering;
    const AiStatus answer = brain.actions[static_cast<size_t>(leaf)](context);
    return answer == AiStatus::Running || answer == AiStatus::Success ? answer : AiStatus::Failure;
}

bool AiWorld::callCondition(const Brain& brain, AiContext& context, int32_t leaf) {
    context.m_leaf = &brain.data.leaves[static_cast<size_t>(leaf)];
    context.m_entering = true;
    return brain.conditions[static_cast<size_t>(leaf)](context);
}

void AiWorld::resetSubtree(const AiBrain& brain, uint8_t* status, size_t node) {
    status[node] = static_cast<uint8_t>(AiStatus::Idle);
    for (size_t child = brain.nodes[node].first; child < static_cast<size_t>(brain.nodes[node].first) + brain.nodes[node].count; ++child) {
        resetSubtree(brain, status, child);
    }
}

// One node's turn. A node is Running only while its parent is: what a composite stops running it resets (memos stay, so a Cooldown keeps cooling).
AiStatus AiWorld::tickNode(const Brain& brain, uint8_t* status, uint64_t* memo, AiContext& context, size_t n) {
    const AiNode& node = brain.data.nodes[n];
    const bool wasRunning = status[n] == static_cast<uint8_t>(AiStatus::Running);
    const size_t first = node.first;
    AiStatus result = AiStatus::Failure;
    AiTraceThink* const record = context.m_record;
    const size_t step = record != nullptr ? record->steps.size() : 0;   // this node's, filled in with its answer at the end
    if (record != nullptr) record->steps.push_back({AiTraceStep::Kind::Node, static_cast<uint16_t>(n), AiStatus::Idle});
    switch (node.type) {
        case AiNodeType::Condition:
            result = callCondition(brain, context, node.leaf) ? AiStatus::Success : AiStatus::Failure;
            break;
        case AiNodeType::Action:
            result = callAction(brain, context, node.leaf, !wasRunning);
            break;
        case AiNodeType::Sequence:
        case AiNodeType::Selector: {
            const AiStatus goOn = node.type == AiNodeType::Sequence ? AiStatus::Success : AiStatus::Failure;
            const size_t running = wasRunning ? static_cast<size_t>(memo[n]) : node.count;   // node.count: none
            result = goOn;
            for (size_t i = wasRunning && !node.reactive ? running : 0; i < node.count; ++i) {
                const AiStatus child = tickNode(brain, status, memo, context, first + i);
                if (child == goOn) continue;
                // A reactive composite that stopped short of the child that had been running abandons it.
                if (running < node.count && running > i) {
                    resetSubtree(brain.data, status, first + running);
                    if (record != nullptr) record->steps.push_back({AiTraceStep::Kind::Abort, static_cast<uint16_t>(first + running), AiStatus::Idle});
                }
                if (child == AiStatus::Running) memo[n] = i;
                result = child;
                break;
            }
            break;
        }
        case AiNodeType::Parallel: {
            if (!wasRunning) {
                for (size_t i = 0; i < node.count; ++i) resetSubtree(brain.data, status, first + i);
            }
            uint32_t succeeded = 0, failed = 0;
            for (size_t i = 0; i < node.count; ++i) {
                AiStatus child = static_cast<AiStatus>(status[first + i]);
                if (child != AiStatus::Success && child != AiStatus::Failure) child = tickNode(brain, status, memo, context, first + i);
                if (child == AiStatus::Success) ++succeeded;
                else if (child == AiStatus::Failure) ++failed;
            }
            if (succeeded >= node.param) result = AiStatus::Success;
            else if (failed > node.count - node.param) result = AiStatus::Failure;
            else result = AiStatus::Running;
            if (result != AiStatus::Running) {
                for (size_t i = 0; i < node.count; ++i) resetSubtree(brain.data, status, first + i);
            }
            break;
        }
        case AiNodeType::Inverter: {
            const AiStatus child = tickNode(brain, status, memo, context, first);
            result = child == AiStatus::Running ? child : (child == AiStatus::Success ? AiStatus::Failure : AiStatus::Success);
            break;
        }
        case AiNodeType::Repeater: {
            if (!wasRunning) memo[n] = 0;
            const AiStatus child = tickNode(brain, status, memo, context, first);
            if (child == AiStatus::Failure) result = AiStatus::Failure;
            else if (child == AiStatus::Success && node.param != 0 && ++memo[n] >= node.param) result = AiStatus::Success;
            else result = AiStatus::Running;
            break;
        }
        case AiNodeType::Cooldown:
            if (!wasRunning && m_tick < memo[n]) break;   // Failure, and the child not run
            result = tickNode(brain, status, memo, context, first);
            if (result != AiStatus::Running) memo[n] = m_tick + node.param;
            break;
        case AiNodeType::Wait:
            if (!wasRunning) memo[n] = m_tick + node.param;
            result = m_tick >= memo[n] ? AiStatus::Success : AiStatus::Running;
            break;
    }
    status[n] = static_cast<uint8_t>(result);
    if (record != nullptr) record->steps[step].status = result;
    return result;
}

void AiWorld::stepStates(Agent& agent, AiContext& context) {
    const Brain& brain = m_brains[agent.brain];
    const std::vector<AiState>& states = brain.data.states;
    const auto hook = [&](AiTraceStep::Kind kind, int32_t leaf, bool entering) {
        context.m_stateTicks = m_tick - agent.enteredAt;
        if (leaf < 0) return AiStatus::Running;
        const AiStatus answer = callAction(brain, context, leaf, entering);
        if (context.m_record != nullptr) context.m_record->steps.push_back({kind, agent.state, answer});
        return answer;
    };
    const auto enter = [&](uint16_t state) {
        agent.state = state;
        agent.enteredAt = m_tick;
        hook(AiTraceStep::Kind::Enter, states[state].enter, true);
    };
    if (!agent.entered) {
        agent.entered = true;
        enter(brain.data.initial);
    } else {
        // At most one transition a think: the first whose ticks have passed and whose conditions all hold.
        const std::vector<AiTransition>& transitions = states[agent.state].transitions;
        for (size_t i = 0; i < transitions.size(); ++i) {
            const AiTransition& t = transitions[i];
            const auto looked = [&](AiStatus answer) {
                if (context.m_record != nullptr) context.m_record->steps.push_back({AiTraceStep::Kind::Transition, static_cast<uint16_t>(i), answer});
            };
            if (m_tick - agent.enteredAt < t.afterTicks) {
                looked(AiStatus::Idle);
                continue;
            }
            context.m_stateTicks = m_tick - agent.enteredAt;
            bool holds = true;
            for (size_t c = 0; holds && c < t.when.size(); ++c) holds = callCondition(brain, context, t.when[c].leaf) != t.when[c].negate;
            looked(holds ? AiStatus::Success : AiStatus::Failure);
            if (!holds) continue;
            hook(AiTraceStep::Kind::Exit, states[agent.state].exit, false);
            enter(t.to);
            break;
        }
    }
    agent.status = static_cast<uint8_t>(hook(AiTraceStep::Kind::Update, states[agent.state].update, agent.enteredAt == m_tick));
}

AiStatus AiWorld::NodeStatus(uint64_t id, size_t node) const {
    const Agent* agent = find(id);
    if (agent == nullptr) return AiStatus::Idle;
    const Brain& brain = m_brains[agent->brain];
    if (node >= brain.data.nodes.size()) return AiStatus::Idle;
    return static_cast<AiStatus>(brain.nodeStatus[agent->slot * brain.data.nodes.size() + node]);
}

std::string_view AiWorld::StateName(uint64_t id) const {
    const Agent* agent = find(id);
    if (agent == nullptr || !agent->entered) return {};
    return m_brains[agent->brain].data.states[agent->state].name;
}

AiStatus AiWorld::Status(uint64_t id) const {
    const Agent* agent = find(id);
    return agent != nullptr ? static_cast<AiStatus>(agent->status) : AiStatus::Idle;
}

std::vector<uint16_t> AiWorld::brainsInUse() const {
    std::vector<bool> used(m_brains.size(), false);
    for (const Agent& agent : m_agents) used[agent.brain] = true;
    std::vector<uint16_t> out;
    for (size_t i = 0; i < m_brains.size(); ++i) {
        if (used[i]) out.push_back(static_cast<uint16_t>(i));
    }
    std::sort(out.begin(), out.end(), [this](uint16_t a, uint16_t b) { return m_brains[a].name < m_brains[b].name; });
    return out;
}

template <typename Sink>
void AiWorld::walk(Sink& sink) const {
    sink.u8("version", 0, kBytesVersion);
    sink.u64("tick", 0, m_tick);
    sink.u32("sequence", 0, m_sequence);
    // The brains the agents run, by name: the order they were loaded in is not state.
    const std::vector<uint16_t> used = brainsInUse();
    std::vector<uint32_t> place(m_brains.size(), 0);
    sink.u32("brains", 0, static_cast<uint32_t>(used.size()));
    for (size_t i = 0; i < used.size(); ++i) {
        place[used[i]] = static_cast<uint32_t>(i);
        sink.text("brain.name", i, m_brains[used[i]].name);
        sink.u64("brain.print", i, m_brains[used[i]].fingerprint);
    }
    sink.u32("agents", 0, static_cast<uint32_t>(m_agents.size()));
    for (const Agent& agent : m_agents) {
        const Brain& brain = m_brains[agent.brain];
        sink.u64("agent.id", agent.id, agent.id);
        sink.u32("agent.brain", agent.id, place[agent.brain]);
        sink.u32("agent.period", agent.id, agent.period | (agent.ownPeriod ? kOwnPeriod : 0u));
        sink.u64("agent.due", agent.id, agent.due);
        sink.u8("agent.status", agent.id, agent.status);
        sink.u8("agent.entered", agent.id, agent.entered ? 1 : 0);
        sink.u32("agent.state", agent.id, agent.state);
        sink.u64("agent.enteredAt", agent.id, agent.enteredAt);
        const size_t keys = brain.keys.size();
        for (size_t k = 0; k < keys; ++k) {
            for (const uint32_t word : brain.values[agent.slot * keys + k]) sink.u32("agent.value", agent.id, word);
        }
        const size_t nodes = brain.data.nodes.size();
        for (size_t n = 0; n < nodes; ++n) sink.u8("agent.node", agent.id, brain.nodeStatus[agent.slot * nodes + n]);
        for (size_t n = 0; n < nodes; ++n) sink.u64("agent.memo", agent.id, brain.memo[agent.slot * nodes + n]);
    }
}

std::string AiWorld::Encode() const {
    BytesSink sink;
    walk(sink);
    return std::move(sink.out);
}

bool AiWorld::Decode(const std::string& bytes) {
    if (m_updating) return false;
    Reader r{bytes};
    r.require(r.u8() == kBytesVersion);
    const uint64_t tick = r.u64();
    const uint32_t sequence = r.u32();

    const uint32_t brains = r.u32();
    r.require(brains <= m_brains.size());
    std::vector<size_t> table;
    std::string previous;
    for (uint32_t i = 0; r.ok && i < brains; ++i) {
        const uint32_t length = r.u32();
        if (!r.require(length >= 1 && length <= kMaxBrainName && length <= r.left())) break;
        const std::string name = bytes.substr(r.at, length);
        r.at += length;
        const int index = brainIndex(name);
        if (!r.require(r.u64() == (index >= 0 ? m_brains[static_cast<size_t>(index)].fingerprint : 0u) && index >= 0 && (i == 0 || previous < name))) break;
        previous = name;
        table.push_back(static_cast<size_t>(index));
    }

    struct Read {
        Agent agent;
        std::vector<AiCell> values;
        std::vector<uint8_t> nodeStatus;
        std::vector<uint64_t> memo;
    };
    std::vector<Read> read;
    std::vector<bool> used(table.size(), false);
    const uint32_t agents = r.u32();
    r.require(agents <= r.left() / 38);   // the fixed part of an agent
    uint64_t before = 0;
    for (uint32_t i = 0; r.ok && i < agents; ++i) {
        Read record;
        Agent& agent = record.agent;
        agent.id = r.u64();
        const uint32_t place = r.u32();
        const uint32_t period = r.u32();
        agent.ownPeriod = (period & kOwnPeriod) != 0;
        agent.period = period & ~kOwnPeriod;
        agent.due = r.u64();
        agent.status = r.u8();
        const uint8_t entered = r.u8();
        const uint32_t state = r.u32();
        agent.enteredAt = r.u64();
        if (!r.require(agent.id > before && agent.id <= EntityIds::kMax && place < table.size())) break;
        before = agent.id;
        used[place] = true;
        agent.brain = static_cast<uint16_t>(table[place]);
        const Brain& brain = m_brains[agent.brain];
        const bool tree = brain.data.IsTree();
        if (!r.require(agent.period >= 1 && agent.period <= kMaxBrainPeriod && (agent.due == 0 || agent.due - 1 <= tick) && agent.status <= 3 &&
                       entered <= (tree ? 0 : 1) && state < std::max<size_t>(1, brain.data.states.size()) && agent.enteredAt <= tick &&
                       (entered != 0 || (state == 0 && agent.enteredAt == 0)))) {   // nothing has been entered
            break;
        }
        agent.entered = entered != 0;
        agent.state = static_cast<uint16_t>(state);
        for (size_t k = 0; r.ok && k < brain.keys.size(); ++k) {
            AiCell cell{};
            for (uint32_t& word : cell) word = r.u32();
            r.require(cellHolds(brain.data.keys[k].type, cell));
            record.values.push_back(cell);
        }
        for (size_t n = 0; r.ok && n < brain.data.nodes.size(); ++n) {
            record.nodeStatus.push_back(r.u8());
            r.require(record.nodeStatus.back() <= 3);
        }
        for (size_t n = 0; r.ok && n < brain.data.nodes.size(); ++n) {
            record.memo.push_back(r.u64());
            const AiNode& node = brain.data.nodes[n];
            const bool composite = node.type == AiNodeType::Sequence || node.type == AiNodeType::Selector;
            r.require(!composite || record.nodeStatus[n] != static_cast<uint8_t>(AiStatus::Running) || record.memo.back() < node.count);
        }
        if (r.ok) read.push_back(std::move(record));
    }
    // Every brain named is run by someone, and nothing follows.
    for (const bool u : used) r.require(u);
    if (!r.ok || r.left() != 0) return false;

    Clear();
    m_tick = tick;
    m_sequence = sequence;
    for (Read& record : read) {
        Agent agent = record.agent;
        Brain& brain = m_brains[agent.brain];
        agent.slot = takeSlot(brain);
        std::copy(record.values.begin(), record.values.end(), brain.values.begin() + static_cast<std::ptrdiff_t>(agent.slot * brain.keys.size()));
        std::copy(record.nodeStatus.begin(), record.nodeStatus.end(), brain.nodeStatus.begin() + static_cast<std::ptrdiff_t>(agent.slot * brain.data.nodes.size()));
        std::copy(record.memo.begin(), record.memo.end(), brain.memo.begin() + static_cast<std::ptrdiff_t>(agent.slot * brain.data.nodes.size()));
        m_agents.push_back(agent);
    }
    return true;
}

void AiWorld::Publish(entt::registry& registry, const std::string& name, AiWorld* world) {
    auto* directory = registry.ctx().find<PublishedAi>();
    if (world == nullptr) {
        if (directory != nullptr) directory->worlds.erase(name);
        return;
    }
    if (directory == nullptr) directory = &registry.ctx().emplace<PublishedAi>();
    directory->worlds[name] = world;
}

bool AiWorld::RegisterContributor(const std::string& name) {
    // A name with no world published folds nothing, so a game can register once at start-up.
    if (!StateHash::RegisterContributor(name, [name](const entt::registry& registry, StateHash::Mixer& out) {
            if (const AiWorld* world = publishedWorld(registry, name)) {
                HashSink sink{out};
                world->walk(sink);
            }
        })) {
        return false;
    }
    RuntimeState::RegisterContributor(
        name,
        [name](const entt::registry& registry) {
            const AiWorld* world = publishedWorld(registry, name);
            return world != nullptr ? world->Encode() : std::string();
        },
        [name](entt::registry& registry, const std::string& bytes) {
            AiWorld* world = publishedWorld(registry, name);
            if (world != nullptr && !bytes.empty() && world->Decode(bytes)) return true;
            // Nothing held, or brains that are not this run's. The restored world is in place by now, so no agent of the run it replaced stays beside it.
            if (world != nullptr) world->Clear();
            return bytes.empty();
        });
    return true;
}

// ---- debugging ----------------------------------------------------------------------------------------------------------------------------------

bool AiWorld::Inspect(uint64_t id, AiAgentView& out) const {
    const Agent* agent = find(id);
    if (agent == nullptr) return false;
    const Brain& brain = m_brains[agent->brain];
    out = AiAgentView{};
    out.id = id;
    out.brain = agent->brain;
    out.brainName = brain.name;
    out.data = &brain.data;
    out.resolved = brain.resolved;
    out.period = agent->period;
    out.waiting = agent->due != 0;
    out.status = static_cast<AiStatus>(agent->status);
    out.entered = agent->entered;
    out.state = agent->state;
    out.enteredAt = agent->enteredAt;
    const size_t nodes = brain.data.nodes.size();
    for (size_t n = 0; n < nodes; ++n) out.nodes.push_back(static_cast<AiStatus>(brain.nodeStatus[agent->slot * nodes + n]));
    const size_t keys = brain.keys.size();
    out.values.assign(brain.values.begin() + static_cast<std::ptrdiff_t>(agent->slot * keys), brain.values.begin() + static_cast<std::ptrdiff_t>((agent->slot + 1) * keys));
    return true;
}

const AiBrain* AiWorld::BrainData(uint16_t index) const { return index < m_brains.size() ? &m_brains[index].data : nullptr; }

std::string_view AiWorld::BrainName(uint16_t index) const { return index < m_brains.size() ? std::string_view(m_brains[index].name) : std::string_view(); }

std::vector<std::pair<std::string, AiWorld*>> AiWorld::Published(const entt::registry& registry) {
    std::vector<std::pair<std::string, AiWorld*>> out;
    if (const auto* directory = registry.ctx().find<PublishedAi>()) out.assign(directory->worlds.begin(), directory->worlds.end());
    return out;
}

// ---- blackboards ------------------------------------------------------------------------------------------------------------------------------

AiKey AiWorld::Key(std::string_view name) const {
    const auto found = m_keys.find(name);
    return found != m_keys.end() ? found->second : kAiNoKey;
}

const AiCell* AiWorld::cell(uint16_t brain, uint32_t slot, AiKey key, AiType type) const {
    const Brain& b = m_brains[brain];
    for (size_t k = 0; k < b.keys.size(); ++k) {
        if (b.keys[k] == key) return b.data.keys[k].type == type ? &b.values[slot * b.keys.size() + k] : nullptr;
    }
    return nullptr;
}

bool AiWorld::write(uint16_t brain, uint32_t slot, AiKey key, AiType type, const AiCell& value) {
    const AiCell* found = cell(brain, slot, key, type);
    if (found == nullptr) return false;
    *const_cast<AiCell*>(found) = value;
    return true;
}

const AiCell* AiWorld::agentCell(uint64_t id, AiKey key, AiType type) const {
    const Agent* agent = find(id);
    return agent != nullptr ? cell(agent->brain, agent->slot, key, type) : nullptr;
}

bool AiWorld::writeAgent(uint64_t id, AiKey key, AiType type, const AiCell& value) {
    const Agent* agent = find(id);
    return agent != nullptr && write(agent->brain, agent->slot, key, type, value);
}

int32_t AiWorld::GetInt(uint64_t id, AiKey key, int32_t fallback) const {
    const AiCell* c = agentCell(id, key, AiType::Int);
    return c != nullptr ? asInt(*c) : fallback;
}
float AiWorld::GetFloat(uint64_t id, AiKey key, float fallback) const {
    const AiCell* c = agentCell(id, key, AiType::Float);
    return c != nullptr ? asFloat(*c) : fallback;
}
uint64_t AiWorld::GetId(uint64_t id, AiKey key, uint64_t fallback) const {
    const AiCell* c = agentCell(id, key, AiType::Id);
    return c != nullptr ? asId(*c) : fallback;
}
glm::vec3 AiWorld::GetVec3(uint64_t id, AiKey key, const glm::vec3& fallback) const {
    const AiCell* c = agentCell(id, key, AiType::Vec3);
    return c != nullptr ? asVec3(*c) : fallback;
}
bool AiWorld::SetInt(uint64_t id, AiKey key, int32_t value) { return writeAgent(id, key, AiType::Int, cellOf(value)); }
bool AiWorld::SetFloat(uint64_t id, AiKey key, float value) { return std::isfinite(value) && writeAgent(id, key, AiType::Float, cellOf(value)); }
bool AiWorld::SetId(uint64_t id, AiKey key, uint64_t value) { return value <= EntityIds::kMax && writeAgent(id, key, AiType::Id, cellOf(value)); }
bool AiWorld::SetVec3(uint64_t id, AiKey key, const glm::vec3& value) { return finite(value) && writeAgent(id, key, AiType::Vec3, cellOf(value)); }

} // namespace Supersonic
