#pragma once

#include "core/Input.hpp"
#include "core/SceneLoadInfo.hpp"

#include <entt/entity/fwd.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

// A run's input, as a file.
//
// Determinism on its own is a property nobody can spend. The engine can already
// prove that the same scene stepped the same number of times produces the same
// state - that is what StateHash is for - but a run is not only a scene and a
// tick count. It is also everything the player did, and that was the one part
// of a run with nowhere to be written down. So a bug a player hit could be
// reproduced only by describing it, which is the thing determinism was supposed
// to stop being necessary.
//
// This is the missing half. Record what each tick was handed, play it back into
// a fresh run, and compare the hashes.
//
// WHAT IS RECORDED IS WHAT THE TICK WAS HANDED, not what the devices did. The
// obvious alternative - store the keys and stick positions and re-derive the
// rest - cannot work, and the reason is easy to miss: some of what a tick reads
// is computed per FRAME. A mouse delta is the clear case, and a UI click is the
// one that surprised us. A frame running three ticks hands the same delta to
// all three; a frame running none hands it to nobody. Re-deriving that on a
// machine whose frames fall differently produces different numbers from the
// same recording, which is a divergence nobody caused. Freezing the resolved
// value has a second benefit that comes free: a replay survives a rebind,
// because the file says the player moved rather than that they held W.
//
// THE FORMAT IS TEXT, and it is delta-encoded. Text because a replay is
// evidence - it arrives attached to a bug report, and being able to read it,
// diff two of them and hand-write one for a test is worth more than the bytes.
// Delta-encoded because most ticks are identical to the one before: a player
// holding a key for three seconds is two lines rather than a hundred and eighty.
//
// LEVELS PERSIST AND EDGES DO NOT, which is the rule the whole encoding turns
// on and the one that is wrong by default. `down` and the axes are levels: they
// carry until a line changes them. `press`, `rel`, `click` and the mouse delta
// belong to exactly the tick that names them and are empty on every other. A
// format that held a press the way it holds a key-down would report one
// keystroke on every tick until the next line - undoing, in the file, the
// latch that exists to give a keypress to exactly one tick.
//
// FLOATS ARE WRITTEN AS THEIR BITS. Nothing in this repository writes a decimal
// float that reads back bit-identical - the codec uses the iostream default of
// six significant digits - so a decimal axis value would not be the value the
// recorded tick actually saw, and the replay would diverge for a reason that is
// not a bug in anything. Bits are also the same stance StateHash already takes
// about comparing floats, for the same reason: they are the only threshold that
// is not an opinion.

// One tick, and the hash of the world at it.
struct ReplayCheckpoint {
    uint64_t tick{0};
    uint64_t hash{0};
};

// A scene load the recorded run applied (card S19), as the file's `load <tick> <replace|switch|new> [<path>]` header line says it.
// `tick` is the run tick (SimulationClock::runTick) at which the load was applied: the number of ticks that had run, which is the
// convention of a checkpoint, so the first tick of the new scene is the recorded tick with this index. A load is the scene
// manager's: a script's loadScene, a layer's request, the editor's Open or New. A snapshot restore (undo, Stop) is not one.
//
// X4 adds two more kinds of line to the same list, in the same order, with the same tick rule: `load <tick> additive <id> <path>` (a scene opened BESIDE the world, as scene `id`) and
// `unload <tick> <id>` (the entities of that scene removed). `op` says which kind a line is, and says Primary for every line the file had before.
struct ReplaySceneLoad {
    enum class Op : uint8_t { Primary, Additive, Unload };

    uint64_t tick{0};
    LoadMode mode{LoadMode::Replace};
    bool isNew{false};     // a New scene (an empty one: the path is empty)
    std::string path;      // what was opened; empty for a New scene and for an unload
    Op op{Op::Primary};
    uint32_t sceneId{0};   // the additive scene an Additive or Unload line is about; 0 for a Primary line
    bool operator==(const ReplaySceneLoad&) const = default;
};

// A data asset the run computed with (card HU16): the path it was read from and the content hash of what it held. One `data <16 hex> <path>` line
// in the file's header, sorted by path, and only when the run read one.
struct ReplayDataAsset {
    std::string path;
    uint64_t hash{0};

    bool operator==(const ReplayDataAsset&) const = default;
};

struct InputRecording {
    // What was being played. Named so a replay can load it, and compared so a
    // file cannot be pointed at the wrong scene in silence.
    std::string scenePath;

    // The authored tick length, kept as the exact float the run used rather
    // than as the rate it was authored from. A rate round-trips through a
    // division and this does not have to.
    float fixedDelta{1.0f / 60.0f};

    // THE RUN SEED, when the game claimed one (RandomService::ClaimRunSeed, core/RandomService.hpp): the number
    // the run's randomness was claimed from. Carried in the file because a game that asks for a different run
    // each time takes its seed from entropy, which a replay does not have - the recording is the only place the
    // numbers the run drew can be asked for again. A replay pins it before any layer attaches, so the game's own
    // claim yields to it and is handed this number back. It is the CLAIM (RandomService::ClaimedSeed) and not the
    // root in force: a game that derives its level's root from its claim has the derived root in force at the
    // first tick, and derives it again from the claim it is handed. Absent when nothing claimed one: the root
    // seed was the default, 0, which a replay starts with anyway, and a recording that never needed a seed is
    // written exactly as before. A `seed` line is a version 3 key, taken once, on the first tick: a claim made
    // after it is not recorded (a game claims in OnAttach), and a game that reseeds mid-run does it from
    // simulation state (RandomService::Reseed), which a replay reproduces.
    bool hasSeed{false};
    uint64_t seed{0};

    // The two halves of how the seed travels, here so that the app and a suite call the same code.
    // CaptureRunSeed, while recording and on the first tick only: copies the seed a game claimed out of the
    // registry's RandomService, and leaves hasSeed false when none was (or there is no service). The app calls
    // it while `ticks` is empty, so a scene load that starts the tick count over does not take it again.
    // PinRunSeed, while replaying and before any layer attaches: pins the recorded seed in the registry's
    // service (creating it), so a ClaimRunSeed from the game yields to it; does nothing for a file with no seed.
    void CaptureRunSeed(const entt::registry& registry);
    void PinRunSeed(entt::registry& registry) const;

    // Every tick, materialised. The delta encoding is a property of the FILE,
    // not of this: a caller wants to ask for tick N, and reconstructing it from
    // a cursor would make that either slow or stateful.
    //
    // The cost is honest and worth naming: ten minutes at 60 Hz is thirty-six
    // thousand of these, which is megabytes rather than kilobytes. That is fine
    // for the sessions this is for and would not be for an eight-hour soak, and
    // the fix that day is a streaming reader rather than a different format.
    std::vector<Input::TickInput> ticks;

    // Where the run was checked. Ascending by tick.
    //
    // Tick zero is always one of them and is the most valuable: it is taken
    // after the scene loads and before anything runs, so a mismatch there says
    // "this is not the scene that was recorded" instead of letting the run
    // diverge for four thousand ticks and reporting the symptom.
    //
    // It is necessary and not sufficient, which is worth stating because it
    // reads like a full guarantee. The hash covers what a tick can change; it
    // does not cover everything a scene load establishes, so a scene edited in
    // a way the hash cannot see still replays wrongly and says nothing until
    // the difference reaches a transform.
    std::vector<ReplayCheckpoint> checkpoints;

    // The scene loads the run applied, in the order they were applied (ticks non-decreasing). Empty for a run that never loaded
    // after its first tick, and then the file is the version 2 (or 3, for another reason) file it always was, byte for byte: a
    // `load` line is a key of the version 3 grammar and the writer emits version 3 only when this is not empty. A replay compares
    // each load that happens against the next of these, and diverges AT the load's tick when they disagree (RecordingSession).
    std::vector<ReplaySceneLoad> sceneLoads;

    // The actions the recorded run had as switches (HU10, Input::SetToggleActions), taken on the first tick: `toggle <name>` header lines, a version 3 key, written only when
    // there are any. A replay does not apply them (the ticks hold the levels the switches made); they are what the player had, for whoever reads the file.
    std::vector<std::string> toggleActions;

    // The data assets the run read (core/DataAssetRegistry.hpp). Empty for a run that read none, and then the file is what it always was; a `data` line
    // is a version 3 key. A replay compares each one it reads with these, and diverges where they disagree (RecordingSession).
    std::vector<ReplayDataAsset> dataAssets;

    // Carried rather than thrown, exactly as LaunchOptions carries a parse
    // failure: the caller prints it and a test asserts on it.
    bool ok{true};
    std::string error;

    // How often Record should take a checkpoint. Every second at 60 Hz.
    //
    // A checkpoint costs a walk of the registry, so one per tick would make a
    // recording run measurably slower than the session it is recording - and
    // the point of a checkpoint is to bound how far a divergence can travel
    // before it is noticed, which a second does well enough to find the tick
    // that caused it.
    static constexpr uint64_t kDefaultCheckpointInterval = 60;

    // Text in, value out. `source` is what a parse error names, so a caller
    // reading from a file passes the path and a test passes anything readable.
    //
    // `maxWidgetLevels` is the most (widget, tick) pairs a file may ask to be materialised: a toggle's or a slider's level is carried into every tick after the line that
    // wrote it, so a file of a few kilobytes that names two thousand widgets and declares four million ticks was a hundred gigabytes. A file over it is refused with its
    // numbers. The default holds a menu of 300 widgets for an hour at 60 Hz with room to spare (64M levels, 1 GiB, as the tick cap is about a gigabyte of ticks); a test
    // passes a small one to put the boundary where it can be read.
    static constexpr uint64_t kMaxWidgetLevels = uint64_t{1} << 26;
    // The most ticks a file may declare: about nineteen hours at sixty a second, and about a gigabyte of TickInput once materialised. A recorder stops there
    // (RecordingSession), so that it never writes a file this refuses.
    static constexpr uint64_t kMaxTicks = uint64_t{1} << 22;
    static InputRecording Parse(const std::string& text, const std::string& source, uint64_t maxWidgetLevels = kMaxWidgetLevels);
    static std::string Write(const InputRecording& recording);

    static InputRecording Load(const std::string& path);
    static bool Save(const InputRecording& recording, const std::string& path,
                     std::string& error);

    // What this run was checked against at this tick, or nothing.
    //
    // The whole of what a replay needs to verify itself: at every tick, ask
    // whether the recording knows what the world should have hashed to, and if
    // it does, compare. Returns the checkpoint rather than a bool so a
    // divergence report can carry both numbers and the tick - which is the
    // difference between "the replay diverged" and something a person can act
    // on.
    //
    // Checkpoints are few and in ascending order, so this is a scan. A binary
    // search would be the same speed at these sizes and one more thing that
    // could be wrong at the boundaries.
    const ReplayCheckpoint* CheckpointAt(uint64_t tick) const;
};

} // namespace Supersonic
