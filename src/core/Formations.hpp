#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/EntityIds.hpp"
#include "core/NavAgentSystem.hpp"

// FORMATIONS (card HS7): a group of units keeps places in a shape that turns with the way the group goes. A value the game owns (FormationStore);
// it moves a virtual leader and tells each member's movement agent (core/NavAgentSystem.hpp) where its place is. It owns no unit and adds no
// component: a game calls Update from its layer's OnFixedUpdate (the `layers` step of the tick), BEFORE NavAgentSystem::Update, with the same
// NavAgentWorld.
//
// DETERMINISTIC: + - * / sqrt and core/DetMath, groups in the order of their ids, members in the order of their stable ids, every sort a total order.
namespace Supersonic {

// ---- the shapes --------------------------------------------------------------------------------------------------------------------------

enum class FormationShape : uint8_t { Line = 0, Column, Wedge, Box, Circle, Custom };

struct FormationTemplate {
    FormationShape shape{FormationShape::Line};
    float spacing{1.5f};                 // metres between neighbours (not read by Custom)
    uint32_t columns{0};                 // Line, Column and Box: units across a rank; 0 is all of them, one and the smallest square that holds them
    std::vector<glm::vec2> offsets{};    // Custom: (right, forward) of the leader, in the order of the slots
};

// One place in a shape: right of and ahead of the leader, and which row from the front it is in (large groups are filled a row at a time).
struct FormationSlot {
    glm::vec2 offset{0.0f};
    uint32_t rank{0};
};

// The `count` slots of a shape, in template order (front first, left to right; a circle clockwise from the front; Custom as written). The engine's
// shapes are centred on their mean, so the leader is the middle of the group; a Custom one is not. Empty for a count of 0, a spacing that is not a
// positive finite number, or a Custom template with fewer offsets than `count` or one that is not finite.
std::vector<FormationSlot> FormationSlots(const FormationTemplate& shape, uint32_t count);

// Where a slot is in the plane: `heading` (a unit vector) is the way the leader faces, and `offset.x` is to its right as a viewer above sees it
// (from +Y on XZ, from +Z on XY).
glm::vec2 FormationSlotPosition(NavBounds::Plane plane, const glm::vec2& leader, const glm::vec2& heading, const glm::vec2& offset);

// ---- the groups ----------------------------------------------------------------------------------------------------------------------------

// Holding: no goal, members take their slots. Moving: going to one. Arrived: the leader is there and every member has arrived or given up (a new shape or a lost member makes it Moving until they have again).
// Stuck: the leader cannot reach the goal. Broken: the formation steers no one until Reform or a new Move.
enum class FormationStatus : uint8_t { Holding, Moving, Arrived, Stuck, Broken };

// The store's tuning. Not state: a checkpoint and the hash do not carry it, so it must be what it was when the run was recorded.
struct FormationSettings {
    uint32_t smallGroup{24};            // up to this many units take the nearest slot; more are paired in projection order
    float reassignAngle{0.78539816f};   // radians the heading turns before slots are given out again
    float speedFraction{0.85f};         // of the slowest member's top speed the leader goes at
    float turnRate{2.5f};               // radians a second the leader's heading turns; 0 is at once
    float repathCells{2.0f};            // a member walking round something searches again when the point it is aimed at is this far from its path's end
};

struct FormationMember {
    EntityIds::Id unit{EntityIds::kNone};
    uint32_t slot{0};
    // What the member was last handed, so that a unit somebody else ordered is seen and let go.
    bool issued{false};
    NavAgentComponent::Goal issuedGoal{NavAgentComponent::Goal::None};
    glm::vec3 issuedTarget{0.0f};
    // The entity last seen under the id, and the scene generation it was seen in. In no hash and no checkpoint: see Update.
    entt::entity held{entt::null};
    uint64_t heldIn{0};
};

struct Formation {
    uint32_t id{0};
    FormationTemplate shape{};
    std::vector<FormationMember> members{};   // ascending unit id
    glm::vec2 leader{0.0f};                   // in the plane
    glm::vec2 heading{0.0f, 1.0f};            // a unit vector: the way the shape faces
    glm::vec2 assignedHeading{0.0f, 1.0f};    // the heading when the slots were last given out
    FormationStatus status{FormationStatus::Holding};
    glm::vec3 goal{0.0f};
    bool hasGoal{false};
    bool placed{false};                       // the leader has a place (from the members' middle at the first Update after it was needed)
    bool reassign{true};                      // the slots are to be given out at the next Update
    bool snapHeading{false};                  // a new goal: the next way found turns the heading at once
    bool leaderThere{false};                  // the leader is at its goal
    std::vector<glm::vec3> route{};           // the leader's path, when the world has no flow fields
    uint32_t cursor{0};
};

// THE GROUPS A GAME HAS MADE. A unit is a stable id (core/EntityIds.hpp) and is in one group at most; a member whose entity is gone, switched off or
// without a NavAgentComponent leaves at the next Update, and so does one that another caller has ordered or stopped (the formation does not fight the
// game). An empty group is forgotten. A game that replaces its scene calls Clear.
class FormationStore {
public:
    static constexpr size_t kMaxMembers = 1024;
    static constexpr size_t kMaxGroups = 4096;

    FormationStore() = default;
    explicit FormationStore(const FormationSettings& settings) : m_settings(settings) {}
    FormationSettings& Settings() { return m_settings; }
    const FormationSettings& Settings() const { return m_settings; }

    // A new group of the units (those without a NavAgentComponent and a transform are left out), which leave any group they were in. 0, and nothing
    // changed, when there is no unit, too many, or the shape has no slots for them. Gives the units stable ids where they have none.
    uint32_t Form(entt::registry& registry, std::span<const entt::entity> units, const FormationTemplate& shape);

    // False for a group that is not. Move goes to a point, turning the shape to the way there, and takes a broken group back; Stop holds where the
    // leader is; SetShape keeps the members (false if it has no slots for them); Break stops steering the members, who keep what they were told;
    // Reform takes them back with the leader in their middle; Disband forgets the group.
    bool Move(uint32_t group, const glm::vec3& goal);
    bool Stop(uint32_t group);
    bool SetShape(uint32_t group, const FormationTemplate& shape);
    bool Break(uint32_t group);
    bool Reform(uint32_t group);
    bool Disband(uint32_t group);
    // The unit out of whatever group it is in. False for one in none.
    bool Release(EntityIds::Id unit);

    // One tick of every group, in id order: lead, give out slots, and tell each member where to go. Call it from a layer's OnFixedUpdate before
    // NavAgentSystem::Update, with the same world. Does nothing for a dt that is not a positive finite number.
    void Update(entt::registry& registry, const NavAgentWorld& world, float dt);

    const Formation* Find(uint32_t group) const;
    uint32_t GroupOf(EntityIds::Id unit) const;   // 0 for none
    std::vector<uint32_t> Groups() const;         // ascending
    size_t Size() const { return m_groups.size(); }
    void Clear();                                 // every group; ids are not reused

    // The groups as bytes (little-endian, the floats as their bits), and the read of them back: what a restored checkpoint and the state hash carry.
    // False, and the store unchanged, for bytes that are not the groups of a store of this version.
    std::string Encode() const;
    bool Decode(std::string_view bytes);

    // The store under `name` in this registry (null withdraws it), for the contributors below to find.
    static void Publish(entt::registry& registry, const std::string& name, FormationStore* store);
    // The state hash (StateHash) and runtime checkpoints (RuntimeState) under one name. False when the name is taken. A gameplay save and a scene do not
    // carry formations.
    static bool RegisterContributor(const std::string& name);

private:
    Formation* find(uint32_t group);
    void leave(EntityIds::Id unit);

    FormationSettings m_settings{};
    std::map<uint32_t, Formation> m_groups;
    uint32_t m_next{1};
};

} // namespace Supersonic
