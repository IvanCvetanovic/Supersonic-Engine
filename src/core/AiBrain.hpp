#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// UNIT AI, THE DATA HALF (card HS8): what a brain is and how it is read. A brain is a JSON asset (`.aibrain`) that is either a behaviour tree or a state
// machine, with a typed blackboard and a think period in ticks. It holds no agent's state: core/AiWorld.hpp runs it.
//
//     { "Version": 1, "Period": 4,
//       "Blackboard": [ { "Key": "enemy", "Type": "Id" }, { "Key": "shots", "Type": "Int", "Default": 3 } ],
//       "Tree": { "Type": "Selector", "Reactive": true, "Children": [
//           { "Type": "Sequence", "Reactive": true, "Children": [ { "Type": "Condition", "Leaf": "sees_enemy", "Args": [8], "Keys": ["enemy"] },
//                                                                 { "Type": "Action", "Leaf": "attack", "Keys": ["enemy"] } ] },
//           { "Type": "Action", "Leaf": "patrol" } ] } }
//
// A Sequence or Selector goes back to the child that was running; a "Reactive" one starts from its first child every think and abandons the running child
// when another takes over, so a guard is asked again while its action runs only when the sequence that holds them is reactive too.
//
// or, in place of "Tree", "Initial" and "States": [ { "Name": "Idle", "Enter": ..., "Update": ..., "Exit": ...,
// "Transitions": [ { "To": "Chase", "When": [ { "Leaf": "sees_enemy", "Args": [8] } ], "AfterTicks": 30 } ] } ].
//
// A LEAF is what a node or a state does: a plain function the game registered by name in an AiLeafRegistry. The file says the name; core/AiWorld.hpp
// finds the function. An error in the file names the line it is on.
namespace Supersonic {

class AiContext;   // core/AiWorld.hpp: what a leaf is handed

// ---- the leaves --------------------------------------------------------------------------------------------------------------------------

// What a node or a state's update last answered. Idle is a node that has not run; a leaf that answers it has failed.
enum class AiStatus : uint8_t { Idle = 0, Running = 1, Success = 2, Failure = 3 };

using AiActionFn = AiStatus (*)(AiContext&);      // an Action node, and a state's Enter, Update and Exit (Enter's and Exit's answers are ignored)
using AiConditionFn = bool (*)(AiContext&);       // a Condition node, and a transition's When

// The game's leaves, by name. An action and a condition may share a name. It must outlive every AiWorld made with it, and must not change while one is
// updating. Every change moves Version, and a world finds its brains' functions again at its next Update (a plugin reload's re-registration).
class AiLeafRegistry {
public:
    // False for an empty or taken name, or a null function.
    bool RegisterAction(std::string name, AiActionFn function);
    bool RegisterCondition(std::string name, AiConditionFn function);
    // Both kinds of the name. False when there was neither.
    bool Remove(std::string_view name);
    void Clear();

    AiActionFn FindAction(std::string_view name) const;          // null when there is none
    AiConditionFn FindCondition(std::string_view name) const;

    uint64_t Version() const { return m_version; }

private:
    std::map<std::string, AiActionFn, std::less<>> m_actions;
    std::map<std::string, AiConditionFn, std::less<>> m_conditions;
    uint64_t m_version{1};
};

// ---- the blackboard -----------------------------------------------------------------------------------------------------------------------

enum class AiType : uint8_t { Int = 0, Float = 1, Id = 2, Vec3 = 3 };

// A value as it is stored: 12 bytes. Int in [0]; Float's bits in [0]; an Id's low half in [0] and high in [1]; a Vec3's bits in all three.
using AiCell = std::array<uint32_t, 3>;

// An interned blackboard key name.
using AiKey = uint16_t;
inline constexpr AiKey kAiNoKey = 0xFFFF;

struct AiKeyDecl {
    std::string name;
    AiType type{AiType::Int};
    AiCell initial{};
};

// ---- the compiled brain ------------------------------------------------------------------------------------------------------------------------

inline constexpr size_t kMaxBrainKeys = 64;
inline constexpr size_t kMaxBrainNodes = 256;
inline constexpr size_t kMaxBrainDepth = 16;
inline constexpr size_t kMaxBrainChildren = 64;
inline constexpr size_t kMaxBrainStates = 64;
inline constexpr size_t kMaxStateTransitions = 32;
inline constexpr size_t kMaxTransitionConditions = 8;
inline constexpr size_t kMaxLeafArgs = 8;
inline constexpr size_t kMaxBrainName = 64;               // bytes, of a key, a state or a leaf
inline constexpr uint32_t kMaxBrainPeriod = 100000;
inline constexpr uint32_t kMaxBrainTicks = 1000000000;    // Wait, Cooldown and AfterTicks
inline constexpr uint32_t kMaxRepeaterTimes = 1000000;

enum class AiNodeType : uint8_t { Sequence = 0, Selector, Parallel, Inverter, Repeater, Cooldown, Wait, Condition, Action };

// One leaf as a node or a state uses it: its name, its numbers and the blackboard keys it was told.
struct AiLeafRef {
    std::string name;
    bool condition{false};
    std::vector<double> args;
    std::vector<uint16_t> keys;   // indices into AiBrain::keys
    int line{0};
};

struct AiNode {
    AiNodeType type{AiNodeType::Sequence};
    bool reactive{false};                 // Sequence and Selector
    uint16_t first{0};                    // the first of its children, which are one after another
    uint16_t count{0};                    // of children
    uint32_t param{0};                    // Parallel's need, Repeater's times, Cooldown's and Wait's ticks
    int32_t leaf{-1};                     // into AiBrain::leaves, for a Condition or an Action
};

struct AiCondition {
    int32_t leaf{-1};
    bool negate{false};
};

struct AiTransition {
    uint16_t to{0};
    uint32_t afterTicks{0};
    std::vector<AiCondition> when;
};

struct AiState {
    std::string name;
    int32_t enter{-1};                    // leaves, or -1
    int32_t update{-1};
    int32_t exit{-1};
    std::vector<AiTransition> transitions;
};

struct AiBrain {
    uint32_t period{1};
    std::vector<AiKeyDecl> keys;
    std::vector<AiNode> nodes;            // empty for a state machine; node 0 is the root, and children come after their parent
    std::vector<AiState> states;          // empty for a tree
    uint16_t initial{0};
    std::vector<AiLeafRef> leaves;

    bool IsTree() const { return !nodes.empty(); }

    // A number that changes with anything a run of the brain depends on (not with spaces or with the order of an object's properties). A checkpoint
    // carries it, so that a brain that changed is refused rather than read into the wrong nodes.
    uint64_t Fingerprint() const;
};

// Reads a brain. False, with `error` "name:line: message", and `out` untouched.
bool ParseAiBrain(std::string_view name, std::string_view text, AiBrain& out, std::string& error);

} // namespace Supersonic
