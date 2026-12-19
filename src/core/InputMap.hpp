#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Input.hpp"

namespace Supersonic {

// A name and the ordered list of things that drive it (S12).
struct InputBinding {
    std::string name;
    std::vector<InputSource> sources;

    bool operator==(const InputBinding& other) const { return name == other.name && sources == other.sources; }
    bool operator!=(const InputBinding& other) const { return !(*this == other); }
};

// The engine's bindings as DATA: every action and axis with its sources, and how the two sticks are processed.
//
// It is the same list the Bind* calls build, written down, so a game's controls can be a file a person edits
// (assets/input/default.inputmap, named by the manifest's `InputMap` key or opened in the editor's Input Map
// panel) instead of C++ calls. `Input::ApplyMap` makes one the live bindings and `Input::CurrentMap` reads the live
// bindings back, and neither is in a scene, a recording or a hash: a recording stores the RESOLVED values by name,
// so a replay survives a rebind (ARCHITECTURE.md 6d).
//
// The file is JSON, one object:
//
//   { "Version": 1,
//     "Sticks":  { "Left":  { "Shape": "Axial", "Deadzone": 0.18, "Saturation": 1, "Exponent": 1 }, "Right": { ... } },
//     "Actions": [ { "Name": "Jump", "Sources": [ { "Type": "Key", "Key": "Space" },
//                                                  { "Type": "PadButton", "Button": "A", "Pad": 0 },
//                                                  { "Type": "PadAxis", "Axis": "RightTrigger", "Threshold": 0.5 } ] } ],
//     "Axes":    [ { "Name": "MoveX", "Sources": [ { "Type": "KeyPair", "Positive": "D", "Negative": "A" },
//                                                  { "Type": "PadAxis", "Axis": "LeftX", "Scale": 1 },
//                                                  { "Type": "PadButtonPair", "Positive": "DpadRight", "Negative": "DpadLeft" } ] } ] }
//
// Names for keys, buttons and axes are core/InputNames.hpp's; a key may also be a bare number. "Pad" is the slot
// (0 to 3) a source listens to, absent for every connected pad. An action takes Key, MouseButton, PadButton and
// PadAxis (with a Threshold); an axis takes KeyPair, PadAxis (with a Scale) and PadButtonPair. Every key a source
// does not use is an error, and so is a name nothing knows: a hand-edited file that says "Spcae" is a refused file
// that names the element, not a control that quietly does nothing.
struct InputMap {
    // The newest format this build reads and the one it writes. A file that says more is refused with
    // AssetVersion::TooNewMessage; one that says less (or nothing) reads, and the next Save writes this.
    static constexpr int kVersion = 1;

    // What a hostile file may ask for: a map past any of these is refused, and none is a number a real game comes near.
    static constexpr std::size_t kMaxBindings = 512;
    static constexpr std::size_t kMaxSources = 32;
    static constexpr std::size_t kMaxNameLength = 64;

    std::vector<InputBinding> actions;
    std::vector<InputBinding> axes;
    StickProcessing sticks[2];   // Left, Right

    bool operator==(const InputMap& other) const;
    bool operator!=(const InputMap& other) const { return !(*this == other); }

    // The player's changes as a map. `DiffAgainst(base)` is this map's bindings whose name is new or whose sources differ
    // from `base` (whole: a name is replaced, never patched source by source) and the sticks that differ; nothing that is
    // the same as the base, and nothing for a name the base has and this does not (a change cannot remove a name).
    // `Overlay(overrides)` is this map with each name of `overrides` replacing its namesake whole, a new name added at the end,
    // and a stick that is not the engine's default taking over, so base.Overlay(x.DiffAgainst(base)) equals x for an x
    // with the base's names in the base's order (a stick put back to the default over a base that moved it is the one change
    // the format cannot say). Pure.
    InputMap Overlay(const InputMap& overrides) const;
    InputMap DiffAgainst(const InputMap& base) const;

    // Every action and axis of this map other than `exceptName` that already listens to the physical input `source` names:
    // the same key (alone or as a side of a key pair), the same mouse button, the same pad button (alone or in a d-pad
    // pair) on an overlapping slot, the same pad axis on an overlapping slot (a pad axis is the same input in either
    // direction). Binding order, actions first, each name once. Pure, so a panel can ask it of a map being edited and a
    // game of the live bindings (Input::Conflicts is this over Input::CurrentMap).
    std::vector<std::string> Conflicts(const InputSource& source, const std::string& exceptName) const;

    // No bindings and both sticks at the engine's default: the diff of a map against itself.
    bool IsEmpty() const;

    // The most text Parse and Load take: a map at every limit above (512 bindings of 32 sources in each list) is under four
    // megabytes, so a file past this is not a map and is refused before it is parsed (Load, before it is read).
    static constexpr std::size_t kMaxTextBytes = 8u * 1024u * 1024u;

    // Whether a name can be written in a recording and read back: no control character (a newline or carriage return would end
    // the recording's "action <name>" line and let the rest of the name be read as another line of the file): no byte below 0x20
    // but the tab, which is whitespace in a name, and no 0x7f. Empty is not judged here (an empty name is refused or skipped where
    // names are read). Refused in a file, ignored by the Bind* calls and skipped by Input::ApplyMap.
    static bool IsPlainName(const std::string& name);

    // Reads a map from text. False, with `error` naming the first bad element by its path ("Actions[2].Sources[0].Key:
    // 'Spcae' is not a key name"), and `out` is left exactly as it was: nothing is half applied. Reads untrusted text
    // (bounded depth, size and counts), so it is safe to point at a file somebody else made. A member said twice in one
    // object is an error like any other typo (the shared JSON reader would keep the last, which let a too-new "Version" hide
    // behind a later one).
    static bool Parse(const std::string& text, InputMap& out, std::string& error);

    // The text of a map: fixed key order, one source per line, numbers in the shortest form that reads back as the same
    // float, so Serialize(Parse(Serialize(x))) is byte for byte Serialize(x). A value that is not a number (a NaN in a
    // map built by hand) is written as its field's default, never as text a reader would refuse.
    static std::string Serialize(const InputMap& map);

    // Whole-file forms. Load reads and parses (false, with `error`, for a file that is missing, unreadable or refused);
    // Save writes through AtomicFile, so a crash or a full disk leaves the old file whole, and makes the folder if it is not there.
    static bool Load(const std::string& path, InputMap& out, std::string& error);
    static bool Save(const InputMap& map, const std::string& path, std::string& error);
};

// All the conflicts of one map, answered from an index (S12 review). InputMap::Conflicts walks every source of the map for one
// question, which is right for one and quadratic for a screen that asks about every source of a large map every frame (the panel
// does: at the limits, 512 bindings of 32 sources a list, one frame of its conflict lines took 29 seconds). The index is built in time
// linear in the map and answers a question from the few sources that share an input. It holds its own copy of the names, so it
// stays safe to call after the map has been edited (and stale: build a new one after an edit that matters).
class ConflictIndex {
public:
    explicit ConflictIndex(const InputMap& map);

    // The same answer in the same order as `map.Conflicts(source, exceptName)` for the map it was built from.
    std::vector<std::string> Of(const InputSource& source, const std::string& exceptName) const;

private:
    struct Entry {
        std::uint32_t order;   // the binding's place in the map: its actions first, then its axes
        int pad;
    };
    std::unordered_map<std::uint64_t, std::vector<Entry>> m_byInput;
    std::vector<std::string> m_names;   // by order
};

// ---- What the editor's panel does with a map ------------------------------------------------------------------------

// A source as a person reads it in a list: "Key Space", "Mouse Left", "Pad A (pad 2)", "Pad RightTrigger at or above 0.5",
// "Keys +D -A", "Pad LeftX x-1". `forAxis` says which list the source is in (a pad axis reads as a threshold in an action
// and as a scale in an axis). Pure; a code with no name is written as its number.
std::string DescribeInputSource(const InputSource& source, bool forAxis);

// Which part of a source a listen is for: the whole source, or one side of a pair.
enum class SourcePart { Whole, Positive, Negative };

// Puts what a listen heard (Input::PollListened: a key, mouse button, pad button or pad axis) into one binding of `map`, in the
// form that list wants, or adds it when `sourceIndex` is -1:
//   an action takes any of the four as it is (a pad axis keeps its direction as a threshold);
//   an axis takes a key as one side of a KeyPair (Positive or Negative; a new pair has only that side), a pad axis as a PadAxis
//   source whose scale is +1 or -1 by the direction heard (the way the player pushed is the way the axis reads positive), and a
//   pad button as one side of a PadButtonPair. A mouse button is not an axis input.
// False, with `why`, when the binding or source does not exist or the heard source does not suit the list; `map` is then
// untouched.
bool AdoptListenedSource(InputMap& map, bool isAxis, std::size_t bindingIndex, int sourceIndex, SourcePart part,
                         const InputSource& heard, std::string& why);

// The file a player's changed controls live in: the game's user-data folder (UserDataDirectory(title), which makes it) and
// controls.inputmap. Empty where the platform will not say. Only a game whose manifest names a map ever reads or writes it.
std::string ControlOverridesPath(const std::string& title);

// The map the game started with (what ApplyStartupInputMap applied before the player's changes), empty when none was applied.
const InputMap& AuthoredInputMap();

// The map a game starts with, applied right after Input::LoadDefaultBindings and before any layer attaches (so a
// game's own Bind* calls still add on top). `manifestMap` is GameManifest::inputMap: a path relative to the game's
// folder, empty for none. With a path the file is loaded and applied, and then, for a packaged game, the player's
// changes over it (`overridesPath`, by default ControlOverridesPath(title)): a changes file that cannot be read or is
// refused is LOGGED and ignored whole, and the authored map stays. A map file that cannot be read or is refused is
// LOGGED and the default bindings stay, which is the same as no map. With no path, a build that is not a packaged game (the
// editor, a headless run of a scene) applies assets/input/default.inputmap when it exists, which a test holds equal to the
// default bindings, so nothing moves until somebody edits that file, and a packaged game with no path applies nothing and
// reads no controls file. Returns whether a map was applied.
bool ApplyStartupInputMap(const std::string& manifestMap, bool isGame, const std::string& title = {}, const std::string& overridesPath = {});

// For a game's controls screen, after the player rebinds (Input::BeginListening / PollListened / ApplyMap): writes the
// live bindings' difference from the authored map to `overridesPath` through AtomicFile (and removes the file when nothing
// differs). What the game's own code added (Input::CodeBoundMap, StickSetByCode) is left out: a start adds it again, so
// writing it down would bind it twice. A stick put back to the engine's default over an authored one cannot be written (the
// file records only what differs from the default): a warning says so. False, with `error`, where no authored map was applied
// (a game that names none keeps no controls file).
bool SaveControlOverrides(const std::string& overridesPath, std::string& error);

// The player's changes as a map, for a store that is not controls.inputmap (PlayerSettings keeps them inside settings.json): the live
// bindings' difference from the authored map, which is what SaveControlOverrides writes (it calls this). `changes` is empty when the
// player changed nothing. False, with `error`, where no authored map was applied. Read-only: nothing is written or changed.
bool ExportPlayerControls(InputMap& changes, std::string& error);

// The authored map with `changes` over it (what ApplyStartupInputMap does with a controls file), applied through
// Input::ApplyMapKeepingBinds so that what the game's own code bound stays bound. An empty `changes` is "restore defaults" without
// removing any file. False, with `error`, with no authored map or while a replay is feeding the ticks (the live bindings are not
// touched then, and the report of PlayerSettings::Apply says so).
bool ImportPlayerControls(const InputMap& changes, std::string& error);

// "Restore defaults": applies the authored map again (through Input::ApplyMapKeepingBinds, so what the game's code bound
// stays bound) and removes the player's file. False, with `error`, with no authored map or while a replay runs.
bool ResetControlOverrides(const std::string& overridesPath, std::string& error);

} // namespace Supersonic
