#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <entt/entt.hpp>

#include "core/ContactTracker.hpp"
#include "core/Json.hpp"

// THE CHECKPOINT BLOCK OF A SAVE SLOT (card S20R, core/SaveGame.hpp). A slot is the scene, and a scene is what a level is authored as, not what a running one holds: a sleeping body,
// a script's counter, the clock, the random streams, the order the pools are walked in and what the contact tracker remembers are all missing from it. `SnapshotMode::Runtime` adds a
// block that carries them, so that a restored run continues BIT FOR BIT: the same hash at every tick as the run that was saved, given the same build, tick step and per-tick input.
//
// The default, `Gameplay`, writes and restores what it always did and never looks at the block.
//
// WHAT A GAME OWES. State the engine cannot see (a layer's counters, a system's own storage) is carried by a CONTRIBUTOR, registered under the same name as its StateHash
// contributor: Write refuses a hash contributor that has no partner, because the hash of the restored run would say the save was wrong. A game's own component storage whose order
// the simulation reads is registered with RegisterStorage (its VALUES travel through the codec, ComponentCodec::RegisterComponent, or through a contributor). A layer's
// OnSceneChanged runs after a restore as after any load (SceneLoadInfo::isRestore is true there) and must not spawn, or draw a random number, on that one. A
// contributor's LOAD runs in the first tick after the restore, after that OnSceneChanged: between the restoring frame and that tick a hash does not hold the game's state, and a
// Write is refused.
//
// NOT CARRIED, on purpose: input latches (a press in the save frame), presentation state (particles, voices, poses, UI focus), the pacing dial (scale, pause, hit-stop: they are
// not in the state hash; a world hold is) and anything a game keeps outside the registry and its contributors.
namespace Supersonic {

namespace RuntimeState {

inline constexpr int kRuntimeVersion = 1;

// ---- what a game adds ----------------------------------------------------------------------------------------------------------------

// The contributor's state as bytes of its own choosing (they travel as hex), and the read of them back. `load` must be safe to run over whatever state the object is in (it replaces,
// it does not add), and answers false for bytes it cannot read. Both are called with the registry between ticks.
using SaveContributor = std::function<std::string(const entt::registry& registry)>;
using LoadContributor = std::function<bool(entt::registry& registry, const std::string& bytes)>;

// A second registration of a name replaces the first. Global, like StateHash's contributors, and cleared by ClearContributors.
void RegisterContributor(std::string name, SaveContributor save, LoadContributor load);
void ClearContributors();

// A game's own component storage, by the portable name it has in a block. A second registration of a type replaces its name.
void RegisterStorage(std::string name, entt::id_type type);
template <typename T>
void RegisterStorage(std::string name) {
    RegisterStorage(std::move(name), entt::type_hash<T>::value());
}
void ClearStorages();

// ---- what the engine's component types are to a block ------------------------------------------------------------------------------------

enum class Carry : std::uint8_t {
    Scene,          // written by the scene codec (its running state, if it has any, is in the block beside it)
    Block,          // carried whole by the block: the codec does not write it, or writes only what was authored
    Derived,        // recomputed from the others, every frame or on demand
    Presentation,   // drawn or heard, and never read by the simulation
};

struct StorageRule {
    const char* name;   // the portable name of its pool in a block
    const char* type;   // the C++ name, as the source spells it (test_checkpoint matches these against the headers, so a new component cannot be left out unsaid)
    entt::id_type id;
    Carry carry;
    const char* why;    // for Derived and Presentation, why it is not carried
};

const std::vector<StorageRule>& EngineStorages();

// ---- the driver's half -----------------------------------------------------------------------------------------------------------------

struct DriverState {
    float accumulator{0.0f};                  // the pacer's, so that the next frame runs the ticks the saved run's would have
    ContactTracker::SavedState contacts;
};

// Published in the registry's context by SimulationDriver::PublishContext. A registry with none has no driver to capture from, and Write says so.
struct DriverHooks {
    std::function<DriverState()> capture;
    std::function<bool()> restoring;          // a restored block's contributors wait for the next frame: a Write before then would save the world half restored
};

// ---- write --------------------------------------------------------------------------------------------------------------------------------

// The block of `registry` as it stands, as JSON text. Empty, with `why` set, when it cannot be taken so that a restore would continue bit for bit: inside a tick, with script
// commands or a scene load or operation pending, with a value of the block (or a transform, a rigid body's motion or a script parameter) that is not finite, with a component storage nobody
// has said what to do with, with a hash contributor that has no runtime one, with a moving platform of more waypoints than the reader keeps (ComponentCodec::kMaxPlatformWaypoints), or with no driver. The numbers that travel in the scene text are checked where that text is written
// (SaveGame::Write, which refuses a checkpoint over any the text writes as another one).
std::string Capture(entt::registry& registry, std::string& why);

// ---- read ------------------------------------------------------------------------------------------------------------------------------------

struct Block;

// A slot's block, read and checked WHOLE (counts, unique handles, record lengths, finite numbers) before anything of any registry is touched. Null with `why` set.
std::shared_ptr<const Block> Parse(const Json::Value& block, const Json::Value& snapshot, std::string& why);

// What the restoring run needs before it may be queued: a driver, and a loader for every contributor the block names.
bool CanApply(const entt::registry& registry, const Block& block, std::string& why);

// The loader's half (SceneSerializer, after the registry was cleared): the entity storage as it was, and the handle of the file's i-th entity.
void ResetEntities(entt::registry& registry, const Block& block);
entt::entity EntityFor(const Block& block, std::size_t index);

// Everything but the driver's half and the contributors (SceneManager, once the scene is loaded): component running state, pool order, the clock and the rest of the world.
void ApplyRegistry(entt::registry& registry, const Block& block);
// The contributors, after the layers have been told of the new scene (SimulationDriver::PreSimulate), and the game's storages' order once more over what they made.
void ApplyContributors(entt::registry& registry, const Block& block);

const DriverState& Driver(const Block& block);
float Alpha(const Block& block);   // the saved run's interpolation alpha, for the frame the restore happens in

} // namespace RuntimeState
} // namespace Supersonic
