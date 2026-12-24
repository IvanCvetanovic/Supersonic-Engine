#pragma once

// Save slots (card S20, round 2): a game's saves as files that survive a kill, a full disk, a player's editor and a newer or older build.
//
// A SLOT is a file, `<folder>/<name>.sav`, holding an ENVELOPE: a few things a menu wants to show without loading anything, the globals (core/GlobalState.hpp) and the world.
//
//   { "Version": 1,
//     "Slot": { "Name": "Cave, before the boss", "PlayTime": 3725.5, "Scene": "assets/scenes/Cave.scene", "EngineVersion": "14.16", "SavedAt": 1798000000 },
//     "Globals": { "Floats": { "score": 12 }, "Strings": { "mood": "grim" } },
//     "Snapshot": { <SceneSerializer::SerializeSnapshot's document, without its own Globals> } }
//
// `Slot` comes first, and `Snapshot` last, so that List can show fifty slots by reading the head of each file and never a snapshot. `PlayTime` and `SavedAt` are numbers THE
// GAME gives (RunSeconds is the helper for the first, the run's ticks times the fixed step): the engine reads no clock for either, because a wall clock in a slot is the one value
// a replay of a run that restored it could not reproduce. `EngineVersion` is the script ABI's major.minor unless the game says another (the engine has no other version constant)
// and is information; it gates nothing. Entity references inside a slot are the stable ids of X2, never handles or indices.
//
// What it guarantees, each held by tests/test_savegame.cpp:
//   - A write is UserFile::WriteAtomic's: a killed writer leaves the previous slot whole, and the next write succeeds. A slot is held to what Read accepts BEFORE anything is
//     written: over kMaxSlotBytes or over kMaxValues it is refused and the old file stays (a larger WriteOptions::maxBytes only warns that Read would refuse it); a slot file that is a
//     symlink is refused (the generations would split over two folders; a symlinked FOLDER is fine); a primary from a newer build is refused (an older build must not rotate a
//     newer build's save out of its window).
//   - ROTATION keeps `generations` files (default 3, at most 8): `x.sav` is the newest, `x.sav.bak` the one before, `x.sav.bak2` the one before that. The shift happens before the
//     new file is put in place, oldest first, one rename each, and EVERY older generation moves up a name, the oldest onto the SPARE name `.bak<generations>` that holds nothing in
//     a slot at rest: nothing is overwritten until the new file is in place, and the prune at the end of a save drops the spare. A kill between any two steps leaves every
//     generation where it was or one place older, none lost (a stray spare left by a kill after the commit is read by a recovery, and dropped by the next save). A save that does
//     not land (the last rename fails, or the copy of the old slot cannot be made) puts the generations back where they were. A primary that is damaged is not rotated (it
//     must not push a good generation out).
//   - A slot NAME never leaves the folder: CleanSlotName keeps `[A-Za-z0-9 ._-]`, turns anything else into '_', and ends in a name IsSafeUserRelativePath accepts, or is refused.
//   - Read never throws and answers Ok, Missing, Damaged, TooLarge, TooNew or Unreadable. A slot from a newer build is TooNew: refused with a sentence, never loaded and never
//     moved aside (a newer build's file is not damaged), and never answered from an older generation: a flipped digit in Version is the same file as a newer build's, and the
//     engine does not put a player back in time on a guess (a game that wants the older one reads it by name, ReadFile(GenerationPath(...)), and Queues it).
//     A missing primary is Missing and is NOT answered from a backup (a slot a player deleted must not come back). With
//     `recover` a DAMAGED primary is replaced by the newest whole older generation: that one is read first, the damaged file is COPIED aside to `<name>.sav.bad-N` (evidence), and the
//     older text is written over the primary in one atomic rename, so the slot's name holds a file at every instant. A file over a LIMIT (size, values, entities: kMaxSlotBytes or the
//     caller's maxBytes) is TooLarge, never moved, cut or replaced, and the older generation is read in its place.
//   - List never throws, reads at most the first 16 KiB and the last 64 bytes of a file, reports a hostile or truncated file as unreadable with its reason, and moves nothing. Past
//     kMaxListEntries files it lists the first names in order (not the file system's), and says truncated; it looks at no more than `maxVisited` directory entries (kMaxVisitedEntries, a second argument that only a test lowers). It is a HINT: Read is the verdict (a snapshot damaged in its middle lists
//     as readable).
//   - Delete removes the oldest generation first and the slot itself last, so an interrupted delete leaves a slot that is still whole and listed.
//   - Restore is a REPLACE through the S19 load path (SceneManager::RequestRestore): at the frame boundary and never inside a tick; the persistent entities are replaced with
//     everything else (a slot already holds them: a Switch would restore each twice); a failed restore destroys nothing and is SceneManager::LastLoadFailed. A recording of a run
//     that restored holds the `load` line (`load <tick> replace saves/<slot>.sav`) and the checkpoint after it, and NOT the slot's bytes: a replay needs the same slot, and a
//     different one diverges at the first checkpoint on or after the load.
//   - WHERE to call Write and Restore: from a tick (a layer's OnFixedUpdate, a script), as TweenSystem::Start is documented. Restore applies at the frame boundary either way, but the
//     tick the `load` line records is the ticks the frame had run when it ended: queued from a tick the load-break ends the frame's ticks right there, so the line and the checkpoint
//     after it do not depend on how many ticks a frame holds; queued from per-frame code (OnUpdate, a frame-scope UI handler) that tick is wherever the frame happened to end, so in a
//     real-time run the recording differs with the frame rate (it still replays: the line holds the tick). The engine does not refuse either. Measured only at one tick a frame (a
//     headless host runs no other); the rest is read from SimulationDriver::ApplyPendingSceneLoad. Write from a tick holds the simulation's own state at a tick's end, and from
//     per-frame code the state of whichever tick the frame ended on.
//
// What a slot does not bring back is what the snapshot does not carry: ARCHITECTURE.md 8j has the measured table (the sleep state of a body, a script's state, the clock inside the
// scene, the random streams) and, beside it, what a restore RESETS as a scene load does (the time dial and any hold or hit-stop, events emitted and not yet delivered, the audio
// ledger, the frame's animation events, the collision exceptions, the contact tracker's memory: a pair already touching is announced as an Enter again). A restored world is the same
// world and not, bit for bit, the same continuation of it; a game that needs one of those across a save keeps it in its own state.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/Json.hpp"

namespace Supersonic {
class SceneManager;
}

namespace Supersonic::SaveGame {

inline constexpr int kVersion = 1;
// A slot file this large is refused on write and on read (ReadWhole looks at the size first, so a 100 MB file is never read).
inline constexpr std::uint64_t kMaxSlotBytes = 32ull * 1024 * 1024;
// A slot with more values (members and elements) than this is refused before it is parsed: a Json::Value is about 150 bytes, so this is the 600 MB a hostile 32 MiB array of ones
// would otherwise ask for. Measured (GCC 13.3, Release, 3,990,000 values in a 7.98 MB slot): a parse peaks at 611 MB and Restore through the apply at 625 MB, because the tree is moved
// and not copied on the way (it peaked at 1,143 MB while two copies of it were made: S20's review pass, finding 4).
inline constexpr std::uint64_t kMaxValues = 4'000'000;
inline constexpr int kDefaultGenerations = 3;
inline constexpr int kMaxGenerations = 8;
inline constexpr std::size_t kMaxSlotNameBytes = 48;
inline constexpr std::size_t kMaxDisplayNameBytes = 128;
inline constexpr std::size_t kMaxSceneBytes = 512;
inline constexpr std::size_t kMaxEngineVersionBytes = 32;
inline constexpr std::size_t kMaxListEntries = 4096;
inline constexpr std::uint64_t kMaxVisitedEntries = 1'048'576;   // the directory entries List looks at in one folder before it stops (`List`'s second argument, which only a test lowers)
inline constexpr std::uint64_t kHeadBytes = 16 * 1024;
inline constexpr std::uint64_t kTailBytes = 64;

// What a slot says about itself, and what a menu shows.
struct SlotInfo {
    std::string name;            // the player's words for it ("Cave, before the boss"); empty: the slot's own name
    double playTime{0.0};        // seconds the game says were played; finite and not negative, else 0
    std::string scene;           // the scene that was open; empty: the open scene's path, when the registry has a SceneManager
    std::string engineVersion;   // empty: the script ABI's "major.minor"
    double savedAt{0.0};         // whatever the game says "when" is (a Unix time, a counter); the engine never reads a clock for it
};

// ---- names and places --------------------------------------------------------------------------------------------------------------

// The file name (without ".sav") a requested slot name becomes, or "" with `why` when there is none. Keeps [A-Za-z0-9 ._-] and turns every other BYTE into '_' (so a multi-byte letter
// is several), trims spaces from both ends and dots from the end, turns a leading dot into '_', cuts at kMaxSlotNameBytes, and prefixes '_' to a name Windows reserves (CON, NUL, COM1).
// What comes out always satisfies IsSafeUserRelativePath("saves/<name>.sav"), and the same name always gives the same file. Two requested names may clean to one (and on a file
// system that ignores case, "A" and "a" are one slot): the game's menu names its slots with names that are already clean.
std::string CleanSlotName(const std::string& requested, std::string* why = nullptr);

// <the user-data folder of `application`>/saves, through UserDataFile's guard; empty with `why` where the folder is not available.
std::filesystem::path SlotFolder(const std::string& application, std::string* why = nullptr);

// <folder>/<clean name>.sav, or empty with `why`. `folder` is the caller's and is trusted; the NAME is not.
std::filesystem::path SlotPath(const std::filesystem::path& folder, const std::string& slot, std::string* why = nullptr);

// The file of generation `generation` of a slot whose primary is `primary`: 0 is the primary, 1 is `<primary>.bak`, 2 is `.bak2`, and so on.
std::filesystem::path GenerationPath(const std::filesystem::path& primary, int generation);

// The label a recording writes for a restore from `folder`'s slot: "<folder's own name>/<clean name>.sav" ("saves/autosave.sav"), never a machine's path.
std::string LabelFor(const std::filesystem::path& folder, const std::string& slot);

// The seconds the run has lived: the run's ticks times the fixed step, read from the registry's SimulationClock (0 where there is none). The helper for SlotInfo::playTime; it counts
// simulated time, so a game that holds the world (a pause menu that stops the clock) does not count a pause as play.
double RunSeconds(const entt::registry& registry);

// ---- the envelope ------------------------------------------------------------------------------------------------------------------

// What a slot holds, and what a restore reads of it (core/RuntimeState.hpp). Gameplay, the default, is what a slot always was: the scene, its settings and the globals. Runtime
// adds the running state a checkpoint needs for the restored run to continue bit for bit, in a "Runtime" block beside the snapshot; an older build reads such a slot as Gameplay.
enum class SnapshotMode { Gameplay, Runtime };

struct Composed {
    bool ok = false;
    std::string text;      // the envelope, pretty, ending in a newline
    std::string error;     // why not
    std::string warning;   // a value that was repaired (a negative PlayTime made 0, a name cut)
};

// The envelope around a snapshot `SceneSerializer::SerializeSnapshot` wrote: Slot, the snapshot's Globals block lifted to the top (only when it holds an entry), and the rest of the
// snapshot as Snapshot. Write is this and WriteAtomic; tests make hostile files by hand and use it for the whole ones. `runtimeText`, when not empty, is the checkpoint block
// (RuntimeState::Capture) and is written as "Runtime" between the globals and the snapshot.
Composed Compose(const std::string& snapshotText, const SlotInfo& slot, const std::string& slotName, const std::string& runtimeText = {});

// ---- write -------------------------------------------------------------------------------------------------------------------------

struct WriteOptions {
    SlotInfo slot;
    // Runtime writes a checkpoint, and is refused (nothing is written, and the old file stays) where one could not be restored bit for bit: inside a tick, with commands or a
    // load pending, with a number that is not finite (or a camera rig value its field does not allow, which the scene text would write as another), with a component storage or a hash contributor nobody has said what to do with, or with no simulation driver.
    SnapshotMode mode = SnapshotMode::Gameplay;
    // How many files the slot keeps, the newest included: 1 keeps no backup, 3 (the default) keeps `.bak` and `.bak2`. Clamped to 1 to kMaxGenerations. A lower number than the last
    // write used removes the older generations.
    int generations = kDefaultGenerations;
    std::uint64_t maxBytes = kMaxSlotBytes;
    bool sync = true;
    // Test hook, called at each step of a save with its name, in this order: "temp-half" (half the bytes are in the temp), "rotate-<from>-<to>" before each shift of a generation,
    // "rotated", "commit" (the backup is in place, the rename over the slot is next), "committed", "pruned". A child that raises SIGKILL in it is a power cut at that step.
    std::function<void(const std::string& step)> atStep;
};

struct WriteResult {
    bool ok = false;
    std::string error;
    std::string warning;
    std::filesystem::path path;
    std::string name;                  // the clean name that was written
    std::uint64_t bytes = 0;
    int generations = 0;               // the files of the slot on disk afterwards, the newest included
    bool rotated = false;              // an older generation was moved up
};

// A snapshot of `registry` (SceneSerializer::SerializeSnapshot) as slot `slot` in `folder`. Nothing throws.
WriteResult Write(const std::filesystem::path& folder, const std::string& slot, entt::registry& registry, const WriteOptions& options = {});

// The same from an envelope already made (Compose's text, or whatever a test needs on disk through the same rotation).
WriteResult WriteEnvelope(const std::filesystem::path& folder, const std::string& slot, const std::string& envelopeText, const WriteOptions& options = {});

// ---- migration ---------------------------------------------------------------------------------------------------------------------

// One hop: `apply` edits the envelope (`root`: Version, Slot, Globals, Snapshot) from version `from` to `from + 1` and says why when it cannot. Pure: the same envelope in, the same
// envelope out, nothing read from the machine. The snapshot INSIDE is migrated by AssetVersion, not here.
struct Migration {
    int from = 0;
    std::function<bool(Json::Value& root, std::string* why)> apply;
};

struct Schema {
    int version = kVersion;           // the newest envelope this build reads
    std::vector<Migration> hops;      // exactly one per version below it: hops[i].from == i + 1
};

// What this build ships: version 1, no hops.
const Schema& ShippedSchema();

// Applies the hops from `from` up to schema.version, setting Version after each. False with `why` for a `from` below 1 or above the schema's, a version no hop leaves, or a hop that
// refuses. `root` is left as the last good hop left it, so a caller that wants it whole migrates a copy.
bool Migrate(Json::Value& root, int from, const Schema& schema, std::string* why = nullptr);

// ---- read --------------------------------------------------------------------------------------------------------------------------

enum class ReadStatus { Ok, Missing, Damaged, TooLarge, TooNew, Unreadable };

struct ReadOptions {
    // A DAMAGED primary: the newest whole older generation is read first, with nothing moved; the damaged file is then copied aside (`<name>.sav.bad-N`, evidence is never deleted) and
    // replaced by that generation in ONE rename, so the slot's name holds a file at every instant (a folder standing where the file should be is the one case that is moved aside
    // first). With no whole older generation the damaged file is moved aside and the answer is Damaged. A primary OVER A LIMIT (its size, its value count, its entities: TooLarge)
    // is not damaged and is never moved, cut or replaced, and an unreadable one is the machine's: both read the older generations IN PLACE, put nothing back, and say so in
    // `warnings`. A slot from a newer build (TooNew) and a missing one are answered as they are. Off: Read only says what the primary is.
    bool recover = false;
    std::uint64_t maxBytes = kMaxSlotBytes;
    // Tests: another schema (a version this build has not shipped, with hops). Null: the shipped one.
    const Schema* schema = nullptr;
    // Test hook of a recovery, called with "evidence" (the damaged file is kept, the older generation is about to replace it) and "promoted" (it did). A child that raises SIGKILL in it
    // is a power cut there: the slot's name holds a file at both.
    std::function<void(const std::string& step)> atStep;
};

// What a slot holds, migrated to this build's version.
struct Envelope {
    int fileVersion = 0;            // the envelope version the file said, before migration
    int snapshotVersion = 0;        // the snapshot's own (AssetVersion::kScene) before migration
    SlotInfo slot;
    Json::Value snapshot;           // migrated; its "Globals" member is absent unless a hand-edited file had one, which Queue replaces
    Json::Value globals;            // the envelope's Globals object when hasGlobals
    bool hasGlobals = false;
    Json::Value runtime;            // the checkpoint block when hasRuntime, as parsed: RuntimeState::Parse checks it
    bool hasRuntime = false;
};

struct ReadResult {
    ReadStatus status = ReadStatus::Missing;
    std::string error;
    std::vector<std::string> warnings;
    Envelope envelope;
    std::filesystem::path path;      // the file that was read
    int generation = 0;              // 0: the slot; 1: .bak; 2: .bak2 ...
    bool recovered = false;          // an older generation was read in place of a damaged primary and put back as the primary
    std::filesystem::path movedTo;   // where a damaged primary went
    bool ok() const { return status == ReadStatus::Ok; }
};

ReadResult Read(const std::filesystem::path& folder, const std::string& slot, const ReadOptions& options = {});

// One file, with no recovery and no neighbours: what Read does to the primary, and what a test hands a hand-made file.
ReadResult ReadFile(const std::filesystem::path& file, const ReadOptions& options = {});

// From bytes already read; `label` names the file in a sentence.
ReadResult ParseEnvelope(const std::string& text, const std::string& label, const ReadOptions& options = {});

// ---- list --------------------------------------------------------------------------------------------------------------------------

struct ListEntry {
    std::string file;                 // "autosave.sav"
    std::string slot;                 // "autosave": what Read, Delete and Restore are given
    bool readable = false;            // the head and the tail look like a slot of this build; a snapshot damaged in its middle still lists as readable, and Read says Damaged
    bool tooNew = false;
    std::string reason;               // why not readable
    SlotInfo info;                    // when readable
    int fileVersion = 0;
    std::uint64_t bytes = 0;
    int olderGenerations = 0;         // `.bak` files that exist beside it
};

struct ListResult {
    std::vector<ListEntry> entries;   // in the order of the slots' names
    bool truncated = false;           // more than kMaxListEntries files
    std::string error;                // the folder could not be listed (a missing folder is an empty list, not an error)
};

ListResult List(const std::filesystem::path& folder, std::uint64_t maxVisited = kMaxVisitedEntries);

// ---- delete ------------------------------------------------------------------------------------------------------------------------

struct DeleteResult {
    bool ok = false;
    bool existed = false;
    int removed = 0;                  // files removed, the generations included
    std::string error;
};

// Every generation of the slot, the oldest first and the slot's own file last; `.bad-N` files are evidence and stay. A slot that is not there is ok with existed false.
DeleteResult Delete(const std::filesystem::path& folder, const std::string& slot);

// ---- restore -----------------------------------------------------------------------------------------------------------------------

struct RestoreOptions {
    // Runtime reads the slot as a checkpoint: it is refused, with nothing queued and the world untouched, when the slot has no block, a newer one, a damaged one, or names a
    // contributor this run has not registered. The contract is the same build, tick step and per-tick input; an EngineVersion that differs from this run's is a warning.
    SnapshotMode mode = SnapshotMode::Gameplay;
    std::string engineVersion;     // the words this run would write in a slot (SlotInfo::engineVersion); empty: the script ABI's
    bool recover = true;
    std::uint64_t maxBytes = kMaxSlotBytes;
    const Schema* schema = nullptr;
};

struct RestoreResult {
    bool queued = false;
    std::string error;
    std::string label;
    // What was read: the slot's own words, its globals, how it was read. When `queued`, `read.envelope.snapshot` is EMPTY: the tree moved into the request (a second copy of a big
    // slot's world was the largest allocation a restore made). A caller that wants the snapshot reads the slot itself and queues the envelope by reference.
    ReadResult read;
};

// Reads the slot (recovering a damaged primary by default) and queues it with the SceneManager the registry's context publishes; the world changes at the frame boundary. False, with
// the reason, when the slot cannot be read or there is no manager: nothing was queued and the world was not touched.
RestoreResult Restore(entt::registry& registry, const std::filesystem::path& folder, const std::string& slot, const RestoreOptions& options = {});

// Whether a slot's `Scene` is a path a restore may make the open scene's: non-empty, at most kMaxSceneBytes, no control character, not absolute (no leading `/` or `\`), no drive
// letter, and no `..` component. The slot file is data a player may have edited or been given, and the open path is what "Save Scene" writes to: a restore adopts the scene only when
// this says yes (the slot still reports what it said, in SlotInfo::scene), and Restore says in `read.warnings` when it did not.
bool PlausibleScenePath(const std::string& scene);

// Queues an envelope already read, as Gameplay (a checkpoint goes through Restore). The snapshot gets the envelope's Globals (or none, which empties the store). By reference it COPIES the snapshot's tree (the envelope stays whole, for a
// caller that queues it twice); given up with std::move it moves the tree into the request and leaves the envelope's `snapshot` empty, which is what Restore does and why a queued
// Restore's `read.envelope.snapshot` is empty.
bool Queue(SceneManager& manager, const Envelope& envelope, const std::string& label, std::string* why = nullptr);
bool Queue(SceneManager& manager, Envelope&& envelope, const std::string& label, std::string* why = nullptr);

} // namespace Supersonic::SaveGame
