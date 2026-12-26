#pragma once

#include "core/AiBrain.hpp"
#include "core/AiTrace.hpp"
#include "core/Commands.hpp"
#include "core/EntityIds.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// UNIT AI, THE RUNNING HALF (card HS8): the agents, their blackboards and what their brains (core/AiBrain.hpp) have got to, and who thinks on which tick.
//
// STATE. The tick, the count of commands issued, and each agent's brain, period, due tick, state machine and node runtime, and blackboard, all of which
// Encode writes and RegisterContributor hashes. The brains, the settings and the leaf registry are not state: the game loads them the same way every run.
//
// AN AiWorld IS A VALUE THE GAME OWNS, like a FormationStore: there is no component. A game loads brains, Adds its units and calls Update once a tick from
// OnFixedUpdate (the `layers` step, ARCHITECTURE.md 8f), then hands the commands the leaves issued to OrderSystem::Update with the tick's other commands.
// An agent is named by its stable id (core/EntityIds.hpp). Time is the world's own count of Update calls.
namespace Supersonic {

class AiWorld;
class RandomStream;
class SpatialGrid;
class SpatialIndex;

struct AiSettings {
    // The most agents that think in one tick; 0 is no limit. The rest wait, and are taken first in the order they came due.
    uint32_t maxThinksPerTick{0};
    // The name of each agent's own random stream (core/RandomService.hpp), salted by the agent; made only when a leaf draws.
    std::string randomStream{"ai"};
};

// What the game hands one Update: the index its leaves ask about who is near, rebuilt by the game this tick, and where their commands go.
struct AiInputs {
    const SpatialIndex* spatial{nullptr};
    std::vector<Command>* commands{nullptr};   // appended to; hand them to OrderSystem::Update with the tick's other commands
};

// One agent as it stands, for a debugger (core/AiDebug.hpp): a copy, except `data` and `brainName`, which hold until the next LoadBrain.
struct AiAgentView {
    uint64_t id{0};
    uint16_t brain{0};
    std::string_view brainName;
    const AiBrain* data{nullptr};
    bool resolved{true};        // false: the brain names a leaf the registry has not, and its agents are not run
    uint32_t period{1};
    bool waiting{false};        // due and held back by the cap
    AiStatus status{AiStatus::Idle};
    bool entered{false};        // a state machine has entered its initial state
    uint16_t state{0};
    uint64_t enteredAt{0};
    std::vector<AiStatus> nodes;   // a tree's, by node
    std::vector<AiCell> values;    // the blackboard, by the brain's key (AiBrain::keys)
};

struct AiReport {
    uint32_t thought{0};      // agents that thought this tick
    uint32_t waiting{0};      // due and held back by the cap
    uint32_t removed{0};      // agents whose entity was gone
    uint32_t unresolved{0};   // agents not run because their brain names a leaf the registry has not
};

// What a leaf is handed: the agent it acts for and nothing else of the world. It is valid for the call only.
class AiContext {
public:
    AiContext(const AiContext&) = delete;
    AiContext& operator=(const AiContext&) = delete;

    uint64_t Self() const { return m_self; }          // the agent's stable id
    uint64_t Tick() const { return m_tick; }          // the world's Update count, from 0
    // Whether this is the first call of the activation: an action not Running since it last finished (or was aborted), a state's Enter and first Update.
    bool Entering() const { return m_entering; }
    uint64_t StateTicks() const { return m_stateTicks; }   // ticks since the state was entered; 0 in a tree

    // What the brain file gave this node or state.
    size_t ArgCount() const;
    double Arg(size_t index, double fallback = 0.0) const;
    size_t KeyCount() const;
    AiKey KeyArg(size_t index) const;                 // kAiNoKey past the end
    AiKey Key(std::string_view name) const;           // kAiNoKey for a name no brain declares

    // The agent's blackboard. A key its brain does not declare, or of another type, reads the fallback and refuses the write.
    int32_t Int(AiKey key, int32_t fallback = 0) const;
    float Float(AiKey key, float fallback = 0.0f) const;
    uint64_t Id(AiKey key, uint64_t fallback = 0) const;
    glm::vec3 Vec3(AiKey key, const glm::vec3& fallback = glm::vec3(0.0f)) const;
    bool SetInt(AiKey key, int32_t value);
    bool SetFloat(AiKey key, float value);            // refused when not finite
    bool SetId(AiKey key, uint64_t value);            // refused past EntityIds::kMax
    bool SetVec3(AiKey key, const glm::vec3& value);  // refused when not finite

    glm::vec3 Position() const;                       // this agent's world position now; zero with no transform
    bool PositionOf(uint64_t id, glm::vec3& out) const;

    // Who is near, from the index the game handed Update (null and nothing without one). Planar, as the index is; only entities with a stable id answer.
    const SpatialGrid* Grid() const;
    size_t Nearby(float radius, std::vector<uint64_t>& out, uint32_t layerMask = 0xFFFFFFFFu) const;   // appends ids, ascending, not this one
    uint64_t Nearest(float radius, uint32_t layerMask = 0xFFFFFFFFu) const;                            // the lower id on a tie; 0 for none

    // This agent's own stream, made from the world's root seed on the first draw. Draw and let it go: another stream made after it moves it.
    RandomStream& Random();

    // A command for this agent alone, from its OwnerComponent's player (0 without one), in the vector the game handed Update. False with none,
    // type 0, a point that is not finite or a target past EntityIds::kMax. The sequence is the world's count of the commands its leaves issued.
    bool Issue(uint8_t type, const glm::vec3& point, uint64_t target = 0, uint8_t flags = 0);
    bool Issue(CommandType type, const glm::vec3& point, uint64_t target = 0, uint8_t flags = 0) {
        return Issue(static_cast<uint8_t>(type), point, target, flags);
    }

private:
    friend class AiWorld;
    AiContext() = default;

    AiWorld* m_world{nullptr};
    uint64_t m_self{0};
    uint64_t m_tick{0};
    uint16_t m_brain{0};
    uint32_t m_slot{0};
    entt::registry* m_registry{nullptr};
    entt::entity m_entity{};
    const AiInputs* m_inputs{nullptr};
    const AiLeafRef* m_leaf{nullptr};
    AiTraceThink* m_record{nullptr};   // set when the agent's history is kept
    bool m_entering{false};
    uint64_t m_stateTicks{0};
};

class AiWorld {
public:
    // `leaves` must outlive the world.
    explicit AiWorld(const AiLeafRegistry& leaves, AiSettings settings = {});

    // ---- brains --------------------------------------------------------------------------------------------------------------------------

    // Reads `text` as the brain `name`. False, with `error` "name:line: message" and nothing changed, for a bad file or a leaf the registry has not.
    bool LoadBrain(const std::string& name, std::string_view text, std::string& error);
    bool HasBrain(std::string_view name) const;

    // ---- agents --------------------------------------------------------------------------------------------------------------------------

    // The entity, as an agent of `brain`: it gets a stable id if it has none. `period` 0 is the brain's, and follows the brain's when it is loaded again. An entity that
    // already is an agent starts again. False for a dead entity, an unknown brain, or while updating.
    bool Add(entt::registry& registry, entt::entity entity, std::string_view brain, uint32_t period = 0);
    bool Remove(uint64_t id);
    bool Has(uint64_t id) const { return find(id) != nullptr; }
    size_t Size() const { return m_agents.size(); }
    std::vector<uint64_t> Agents() const;             // ascending

    // One tick: every agent due, or waiting, thinks, up to the cap, in ascending id order.
    AiReport Update(entt::registry& registry, const AiInputs& inputs = {});
    uint64_t Tick() const { return m_tick; }

    // What the agent's brain last answered: the root's status, or the state's Update (Running for a state with none).
    AiStatus Status(uint64_t id) const;
    AiStatus NodeStatus(uint64_t id, size_t node) const;          // Idle for a state machine or past the end
    std::string_view StateName(uint64_t id) const;                // "" for a tree, or before the first think

    // ---- debugging (card HS9) ----------------------------------------------------------------------------------------------------------------

    // The history of the watched agents. Debug only: the world fills it at a think and nothing reads it back; it is in no checkpoint and no hash.
    // Clear and a successful Decode empty the histories and keep the watches; loading a brain again empties its agents' histories, and adding an agent again its own.
    AiTrace& Trace() { return m_trace; }
    const AiTrace& Trace() const { return m_trace; }

    bool Inspect(uint64_t id, AiAgentView& out) const;              // false for no such agent
    const AiBrain* BrainData(uint16_t index) const;                 // null past the end
    std::string_view BrainName(uint16_t index) const;               // "" past the end

    // Every world published in the registry (Publish), by name.
    static std::vector<std::pair<std::string, AiWorld*>> Published(const entt::registry& registry);

    // ---- blackboards ----------------------------------------------------------------------------------------------------------------------

    AiKey Key(std::string_view name) const;
    int32_t GetInt(uint64_t id, AiKey key, int32_t fallback = 0) const;
    float GetFloat(uint64_t id, AiKey key, float fallback = 0.0f) const;
    uint64_t GetId(uint64_t id, AiKey key, uint64_t fallback = 0) const;
    glm::vec3 GetVec3(uint64_t id, AiKey key, const glm::vec3& fallback = glm::vec3(0.0f)) const;
    bool SetInt(uint64_t id, AiKey key, int32_t value);
    bool SetFloat(uint64_t id, AiKey key, float value);
    bool SetId(uint64_t id, AiKey key, uint64_t value);
    bool SetVec3(uint64_t id, AiKey key, const glm::vec3& value);

    // Every agent gone and the tick and the commands' count back to 0. The brains, the settings and the leaf registry stay: a game calls it when it replaces its scene.
    void Clear();

    const AiSettings& Settings() const { return m_settings; }

    // ---- the state (the file's header says what is in it) --------------------------------------------------------------------------------

    // The tick, the commands' count and every agent: its brain's name and fingerprint, period, when it came due, what it has got to and its
    // blackboard. Canonical: the same state gives the same bytes, whatever order the brains were loaded or the agents added.
    std::string Encode() const;
    // Replaces the agents. False, and nothing changed, for anything Encode does not write, or a brain that is not loaded here as it was
    // (another fingerprint), or while updating.
    bool Decode(const std::string& bytes);

    // Where RegisterContributor's hash and runtime checkpoints find the world: null takes it away.
    static void Publish(entt::registry& registry, const std::string& name, AiWorld* world);
    // Registers the state hash and runtime checkpoint contributor `name`, which fold and keep the world published under it. False for a
    // name already registered. A game that replaces its scene calls Clear.
    // A Runtime checkpoint is read in the first tick after its restore, so SaveGame::Restore accepts one whose brains are not this run's (Decode): the
    // world is then left with no agents and the failure is logged.
    static bool RegisterContributor(const std::string& name);

private:
    friend class AiContext;

    struct Brain {
        std::string name;
        AiBrain data;
        uint64_t fingerprint{0};
        std::vector<AiKey> keys;                 // each declared key's interned name
        std::vector<AiActionFn> actions;         // by leaf index; null for a condition
        std::vector<AiConditionFn> conditions;   // by leaf index; null for an action
        bool resolved{false};
        // One slot an agent: the blackboard values (keys.size() a slot), and for a tree each node's status and memo (nodes.size() a slot). A
        // memo is the running child (Sequence, Selector), the children done (Repeater), or the tick it is over at (Wait) or ready at (Cooldown).
        std::vector<AiCell> values;
        std::vector<uint8_t> nodeStatus;
        std::vector<uint64_t> memo;
        std::vector<uint32_t> freeSlots;
        uint32_t slots{0};
    };

    struct Agent {
        uint64_t id{0};
        uint16_t brain{0};
        uint32_t slot{0};
        uint32_t period{1};
        bool ownPeriod{false};  // added with a period of its own; else it is the brain's, and follows it when it is loaded again
        uint64_t due{0};        // 0: not waiting; else the tick it came due, plus 1
        uint64_t enteredAt{0};  // a state machine: the tick its state was entered
        uint16_t state{0};
        bool entered{false};    // a state machine has entered its initial state
        uint8_t status{0};      // AiStatus
        // The entity last seen under the id, and the scene generation it was seen in. In no hash and no checkpoint: see Update.
        entt::entity held{entt::null};
        uint64_t heldIn{0};
    };

    Agent* find(uint64_t id);
    const Agent* find(uint64_t id) const;
    int brainIndex(std::string_view name) const;
    // Finds the functions of every leaf; false, naming the first that is not there, leaves the brain unrun.
    bool resolve(Brain& brain, std::string* missing, int* line) const;
    void resolveIfMoved();
    void replaceBrain(size_t index, Brain brain);
    uint32_t takeSlot(Brain& brain);             // with the defaults in it
    void releaseSlot(Brain& brain, uint32_t slot);
    void start(Agent& agent);                    // the runtime of an agent that has not thought
    void think(Agent& agent, entt::registry& registry, const AiInputs& inputs);
    void stepStates(Agent& agent, AiContext& context);
    AiStatus tickNode(const Brain& brain, uint8_t* status, uint64_t* memo, AiContext& context, size_t node);
    static void resetSubtree(const AiBrain& brain, uint8_t* status, size_t node);
    static AiStatus callAction(const Brain& brain, AiContext& context, int32_t leaf, bool entering);
    static bool callCondition(const Brain& brain, AiContext& context, int32_t leaf);

    // Null for a key the brain does not declare or of another type.
    const AiCell* cell(uint16_t brain, uint32_t slot, AiKey key, AiType type) const;
    bool write(uint16_t brain, uint32_t slot, AiKey key, AiType type, const AiCell& value);
    const AiCell* agentCell(uint64_t id, AiKey key, AiType type) const;
    bool writeAgent(uint64_t id, AiKey key, AiType type, const AiCell& value);

    // Every part of the state, named, in the order Encode writes it: the bytes and the hash read the same walk.
    template <typename Sink>
    void walk(Sink& sink) const;
    std::vector<uint16_t> brainsInUse() const;   // by name

    const AiLeafRegistry& m_leaves;
    AiSettings m_settings;
    uint64_t m_resolvedVersion{0};
    std::vector<Brain> m_brains;             // in the order loaded
    std::vector<std::string> m_keyNames;     // interned, by AiKey
    std::map<std::string, AiKey, std::less<>> m_keys;
    std::vector<Agent> m_agents;             // ascending id
    std::vector<size_t> m_scratch;           // Update's, kept for its capacity
    AiTrace m_trace;                         // debug only: never state
    AiTraceThink m_recording;                // the think being recorded, and the agent's values before it
    std::vector<AiCell> m_before;
    uint64_t m_tick{0};
    uint32_t m_sequence{0};                   // the next command's
    bool m_updating{false};
};

} // namespace Supersonic
