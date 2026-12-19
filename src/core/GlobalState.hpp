#pragma once

#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>

namespace Supersonic {

// THE GLOBALS (S19): named numbers and named strings that outlive a level.
//
// WHAT IT IS FOR. A level change replaces the world, and a game has things that are not in any entity and are not
// the next level's to start again: the score, the number of lives, which door the player came through, the name of
// the save slot. Without this a game keeps them in a static of its own, which the hash cannot see (a replay that
// reads one diverges where it was set differently), which Stop does not put back, and which no save can write. With
// it they are state the engine owns:
//
//   - in the registry's context, so a headless run and a windowed one carry the same thing;
//   - kept, untouched, by every scene load (Replace, Switch, New): that is the whole point of it;
//   - in the STATE HASH while there is any (core/StateHash.cpp), so a replay that reads a global the recording did not
//     set, or set differently, diverges at the next checkpoint and not silently;
//   - in the editor's SNAPSHOTS (SceneSerializer::SerializeSnapshot) as a "Globals" block, so Stop puts back what Play
//     found, and an undo step restores what it found. A snapshot that has none CLEARS the store, which is how Stop
//     forgets what the play session set.
//
// WHAT IT IS NOT. Not in a scene FILE: a level is not the place a score lives, and a file that carried one would make
// "load level 2" mean "load level 2 with somebody's score". The scene writer (SerializeToString, Serialize) never
// writes the block; the snapshot writer writes it only when the store is not empty. Not a replacement for a component
// (a value that belongs to one entity belongs on it), and not a place for what a presentation reads and a tick does
// not (those are not state).
//
// THE RULES, which a script's ABI call and a layer's code meet alike:
//   - a number is a finite float (a NaN or an infinity is REFUSED: Json::Parse refuses one, so one in a snapshot would
//     make every later undo step and Stop unreadable), and a name is 1 to kMaxNameBytes bytes with no control
//     character (it is written as a JSON key);
//   - a string is up to kMaxStringBytes bytes, any bytes at all (it is escaped when written);
//   - at most kMaxEntries numbers and kMaxEntries strings: a game that wants more has a component to put them on, and a
//     bound is what makes "the snapshot grows without limit" a thing that cannot happen. Replacing the value of a name
//     that exists never counts against it;
//   - a refusal changes nothing and says why (SetResult), and the ABI block logs it once, at the call.
//
// THE ORDER. Names are kept sorted, so the snapshot's text is the same for the same store (EditHistory compares texts),
// and the hash folds each entry mixed on its own and ADDED, so no order a container could have is state.
//
// WHERE IT LIVES AND WHEN IT STARTS. In the registry's context, made by Of() on the first Set and never at start-up: a
// registry whose game never sets a global carries nothing, writes no block and hashes as it always did.
class GlobalState {
public:
    static constexpr size_t kMaxNameBytes = 64;
    static constexpr size_t kMaxStringBytes = 1024;
    static constexpr size_t kMaxEntries = 256;

    enum class SetResult {
        Ok,
        BadName,    // empty, longer than kMaxNameBytes, or holding a control character
        NotFinite,  // a NaN or an infinity (numbers only)
        TooLong,    // a string longer than kMaxStringBytes
        Full,       // a NEW name, and kMaxEntries of that kind are already held
    };

    // The words for a refusal, for a log line.
    static const char* Describe(SetResult result);

    // The store of this registry, made on the first call.
    static GlobalState& Of(entt::registry& registry);
    // The store of this registry, or null for a registry that has never had one (a read that must not make one).
    static const GlobalState* Find(const entt::registry& registry);
    static GlobalState* Find(entt::registry& registry);

    // Numbers.
    bool HasFloat(std::string_view name) const;
    float GetFloat(std::string_view name, float fallback = 0.0f) const;
    SetResult SetFloat(std::string_view name, float value);

    // Strings.
    bool HasString(std::string_view name) const;
    const std::string& GetString(std::string_view name) const;   // an empty string for a name that is not there
    SetResult SetString(std::string_view name, std::string_view value);

    size_t FloatCount() const { return m_floats.size(); }
    size_t StringCount() const { return m_strings.size(); }
    bool Empty() const { return m_floats.empty() && m_strings.empty(); }

    // Drops everything. The store stays (a registry that had one still has one) and says Empty().
    void Clear();

    // The entries in name order, for the snapshot writer, a panel and a test.
    const std::map<std::string, float, std::less<>>& Floats() const { return m_floats; }
    const std::map<std::string, std::string, std::less<>>& Strings() const { return m_strings; }

    // Folds every entry into the hash, each mixed on its own and ADDED so the order is not state (the argument the entity
    // walk and the random service make). IF A KIND OF VALUE IS ADDED, THIS MUST FOLD IT: a value that is read by a tick and
    // is not folded is a replay that diverges after the fact. Called by StateHash::Compute only while !Empty().
    void FoldInto(StateHash::Mixer& out) const;

    // The names a snapshot or a hand-edited block may carry are checked by the same rules as a call: ValidName is the one
    // test, shared with the snapshot reader.
    static bool ValidName(std::string_view name);

private:
    std::map<std::string, float, std::less<>> m_floats;
    std::map<std::string, std::string, std::less<>> m_strings;
};

} // namespace Supersonic
