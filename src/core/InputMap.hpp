#pragma once

#include <cstddef>
#include <string>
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

    // Reads a map from text. False, with `error` naming the first bad element by its path ("Actions[2].Sources[0].Key:
    // 'Spcae' is not a key name"), and `out` is left exactly as it was: nothing is half applied. Reads untrusted text
    // (bounded depth, size and counts), so it is safe to point at a file somebody else made.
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

// The map a game starts with, applied right after Input::LoadDefaultBindings and before any layer attaches (so a
// game's own Bind* calls still add on top). `manifestMap` is GameManifest::inputMap: a path relative to the game's
// folder, empty for none. With a path the file is loaded and applied (and, for a game that is not the editor, the
// player's overrides after it, stage C); a file that cannot be read or is refused is LOGGED and the default bindings
// stay, which is the same as no map. With no path, a build that is not a packaged game (the editor, a headless run
// of a scene) applies assets/input/default.inputmap when it exists, which a test holds equal to the default bindings,
// so nothing moves until somebody edits that file. Returns whether a map was applied.
bool ApplyStartupInputMap(const std::string& manifestMap, bool isGame);

} // namespace Supersonic
