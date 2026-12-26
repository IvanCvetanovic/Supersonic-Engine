#include "core/InputRecording.hpp"

#include "core/EntityIds.hpp"
#include "core/RandomService.hpp"
#include "core/UIInput.hpp"

#include <limits>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

namespace Supersonic {

namespace {

// The first line, so a file that is not one of these says so immediately
// rather than failing on some later line for a reason that reads like a bug in
// the parser.
constexpr const char* kMagic = "SUPERSONICREPLAY";
// 2 added the wheel (`scroll`). A version 1 file is a version 2 file that never
// turned it, so both are read.
//
// 3 is one UNION grammar: its content is what a file of an earlier version could not
// say. A click entry of a version 3 file is a KEY (an entity's stable id, or 2^62 plus
// the index of a button that has none - UIInput::ClickKeyOf); in a version 1 or 2 file it
// is a raw index, which the reader turns into the same key an index-keyed button has.
//
// THE WRITER EMITS THE LOWEST VERSION THAT CAN EXPRESS WHAT IT IS WRITING. A recording
// with nothing in it that needs 3 is version 2, byte for byte as it always was, so a
// session recorded against a registry with no ids neither changes its file nor loses its
// older readers. What needs 3 today: a click key that is an id, a `seed` line (the run
// seed a game claimed, RandomService::ClaimRunSeed), a `pads` segment (S12: which pad slots
// were connected, written only by a run in which one was, so a recording made with no pad is
// the file it always was), a `uiv` segment (a toggle's or a slider's value on a tick, S14: only a recording that holds one is version 3) and a `load` line (S19: a scene load the run applied,
// at the run tick it was applied at; a recording that never loaded after it started has none and is the version 2 file it always was). Every later key a version 3 grammar gains
// joins this list, and the number is the newest the reader knows. Anything newer than that is
// refused. A `seed` line in a version 1 or 2 file is refused too, with its line number: the
// file claims a grammar that has no such line, and reading it would let a hand-edited file
// carry a key its own magic line says it cannot.
constexpr int kNewestVersion = 3;
constexpr int kBaseVersion = 2;
constexpr int kOldestReadableVersion = 1;

// Whether a click key is the index of a button with no id, which a version 2 file can
// carry as the plain index.
bool isIndexKey(uint64_t key) {
    return (key & UIInput::kIndexKeyFlag) != 0 &&
           (key & ~UIInput::kIndexKeyFlag) <= std::numeric_limits<uint32_t>::max();
}

// The version a recording's content needs.
int versionNeededBy(const InputRecording& recording) {
    int needed = kBaseVersion;
    if (recording.hasSeed) needed = std::max(needed, 3);
    // A `load` line is a version 3 key: a recording that crossed a scene load (S19). One that never did is the file it always was.
    if (!recording.sceneLoads.empty()) needed = std::max(needed, 3);
    // A `data` line too (HU16): a run that read a data asset. One that read none is the file it always was.
    if (!recording.dataAssets.empty()) needed = std::max(needed, 3);
    // And a `toggle` line (HU10): a run with a switch chosen.
    if (!recording.toggleActions.empty()) needed = std::max(needed, 3);
    for (const Input::TickInput& tick : recording.ticks) {
        for (const uint64_t key : tick.clicked) {
            if (!isIndexKey(key)) needed = std::max(needed, 3);
        }
        if (tick.padMask != 0) needed = std::max(needed, 3);
        if (!tick.uiValues.empty()) needed = std::max(needed, 3);
    }
    return needed;
}

// The most ticks a file may declare: about nineteen hours at sixty a second, and
// about a gigabyte of TickInput once materialised. The count in the header is the
// file's own claim and the tick array was sized from it as written - "ticks
// 4000000000" is a forty-byte file that asked for a terabyte. A hand-edited or
// corrupted file is the reason; a real session of this length is not.
constexpr uint64_t kMaxRecordedTicks = uint64_t{1} << 22;

// --- floats, by their bits -------------------------------------------------
//
// See the note in the header. memcpy rather than a union or a reinterpret_cast:
// it is the only one of the three that is not undefined behaviour, and every
// compiler folds it to nothing.

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

float floatFrom(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::string hex(uint64_t value, int digits) {
    static const char* kDigits = "0123456789abcdef";
    std::string out(static_cast<size_t>(digits), '0');
    for (int i = digits - 1; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kDigits[value & 0xfull];
        value >>= 4;
    }
    return out;
}

// Strict: the whole token must be hex and no longer than the width asked for.
// std::stoull would accept "12zz" and a leading "0x", and both of those are a
// corrupt file being read as a valid one.
bool parseHex(const std::string& token, int maxDigits, uint64_t& out) {
    if (token.empty() || static_cast<int>(token.size()) > maxDigits) return false;
    uint64_t value = 0;
    for (const char c : token) {
        value <<= 4;
        if (c >= '0' && c <= '9') value |= static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') value |= static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') value |= static_cast<uint64_t>(c - 'A' + 10);
        else return false;
    }
    out = value;
    return true;
}

// Same strictness for the decimal counts, and for the same reason.
bool parseIndex(const std::string& token, uint64_t& out) {
    if (token.empty() || token.size() > 20) return false;
    uint64_t value = 0;
    for (const char c : token) {
        if (c < '0' || c > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        // Twenty digits fit a uint64 only up to 18446744073709551615, and the
        // length guard above lets every twenty-digit number through. Without this
        // 18446744073709551620 wrapped to 4, which matched "end 4" and was
        // accepted as a four-tick replay.
        if (value > (std::numeric_limits<uint64_t>::max() - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

// "3,7,12" -> {3, 7, 12}. An empty list is written as "-" rather than as
// nothing, so a segment can express "this changed to empty" without the parser
// having to guess whether the next word is a value or the next keyword.
bool splitList(const std::string& token, std::vector<uint64_t>& out) {
    out.clear();
    if (token == "-") return true;

    size_t start = 0;
    while (start <= token.size()) {
        const size_t comma = token.find(',', start);
        const std::string piece = token.substr(
            start, comma == std::string::npos ? std::string::npos : comma - start);
        uint64_t value = 0;
        if (!parseIndex(piece, value)) return false;
        out.push_back(value);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return true;
}

// "0,42280000,43160000,00000000,00000000,1;1,..." -> two contacts.
//
// Strict on every field, because this is a parser for a file that promises to
// reproduce a run: a contact whose phase is 9 or whose position is half missing
// is a corrupt recording, and reading it as a plausible touch would put the
// divergence somewhere far away from the line that caused it.
bool parseContacts(const std::string& token, std::vector<Contact>& out) {
    out.clear();
    if (token.empty()) return false;

    size_t start = 0;
    while (start <= token.size()) {
        const size_t semi = token.find(';', start);
        const std::string piece = token.substr(
            start, semi == std::string::npos ? std::string::npos : semi - start);

        // id, x, y, dx, dy, phase - six fields, no more and no fewer.
        std::string fields[6];
        size_t count = 0;
        size_t at = 0;
        while (count < 6) {
            const size_t comma = piece.find(',', at);
            fields[count++] = piece.substr(
                at, comma == std::string::npos ? std::string::npos : comma - at);
            if (comma == std::string::npos) break;
            at = comma + 1;
            if (count == 6) return false;   // a seventh field
        }
        if (count != 6) return false;

        Contact contact;
        uint64_t id = 0;
        if (!parseIndex(fields[0], id)) return false;
        contact.id = static_cast<int>(id);

        uint64_t bits[4] = {0, 0, 0, 0};
        for (int i = 0; i < 4; ++i) {
            if (!parseHex(fields[1 + static_cast<size_t>(i)], 8, bits[i])) return false;
        }
        contact.position = glm::vec2(floatFrom(static_cast<uint32_t>(bits[0])),
                                     floatFrom(static_cast<uint32_t>(bits[1])));
        contact.delta = glm::vec2(floatFrom(static_cast<uint32_t>(bits[2])),
                                  floatFrom(static_cast<uint32_t>(bits[3])));

        uint64_t phase = 0;
        if (!parseIndex(fields[5], phase)) return false;
        if (phase > static_cast<uint64_t>(ContactPhase::Ended)) return false;
        contact.phase = static_cast<ContactPhase>(phase);

        out.push_back(contact);
        if (semi == std::string::npos) break;
        start = semi + 1;
    }
    return true;
}

std::string joinList(const std::vector<uint64_t>& values) {
    if (values.empty()) return "-";
    std::string out;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out += ',';
        out += std::to_string(values[i]);
    }
    return out;
}

// The indices of `names` that appear in `present`, in name order.
//
// Sorted by the name table's own order rather than by whatever order the
// capture produced, so two recordings of the same input are the same bytes.
std::vector<uint64_t> indicesOf(const std::vector<std::string>& present,
                                const std::unordered_map<std::string, uint64_t>& indexByName) {
    std::vector<uint64_t> out;
    out.reserve(present.size());
    for (const std::string& name : present) {
        const auto it = indexByName.find(name);
        if (it != indexByName.end()) out.push_back(it->second);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> namesOf(const std::vector<uint64_t>& indices,
                                 const std::vector<std::string>& names) {
    std::vector<std::string> out;
    out.reserve(indices.size());
    for (const uint64_t index : indices) {
        if (index < names.size()) out.push_back(names[static_cast<size_t>(index)]);
    }
    return out;
}

// Every action and axis the recording mentions anywhere, in first-seen order.
//
// Built from the ticks rather than from Input::ActionNames(), because a
// recording has to be writable from a value - a test builds ticks by hand and
// never binds anything - and because the file must name what it actually
// contains rather than what the process happened to have bound when it was
// saved.
void collectNames(const InputRecording& recording, std::vector<std::string>& actions,
                  std::vector<std::string>& axes) {
    auto add = [](std::vector<std::string>& into, const std::string& name) {
        if (std::find(into.begin(), into.end(), name) == into.end()) into.push_back(name);
    };

    for (const Input::TickInput& tick : recording.ticks) {
        for (const std::string& name : tick.down) add(actions, name);
        for (const std::string& name : tick.pressed) add(actions, name);
        for (const std::string& name : tick.released) add(actions, name);
        for (const auto& [name, value] : tick.axes) add(axes, name);
    }
}

// A widget as the file names it: the kind (0 a toggle, 1 a slider) and its key. An ordered map by this pair is the canonical order a tick's values are kept in: toggles first,
// then sliders, each by ascending key.
using WidgetName = std::pair<int, uint64_t>;

std::string widgetEntryPrefix(const WidgetName& name) {
    return std::string(name.first == 0 ? "t" : "s") + std::to_string(name.second) + '=';
}

} // namespace

void InputRecording::CaptureRunSeed(const entt::registry& registry) {
    hasSeed = false;
    seed = 0;
    if (const RandomService* random = RandomService::Find(registry); random != nullptr && random->RunSeedClaimed()) {
        hasSeed = true;
        // The seed the game CLAIMED, not the root in force: a game that derives its root from its claim (Reseed) has
        // the derived root here, and a replay that pinned that would hand it back to the game's ClaimRunSeed, which
        // would derive from it again.
        seed = random->ClaimedSeed();
    }
}

void InputRecording::PinRunSeed(entt::registry& registry) const {
    if (hasSeed) RandomService::Get(registry).PinRunSeed(seed);
}

namespace {

// A scene path as a `load` line can carry it (review pass of S19): the path is the rest of the line, so a CR or LF in it ends the line (the file would refuse the half that is
// left) and a path with nothing visible in it reads back as no path. Each CR and LF is written as a '?' and an empty or blank path as one '?'. A replay compares a load's path
// only to warn (the checkpoint is the proof), so the sentence for a path that cannot be said is a warning and not a file nobody can read. Every other path is written as it is.
std::string pathTheFileCanCarry(std::string path) {
    for (char& c : path) {
        if (c == '\r' || c == '\n') c = '?';
    }
    if (path.find_first_not_of(" \t") == std::string::npos) return "?";
    return path;
}

} // namespace

std::string InputRecording::Write(const InputRecording& recording) {
    std::ostringstream out;

    std::vector<std::string> actionNames;
    std::vector<std::string> axisNames;
    collectNames(recording, actionNames, axisNames);

    std::unordered_map<std::string, uint64_t> actionIndex;
    for (size_t i = 0; i < actionNames.size(); ++i) actionIndex[actionNames[i]] = i;
    std::unordered_map<std::string, uint64_t> axisIndex;
    for (size_t i = 0; i < axisNames.size(); ++i) axisIndex[axisNames[i]] = i;

    const int version = versionNeededBy(recording);
    out << kMagic << ' ' << version << '\n';
    if (!recording.scenePath.empty()) out << "scene " << recording.scenePath << '\n';
    out << "step " << hex(bitsOf(recording.fixedDelta), 8) << '\n';
    // Only when a game claimed a seed, and then the file is version 3 (versionNeededBy): a recording
    // that never claimed one is the version 2 file it always was, byte for byte.
    if (recording.hasSeed) out << "seed " << hex(recording.seed, 16) << '\n';
    // The data assets the run computed with (HU16), sorted by path so that the order they were first read in does not move a byte of the file.
    std::vector<ReplayDataAsset> data = recording.dataAssets;
    std::sort(data.begin(), data.end(), [](const ReplayDataAsset& a, const ReplayDataAsset& b) { return a.path < b.path; });
    for (const ReplayDataAsset& asset : data) out << "data " << hex(asset.hash, 16) << ' ' << pathTheFileCanCarry(asset.path) << '\n';
    // The actions the run had as switches (HU10), sorted, for whoever reads the file; the ticks already hold what the switches made of them.
    std::vector<std::string> toggles = recording.toggleActions;
    std::sort(toggles.begin(), toggles.end());
    for (const std::string& name : toggles) out << "toggle " << name << '\n';
    out << "ticks " << recording.ticks.size() << '\n';

    // One name per line, rest-of-line, so a name containing a space is not a
    // format error waiting to happen. Nothing stops a game binding "Move Left".
    for (const std::string& name : actionNames) out << "action " << name << '\n';
    for (const std::string& name : axisNames) out << "axis " << name << '\n';

    // The scene loads the run made, in the order it made them, each at the RUN tick it was applied at (the number of ticks that had run,
    // which is the index of the next recorded tick). `new` is a New scene and names no path; the path of the others is the rest of the line,
    // as `scene`'s is. Present only when the run loaded after it started, and then the file is version 3 (versionNeededBy).
    // X4: an additive scene is `load <tick> additive <id> <path>` and the removal of one is `unload <tick> <id>`, in the same order and by the same tick rule; only a run that made one writes one.
    for (const ReplaySceneLoad& load : recording.sceneLoads) {
        if (load.op == ReplaySceneLoad::Op::Unload) {
            out << "unload " << load.tick << ' ' << load.sceneId << '\n';
            continue;
        }
        if (load.op == ReplaySceneLoad::Op::Additive) {
            out << "load " << load.tick << " additive " << load.sceneId << ' ' << pathTheFileCanCarry(load.path) << '\n';
            continue;
        }
        out << "load " << load.tick << ' ' << (load.isNew ? "new" : load.mode == LoadMode::Switch ? "switch" : "replace");
        if (!load.isNew) out << ' ' << pathTheFileCanCarry(load.path);
        out << '\n';
    }

    for (const ReplayCheckpoint& point : recording.checkpoints) {
        out << "checkpoint " << point.tick << ' ' << hex(point.hash, 16) << '\n';
    }

    // The previous tick's LEVELS, which is what the delta is against. Edges are
    // never carried, so they are not here.
    std::vector<uint64_t> previousDown;
    std::unordered_map<uint64_t, uint32_t> previousAxis;
    uint32_t previousPointerX = 0;
    uint32_t previousPointerY = 0;
    std::string previousViewport = "-";
    uint32_t previousPads = 0;
    // The widget levels last written, by (kind, key): what a `uiv` entry is a delta against. A widget that is not here is NEW to the reader, and is written in full.
    std::map<WidgetName, uint32_t> previousWidgets;
    bool first = true;

    for (size_t i = 0; i < recording.ticks.size(); ++i) {
        const Input::TickInput& tick = recording.ticks[i];
        std::ostringstream line;

        // Not forced on the first tick, unlike the axes below. Both sides start
        // from "nothing held", so a run whose first tick holds nothing agrees
        // without being told - and writing it anyway would put a line on tick
        // zero of every recording that begins at rest, which is all of them.
        const std::vector<uint64_t> down = indicesOf(tick.down, actionIndex);
        if (down != previousDown) {
            line << " down " << joinList(down);
            previousDown = down;
        }

        // Only the axes whose bits moved - except on the first tick, where
        // every axis is written whatever it reads. That exception is not
        // symmetry with `down` above and is the reason `first` exists at all:
        // a tick's axes are the full set of bound axes including the ones at
        // rest, and the reader only learns an axis belongs in that set when
        // something assigns it. An axis that sat at zero all session and was
        // never written would come back missing rather than zero.
        //
        // After tick zero it costs nothing: an axis nobody touches is written
        // once and never again.
        std::string axisSegment;
        for (const auto& [name, value] : tick.axes) {
            const auto found = axisIndex.find(name);
            if (found == axisIndex.end()) continue;
            const uint32_t bits = bitsOf(value);
            const auto seen = previousAxis.find(found->second);
            if (!first && seen != previousAxis.end() && seen->second == bits) continue;
            if (!axisSegment.empty()) axisSegment += ',';
            axisSegment += std::to_string(found->second) + '=' + hex(bits, 8);
            previousAxis[found->second] = bits;
        }
        if (!axisSegment.empty()) line << " axis " << axisSegment;

        const std::vector<uint64_t> pressed = indicesOf(tick.pressed, actionIndex);
        if (!pressed.empty()) line << " press " << joinList(pressed);

        const std::vector<uint64_t> released = indicesOf(tick.released, actionIndex);
        if (!released.empty()) line << " rel " << joinList(released);

        if (!tick.clicked.empty()) {
            std::vector<uint64_t> clicked(tick.clicked.begin(), tick.clicked.end());
            std::sort(clicked.begin(), clicked.end());
            // A version 2 file holds a button's plain index, and versionNeededBy has
            // already chosen 2 only when every key here is an index key.
            if (version < 3) {
                for (uint64_t& key : clicked) key &= ~UIInput::kIndexKeyFlag;
            }
            line << " click " << joinList(clicked);
        }

        // THE WIDGET VALUES, as levels with an explicit edge (S14, stage 3). A toggle's or a slider's level is written when it is not the one last written for it (or the widget
        // is new, which on the first tick is all of them), and the trailing '*' is the tick's EDGE, written whenever the tick owns one even if the level did not move: a value that
        // went away and came back between two ticks changed and its level did not. A level that moved with no edge (while nothing ticked) is written without one. A widget that
        // was written and is not in this tick's list is written as gone ('-'), so the reader's carried level does not outlive it. The order is the canonical one whatever order the
        // list came in.
        {
            std::map<WidgetName, std::pair<uint32_t, bool>> now;
            for (const Input::UiValue& value : tick.uiValues) {
                now[WidgetName{value.slider ? 1 : 0, value.key}] = {value.bits, value.changed};
            }
            std::map<WidgetName, std::string> entries;
            for (const auto& [name, state] : now) {
                const auto seen = previousWidgets.find(name);
                if (seen != previousWidgets.end() && seen->second == state.first && !state.second) continue;
                entries[name] = widgetEntryPrefix(name) + hex(state.first, 8) + (state.second ? "*" : "");
                previousWidgets[name] = state.first;
            }
            for (auto it = previousWidgets.begin(); it != previousWidgets.end();) {
                if (now.find(it->first) != now.end()) {
                    ++it;
                    continue;
                }
                entries[it->first] = widgetEntryPrefix(it->first) + "-";
                it = previousWidgets.erase(it);
            }
            if (!entries.empty()) {
                line << " uiv ";
                bool firstEntry = true;
                for (const auto& [name, text] : entries) {
                    if (!firstEntry) line << ',';
                    line << text;
                    firstEntry = false;
                }
            }
        }

        // BITS, not value, for the test that decides whether to write it at
        // all. A delta of negative zero compares equal to zero and is a
        // different float, so a value comparison here would quietly drop it and
        // hand back positive zero - making the one part of this file that
        // promises bit-exactness not quite bit-exact, in the one case nobody
        // would think to test.
        if (bitsOf(tick.mouseDelta.x) != 0u || bitsOf(tick.mouseDelta.y) != 0u) {
            line << " mouse " << hex(bitsOf(tick.mouseDelta.x), 8) << ','
                 << hex(bitsOf(tick.mouseDelta.y), 8);
        }

        // The wheel, an edge like the delta above: absent is zero, and the
        // BITS decide whether to write it, for the same negative-zero reason.
        if (bitsOf(tick.scroll) != 0u) line << " scroll " << hex(bitsOf(tick.scroll), 8);

        // THE POINTER IS A LEVEL AND THE RULE ABOVE IS THE WRONG ONE FOR IT.
        // The delta skips itself whenever it is zero, because a mouse that did
        // not move contributes nothing. A mouse that is not moving still has a
        // POSITION, and a tick that skipped it on those terms would be read
        // back at the origin - so every gesture after the player held still for
        // one tick would aim somewhere else. Absent here means UNCHANGED.
        //
        // And unchanged from ZERO on the first tick, with no exception of the
        // kind the axes need. That exception exists because the reader learns
        // which axes are in the set from seeing them assigned, so an axis that
        // sat at rest all session and was never written would come back missing
        // rather than zero. The pointer is one field that always exists: both
        // sides start it at the origin, so a session that begins there agrees
        // without being told, exactly as `down` above does. Writing it anyway
        // would put a line on tick zero of every recording, which is a cost the
        // rest of this encoder is built to avoid - and it did: an existing case
        // measuring "a key held for three seconds is two lines" read three.
        const uint32_t pointerX = bitsOf(tick.mousePosition.x);
        const uint32_t pointerY = bitsOf(tick.mousePosition.y);
        if (pointerX != previousPointerX || pointerY != previousPointerY) {
            line << " pointer " << hex(pointerX, 8) << ',' << hex(pointerY, 8);
            previousPointerX = pointerX;
            previousPointerY = pointerY;
        }

        // The touches, all of them or none. Absent means NO contacts rather
        // than unchanged: nobody pressing anything is the common tick, so this
        // costs nothing on almost every line, and "they all lifted" is then
        // just the absence rather than a marker for an empty list.
        //
        // Semicolons between contacts, commas inside one. The id is decimal
        // because it is an id; every float is hex bits because this file
        // promises to reproduce a run and a decimal float does not.
        if (!tick.contacts.empty()) {
            line << " touch ";
            for (size_t c = 0; c < tick.contacts.size(); ++c) {
                const Contact& contact = tick.contacts[c];
                if (c != 0) line << ';';
                line << contact.id << ','
                     << hex(bitsOf(contact.position.x), 8) << ','
                     << hex(bitsOf(contact.position.y), 8) << ','
                     << hex(bitsOf(contact.delta.x), 8) << ','
                     << hex(bitsOf(contact.delta.y), 8) << ','
                     << static_cast<int>(contact.phase);
            }
        }

        // THE VIEWPORT, AS A LEVEL WITH AN EXPLICIT ABSENCE.
        //
        // Both sides start at "nobody published one", so a session that never
        // does writes nothing at all. When it changes, the whole state is
        // written - and a tick where the viewport went AWAY writes the same
        // marker an empty list uses, because "no viewport" and "a viewport of
        // no size" are different states and only one of them is safe to hand to
        // a ray cast.
        std::string viewport = "-";
        if (tick.hasViewport) {
            std::ostringstream encoded;
            encoded << hex(bitsOf(tick.viewportMin.x), 8) << ','
                    << hex(bitsOf(tick.viewportMin.y), 8) << ','
                    << hex(bitsOf(tick.viewportSize.x), 8) << ','
                    << hex(bitsOf(tick.viewportSize.y), 8) << ','
                    << (tick.pointerOverGame ? '1' : '0');
            viewport = encoded.str();
        }
        if (viewport != previousViewport) {
            line << " view " << viewport;
            previousViewport = viewport;
        }

        // WHICH PADS WERE THERE (S12), a level like `down`: absent means unchanged and both sides start at none,
        // so a run with no pad writes nothing and is a version 2 file. A hex mask, bit i for slot i; a tick built
        // with bits past the four slots writes them in full so that reading it back refuses it, with its line.
        if (tick.padMask != previousPads) {
            line << " pads " << hex(tick.padMask, tick.padMask <= 0xFu ? 1 : 8);
            previousPads = tick.padMask;
        }

        first = false;

        // A tick that changed nothing and did nothing writes no line at all,
        // which is the whole saving: the reader carries the levels forward and
        // starts the edges empty.
        const std::string body = line.str();
        if (!body.empty()) out << 't' << ' ' << i << body << '\n';
    }

    // The count again, at the end, and this is not redundancy.
    //
    // Delta encoding means a file cut in half is still syntactically perfect -
    // the reader would carry the last levels forward, produce the tick count
    // the header promised, and report success on half a session. The only way
    // to know the file is whole is for it to say where it ends.
    out << "end " << recording.ticks.size() << '\n';

    return out.str();
}

InputRecording InputRecording::Parse(const std::string& text, const std::string& source, uint64_t maxWidgetLevels) {
    InputRecording recording;

    auto fail = [&recording, &source](size_t line, const std::string& what) {
        recording.ok = false;
        recording.error = source + ":" + std::to_string(line) + ": " + what +
                          " (nothing was replayed)";
        return recording;
    };

    std::istringstream in(text);
    std::string rawLine;
    size_t lineNumber = 0;

    bool sawMagic = false;
    // The version the file says, kept for the whole parse: what a click entry means depends
    // on it, and it is read on the first line while the entries are on later ones.
    int fileVersion = 0;
    std::set<std::string> dataPaths;   // the paths of the `data` lines, to refuse a file listed twice
    bool sawEnd = false;
    bool startedTicks = false;
    uint64_t declaredTicks = 0;
    bool sawTickCount = false;
    bool sawSeed = false;

    std::vector<std::string> actionNames;
    std::vector<std::string> axisNames;

    // The levels carried between tick lines, and the tick they were last
    // written for. Materialising happens once the whole file is read, because
    // the header's tick count may legitimately exceed the last line's index.
    std::vector<uint64_t> currentDown;
    std::unordered_map<uint64_t, uint32_t> currentAxis;
    glm::vec2 currentPointer{0.0f};
    bool currentHasViewport = false;
    glm::vec2 currentViewportMin{0.0f};
    glm::vec2 currentViewportSize{0.0f};
    bool currentPointerOverGame = false;
    uint32_t currentPads = 0;
    // The widget levels carried between tick lines, by (kind, key).
    std::map<WidgetName, uint32_t> currentWidgets;

    struct PendingTick {
        uint64_t index{0};
        std::vector<uint64_t> down;
        std::unordered_map<uint64_t, uint32_t> axes;
        std::vector<uint64_t> pressed;
        std::vector<uint64_t> released;
        std::vector<uint64_t> clicked;
        glm::vec2 mouse{0.0f};
        float scroll{0.0f};
        glm::vec2 pointer{0.0f};
        std::vector<Contact> contacts;
        bool hasViewport{false};
        glm::vec2 viewportMin{0.0f};
        glm::vec2 viewportSize{0.0f};
        bool pointerOverGame{false};
        uint32_t pads{0};
        // What this line did to the carried widget levels, in the order it did it (a level written, or taken away), the ones it gave an edge to (edges do not carry), and how
        // many levels stand AFTER it. NOT a copy of the whole map: a file that names two thousand widgets and then has twenty thousand lines of something else held forty
        // million map nodes before the budget could be looked at. The materialising loop applies the writes to the one map it carries.
        struct WidgetWrite {
            WidgetName name;
            bool gone;
            uint32_t bits;
        };
        std::vector<WidgetWrite> widgetWrites;
        std::set<WidgetName> widgetEdges;
        uint64_t widgetCount{0};
    };
    std::vector<PendingTick> pending;
    uint64_t previousTickIndex = 0;
    bool sawAnyTick = false;

    while (std::getline(in, rawLine)) {
        ++lineNumber;

        // A file written on Windows and read on Linux, or the reverse. Cheaper
        // to tolerate here than to explain in a bug report.
        if (!rawLine.empty() && rawLine.back() == '\r') rawLine.pop_back();
        if (rawLine.empty()) continue;

        std::istringstream line(rawLine);
        std::string keyword;
        line >> keyword;

        if (!sawMagic) {
            if (keyword != kMagic) {
                return fail(lineNumber, "not a replay file - expected '" + std::string(kMagic) +
                                            "', got '" + keyword + "'");
            }
            int version = 0;
            if (!(line >> version)) return fail(lineNumber, "the magic line carries no version");
            if (version < kOldestReadableVersion || version > kNewestVersion) {
                return fail(lineNumber, "this is a version " + std::to_string(version) +
                                            " replay and this build reads versions " +
                                            std::to_string(kOldestReadableVersion) + " to " +
                                            std::to_string(kNewestVersion));
            }
            fileVersion = version;
            sawMagic = true;
            continue;
        }

        if (sawEnd) return fail(lineNumber, "'" + keyword + "' appears after the end marker");

        if (keyword == "t") {
            startedTicks = true;

            std::string indexToken;
            if (!(line >> indexToken)) return fail(lineNumber, "a tick line needs a tick number");
            uint64_t tickIndex = 0;
            if (!parseIndex(indexToken, tickIndex)) {
                return fail(lineNumber, "'" + indexToken + "' is not a tick number");
            }

            // Ascending and unique. Out of order would mean the levels carried
            // forward are the wrong ones, silently.
            if (sawAnyTick && tickIndex <= previousTickIndex) {
                return fail(lineNumber, "tick " + std::to_string(tickIndex) +
                                            " does not come after tick " +
                                            std::to_string(previousTickIndex));
            }
            previousTickIndex = tickIndex;
            sawAnyTick = true;

            PendingTick entry;
            entry.index = tickIndex;
            bool sawWidgets = false;

            std::string segment;
            while (line >> segment) {
                std::string value;
                if (!(line >> value)) {
                    return fail(lineNumber, "'" + segment + "' has no value");
                }

                if (segment == "down") {
                    if (!splitList(value, currentDown)) {
                        return fail(lineNumber, "'" + value + "' is not a list of actions");
                    }
                    for (const uint64_t index : currentDown) {
                        if (index >= actionNames.size()) {
                            return fail(lineNumber, "action " + std::to_string(index) +
                                                        " is past the end of the action list");
                        }
                    }
                } else if (segment == "axis") {
                    // "0=3f800000,1=00000000"
                    size_t start = 0;
                    while (start <= value.size()) {
                        const size_t comma = value.find(',', start);
                        const std::string piece = value.substr(
                            start, comma == std::string::npos ? std::string::npos : comma - start);
                        const size_t equals = piece.find('=');
                        if (equals == std::string::npos) {
                            return fail(lineNumber, "'" + piece + "' is not an axis assignment");
                        }
                        uint64_t axisIdx = 0;
                        uint64_t bits = 0;
                        if (!parseIndex(piece.substr(0, equals), axisIdx) ||
                            !parseHex(piece.substr(equals + 1), 8, bits)) {
                            return fail(lineNumber, "'" + piece + "' is not an axis assignment");
                        }
                        if (axisIdx >= axisNames.size()) {
                            return fail(lineNumber, "axis " + std::to_string(axisIdx) +
                                                        " is past the end of the axis list");
                        }
                        currentAxis[axisIdx] = static_cast<uint32_t>(bits);
                        if (comma == std::string::npos) break;
                        start = comma + 1;
                    }
                } else if (segment == "press" || segment == "rel") {
                    std::vector<uint64_t> list;
                    if (!splitList(value, list)) {
                        return fail(lineNumber, "'" + value + "' is not a list of actions");
                    }
                    for (const uint64_t index : list) {
                        if (index >= actionNames.size()) {
                            return fail(lineNumber, "action " + std::to_string(index) +
                                                        " is past the end of the action list");
                        }
                    }
                    if (segment == "press") entry.pressed = std::move(list);
                    else entry.released = std::move(list);
                } else if (segment == "click") {
                    if (!splitList(value, entry.clicked)) {
                        return fail(lineNumber, "'" + value + "' is not a list of click keys");
                    }
                    // Every entry becomes a KEY, strictly: a corrupt entry read as a click
                    // on some other button would put the divergence far from the line.
                    for (uint64_t& entryValue : entry.clicked) {
                        if (fileVersion < 3) {
                            // A raw index, as every file before this one wrote it.
                            if (entryValue > std::numeric_limits<uint32_t>::max()) {
                                return fail(lineNumber, "'" + std::to_string(entryValue) +
                                                            "' is not a button index");
                            }
                            entryValue |= UIInput::kIndexKeyFlag;
                        } else if (!isIndexKey(entryValue) &&
                                   (entryValue == 0 || entryValue > EntityIds::kMax)) {
                            return fail(lineNumber, "'" + std::to_string(entryValue) +
                                                        "' is neither an entity id nor a button index key");
                        }
                    }
                } else if (segment == "mouse") {
                    const size_t comma = value.find(',');
                    uint64_t x = 0;
                    uint64_t y = 0;
                    if (comma == std::string::npos ||
                        !parseHex(value.substr(0, comma), 8, x) ||
                        !parseHex(value.substr(comma + 1), 8, y)) {
                        return fail(lineNumber, "'" + value + "' is not a mouse delta");
                    }
                    entry.mouse = glm::vec2(floatFrom(static_cast<uint32_t>(x)),
                                            floatFrom(static_cast<uint32_t>(y)));
                } else if (segment == "scroll") {
                    uint64_t bits = 0;
                    if (!parseHex(value, 8, bits)) {
                        return fail(lineNumber, "'" + value + "' is not a wheel movement");
                    }
                    entry.scroll = floatFrom(static_cast<uint32_t>(bits));
                } else if (segment == "pointer") {
                    const size_t comma = value.find(',');
                    uint64_t x = 0;
                    uint64_t y = 0;
                    if (comma == std::string::npos ||
                        !parseHex(value.substr(0, comma), 8, x) ||
                        !parseHex(value.substr(comma + 1), 8, y)) {
                        return fail(lineNumber, "'" + value + "' is not a pointer position");
                    }
                    currentPointer = glm::vec2(floatFrom(static_cast<uint32_t>(x)),
                                               floatFrom(static_cast<uint32_t>(y)));
                } else if (segment == "view") {
                    if (value == "-") {
                        currentHasViewport = false;
                        currentViewportMin = glm::vec2(0.0f);
                        currentViewportSize = glm::vec2(0.0f);
                        currentPointerOverGame = false;
                    } else {
                        std::string fields[5];
                        size_t count = 0;
                        size_t at = 0;
                        while (count < 5) {
                            const size_t comma = value.find(',', at);
                            fields[count++] = value.substr(
                                at, comma == std::string::npos ? std::string::npos : comma - at);
                            if (comma == std::string::npos) break;
                            at = comma + 1;
                            if (count == 5) {
                                return fail(lineNumber, "'" + value + "' is not a viewport");
                            }
                        }
                        if (count != 5) {
                            return fail(lineNumber, "'" + value + "' is not a viewport");
                        }
                        uint64_t bits[4] = {0, 0, 0, 0};
                        for (int i = 0; i < 4; ++i) {
                            if (!parseHex(fields[static_cast<size_t>(i)], 8, bits[i])) {
                                return fail(lineNumber, "'" + value + "' is not a viewport");
                            }
                        }
                        if (fields[4] != "0" && fields[4] != "1") {
                            return fail(lineNumber,
                                        "'" + fields[4] + "' is not whether the pointer was over "
                                        "the game");
                        }
                        currentHasViewport = true;
                        currentViewportMin = glm::vec2(floatFrom(static_cast<uint32_t>(bits[0])),
                                                       floatFrom(static_cast<uint32_t>(bits[1])));
                        currentViewportSize = glm::vec2(floatFrom(static_cast<uint32_t>(bits[2])),
                                                        floatFrom(static_cast<uint32_t>(bits[3])));
                        currentPointerOverGame = fields[4] == "1";
                    }
                } else if (segment == "uiv") {
                    // Widget values: "t12=00000001*,s12=3f000000,t9=-" - a kind letter, the widget's key in decimal, '=', the level in hex, an optional '*' for the tick's edge,
                    // or '-' for a widget that is gone. Version 3 only, gated on what the FILE declared, as `seed` is.
                    if (fileVersion < 3) {
                        return fail(lineNumber, "a 'uiv' segment belongs to version 3 and this file says version " +
                                                    std::to_string(fileVersion));
                    }
                    if (sawWidgets) return fail(lineNumber, "a second 'uiv' segment on one tick line");
                    sawWidgets = true;

                    std::set<WidgetName> named;
                    size_t start = 0;
                    while (start <= value.size()) {
                        const size_t comma = value.find(',', start);
                        const std::string piece = value.substr(
                            start, comma == std::string::npos ? std::string::npos : comma - start);
                        start = comma == std::string::npos ? value.size() + 1 : comma + 1;

                        const size_t equals = piece.find('=');
                        if (equals == std::string::npos || equals == 0 || equals + 1 == piece.size()) {
                            return fail(lineNumber, "'" + piece + "' is not a widget value");
                        }
                        const std::string who = piece.substr(0, equals);
                        std::string what = piece.substr(equals + 1);

                        if (who[0] != 't' && who[0] != 's') {
                            return fail(lineNumber, "'" + piece + "' does not name a toggle (t) or a slider (s)");
                        }
                        const int kind = who[0] == 's' ? 1 : 0;
                        uint64_t key = 0;
                        if (!parseIndex(who.substr(1), key) ||
                            !(isIndexKey(key) || (key != 0 && key <= EntityIds::kMax))) {
                            return fail(lineNumber, "'" + who.substr(1) + "' is neither an entity id nor a button index key");
                        }
                        const WidgetName name{kind, key};
                        if (!named.insert(name).second) {
                            return fail(lineNumber, "'" + who + "' is named twice in one tick");
                        }

                        if (what == "-" || what == "-*") {
                            if (what == "-*") return fail(lineNumber, "'" + piece + "': a widget that is gone has no edge");
                            if (currentWidgets.erase(name) == 0) {
                                return fail(lineNumber, "'" + piece + "': that widget never had a value to take away");
                            }
                            entry.widgetWrites.push_back({name, true, 0u});
                            continue;
                        }

                        bool edge = false;
                        if (what.back() == '*') {
                            edge = true;
                            what.pop_back();
                        }
                        uint64_t bits = 0;
                        if (!parseHex(what, 8, bits)) {
                            return fail(lineNumber, "'" + piece + "' is not a widget value");
                        }
                        if (kind == 0 && bits > 1) {
                            return fail(lineNumber, "'" + piece + "': a toggle's level is 0 or 1");
                        }
                        currentWidgets[name] = static_cast<uint32_t>(bits);
                        entry.widgetWrites.push_back({name, false, static_cast<uint32_t>(bits)});
                        if (edge) entry.widgetEdges.insert(name);
                    }
                } else if (segment == "touch") {
                    if (!parseContacts(value, entry.contacts)) {
                        return fail(lineNumber, "'" + value + "' is not a list of contacts");
                    }
                } else if (segment == "pads") {
                    // The pad slots that were connected: gated on the version the FILE declared, like `seed`, because
                    // a file whose magic line says it predates the key cannot carry it. Strict hex, and no bit past
                    // the four slots.
                    if (fileVersion < 3) {
                        return fail(lineNumber, "a 'pads' segment belongs to version 3 and this file says version " +
                                                    std::to_string(fileVersion));
                    }
                    uint64_t mask = 0;
                    if (!parseHex(value, 8, mask) || mask >= (uint64_t{1} << Pad::kMaxPads)) {
                        return fail(lineNumber, "'" + value + "' is not a mask of the " + std::to_string(Pad::kMaxPads) +
                                                    " pad slots");
                    }
                    currentPads = static_cast<uint32_t>(mask);
                } else {
                    return fail(lineNumber, "'" + segment + "' is not something a tick carries");
                }
            }

            entry.down = currentDown;
            entry.axes = currentAxis;
            entry.pointer = currentPointer;
            entry.hasViewport = currentHasViewport;
            entry.viewportMin = currentViewportMin;
            entry.viewportSize = currentViewportSize;
            entry.pointerOverGame = currentPointerOverGame;
            entry.pads = currentPads;
            entry.widgetCount = currentWidgets.size();
            pending.push_back(std::move(entry));
            continue;
        }

        // Everything below is a header keyword, and a header keyword after the
        // ticks have started is a file somebody has edited into a shape the
        // reader would otherwise interpret half-correctly: an action added
        // after tick 40 would renumber nothing and index everything wrongly.
        if (startedTicks && keyword != "end") {
            return fail(lineNumber, "'" + keyword + "' cannot appear after the first tick");
        }

        if (keyword == "scene") {
            std::getline(line, recording.scenePath);
            if (!recording.scenePath.empty() && recording.scenePath.front() == ' ') {
                recording.scenePath.erase(0, 1);
            }
        } else if (keyword == "step") {
            std::string token;
            uint64_t bits = 0;
            if (!(line >> token) || !parseHex(token, 8, bits)) {
                return fail(lineNumber, "the tick step must be eight hex digits");
            }
            recording.fixedDelta = floatFrom(static_cast<uint32_t>(bits));
            if (!(recording.fixedDelta > 0.0f) || recording.fixedDelta > 1.0f) {
                return fail(lineNumber, "a tick step of " + std::to_string(recording.fixedDelta) +
                                            " seconds is not a step");
            }
        } else if (keyword == "seed") {
            // The run seed: sixteen hex digits, once, and only in a file whose magic line says it knows the
            // key. Gated on the version the FILE declared, not on what this build would write.
            if (fileVersion < 3) {
                return fail(lineNumber, "a 'seed' line belongs to version 3 and this file says version " +
                                            std::to_string(fileVersion));
            }
            if (sawSeed) return fail(lineNumber, "a second 'seed' line: the run has one seed");
            std::string token;
            std::string extra;
            uint64_t value = 0;
            if (!(line >> token) || token.size() != 16 || !parseHex(token, 16, value) || (line >> extra)) {
                return fail(lineNumber, "the run seed must be sixteen hex digits");
            }
            recording.hasSeed = true;
            recording.seed = value;
            sawSeed = true;
        } else if (keyword == "data") {
            // A data asset the run computed with (HU16): `data <16 hex> <path>`, one a file, a version 3 key.
            if (fileVersion < 3) {
                return fail(lineNumber, "a 'data' line belongs to version 3 and this file says version " + std::to_string(fileVersion));
            }
            std::string token;
            uint64_t value = 0;
            if (!(line >> token) || token.size() != 16 || !parseHex(token, 16, value)) {
                return fail(lineNumber, "a data line is sixteen hex digits and a path");
            }
            std::string path;
            std::getline(line, path);
            if (!path.empty() && path.front() == ' ') path.erase(0, 1);
            if (path.find_first_not_of(" \t") == std::string::npos) return fail(lineNumber, "a data line needs a path after its hash");
            if (!dataPaths.insert(path).second) return fail(lineNumber, "'" + path + "' is listed twice");
            recording.dataAssets.push_back(ReplayDataAsset{path, value});
        } else if (keyword == "toggle") {
            // An action that was a switch (HU10): `toggle <name>`, once each, a version 3 key.
            if (fileVersion < 3) {
                return fail(lineNumber, "a 'toggle' line belongs to version 3 and this file says version " + std::to_string(fileVersion));
            }
            std::string name;
            std::getline(line, name);
            if (!name.empty() && name.front() == ' ') name.erase(0, 1);
            if (name.find_first_not_of(" \t") == std::string::npos) return fail(lineNumber, "a toggle needs an action name");
            if (std::find(recording.toggleActions.begin(), recording.toggleActions.end(), name) != recording.toggleActions.end()) {
                return fail(lineNumber, "'" + name + "' is listed twice");
            }
            recording.toggleActions.push_back(name);
        } else if (keyword == "ticks") {
            std::string token;
            if (!(line >> token) || !parseIndex(token, declaredTicks)) {
                return fail(lineNumber, "the tick count must be a whole number");
            }
            if (declaredTicks > kMaxRecordedTicks) {
                return fail(lineNumber, "a replay of " + std::to_string(declaredTicks) +
                                            " ticks is more than the " +
                                            std::to_string(kMaxRecordedTicks) +
                                            " this reads - the count is not believed");
            }
            sawTickCount = true;
        } else if (keyword == "action") {
            std::string name;
            std::getline(line, name);
            if (!name.empty() && name.front() == ' ') name.erase(0, 1);
            if (name.empty()) return fail(lineNumber, "an action needs a name");
            actionNames.push_back(name);
        } else if (keyword == "axis") {
            std::string name;
            std::getline(line, name);
            if (!name.empty() && name.front() == ' ') name.erase(0, 1);
            if (name.empty()) return fail(lineNumber, "an axis needs a name");
            axisNames.push_back(name);
        } else if (keyword == "load") {
            // A scene load the run applied (S19): `load <tick> <replace|switch|new> [<path>]`, the tick the RUN's, the path the rest of the line,
            // and only in a file whose magic line says it knows the key (gated on the version the FILE declared, as `seed` is). The ticks do not
            // go backwards, and a load may share a tick with another (a script asking twice in one frame is two applied loads).
            if (fileVersion < 3) {
                return fail(lineNumber, "a 'load' line belongs to version 3 and this file says version " + std::to_string(fileVersion));
            }
            std::string tickToken;
            std::string modeToken;
            uint64_t tick = 0;
            if (!(line >> tickToken >> modeToken) || !parseIndex(tickToken, tick)) {
                return fail(lineNumber, "a load is a tick, a mode (replace, switch or new) and a path");
            }
            std::string path;
            std::getline(line, path);
            if (!path.empty() && path.front() == ' ') path.erase(0, 1);
            ReplaySceneLoad load{tick, LoadMode::Replace, false, path};
            if (modeToken == "additive") {
                // X4: `load <tick> additive <id> <path>`: the scene id is the first word of what is left, the path the rest of the line.
                std::istringstream rest(path);
                std::string idToken;
                uint64_t id = 0;
                if (!(rest >> idToken) || !parseIndex(idToken, id) || id == 0 || id > 0xFFFFFFFFull) {
                    return fail(lineNumber, "an additive load names the scene id it was loaded as (1 or more) and then a path");
                }
                std::string scenePath;
                std::getline(rest, scenePath);
                if (!scenePath.empty() && scenePath.front() == ' ') scenePath.erase(0, 1);
                if (scenePath.find_first_not_of(" \t") == std::string::npos) return fail(lineNumber, "an additive load needs the path of the scene it opened");
                load.op = ReplaySceneLoad::Op::Additive;
                load.sceneId = static_cast<uint32_t>(id);
                load.path = scenePath;
            } else if (modeToken == "new") {
                if (!path.empty()) return fail(lineNumber, "a new scene names no path");
                load.isNew = true;
            } else if (modeToken == "replace" || modeToken == "switch") {
                // A path of nothing but blanks is no path: `load 5 switch   ` is a mode and some spaces, and a writer never makes one (pathTheFileCanCarry).
                if (path.find_first_not_of(" \t") == std::string::npos) return fail(lineNumber, "a load needs the path of the scene it opened");
                if (modeToken == "switch") load.mode = LoadMode::Switch;
            } else {
                return fail(lineNumber, "'" + modeToken + "' is not a load mode (replace, switch, new or additive)");
            }
            if (!recording.sceneLoads.empty() && tick < recording.sceneLoads.back().tick) {
                return fail(lineNumber, "a load at tick " + std::to_string(tick) + " follows one at tick " +
                                            std::to_string(recording.sceneLoads.back().tick) + ": the loads are in order");
            }
            recording.sceneLoads.push_back(std::move(load));
        } else if (keyword == "unload") {
            // X4: `unload <tick> <id>`, the removal of an additive scene, a line of the same list as `load` and held to the same rules.
            if (fileVersion < 3) {
                return fail(lineNumber, "an 'unload' line belongs to version 3 and this file says version " + std::to_string(fileVersion));
            }
            std::string tickToken;
            std::string idToken;
            std::string extra;
            uint64_t tick = 0;
            uint64_t id = 0;
            if (!(line >> tickToken >> idToken) || (line >> extra) || !parseIndex(tickToken, tick) || !parseIndex(idToken, id) || id == 0 || id > 0xFFFFFFFFull) {
                return fail(lineNumber, "an unload is a tick and the scene id (1 or more) it removed");
            }
            if (!recording.sceneLoads.empty() && tick < recording.sceneLoads.back().tick) {
                return fail(lineNumber, "an unload at tick " + std::to_string(tick) + " follows a line at tick " +
                                            std::to_string(recording.sceneLoads.back().tick) + ": the loads are in order");
            }
            ReplaySceneLoad unload;
            unload.tick = tick;
            unload.op = ReplaySceneLoad::Op::Unload;
            unload.sceneId = static_cast<uint32_t>(id);
            recording.sceneLoads.push_back(std::move(unload));
        } else if (keyword == "checkpoint") {
            std::string tickToken;
            std::string hashToken;
            uint64_t tick = 0;
            uint64_t hash = 0;
            if (!(line >> tickToken >> hashToken) || !parseIndex(tickToken, tick) ||
                !parseHex(hashToken, 16, hash)) {
                return fail(lineNumber, "a checkpoint is a tick and sixteen hex digits");
            }
            recording.checkpoints.push_back(ReplayCheckpoint{tick, hash});
        } else if (keyword == "end") {
            std::string token;
            uint64_t declaredEnd = 0;
            if (!(line >> token) || !parseIndex(token, declaredEnd)) {
                return fail(lineNumber, "the end marker must carry the tick count");
            }
            if (!sawTickCount) return fail(lineNumber, "the header never declared a tick count");
            if (declaredEnd != declaredTicks) {
                return fail(lineNumber, "the file ends saying " + std::to_string(declaredEnd) +
                                            " ticks and began saying " +
                                            std::to_string(declaredTicks));
            }
            sawEnd = true;
        } else {
            return fail(lineNumber, "'" + keyword + "' is not part of a replay file");
        }
    }

    if (!sawMagic) return fail(lineNumber, "the file is empty");

    // THE TRUNCATION CHECK, and the reason the count is written twice.
    //
    // Delta encoding makes a half file syntactically perfect: the reader would
    // carry the last levels forward, hand back exactly the number of ticks the
    // header promised, and report success on half a session. Nothing about the
    // data can reveal that, so the file has to say where it ends.
    if (!sawEnd) {
        return fail(lineNumber, "the file stops without an end marker, so it is truncated");
    }
    if (sawAnyTick && previousTickIndex >= declaredTicks) {
        return fail(lineNumber, "tick " + std::to_string(previousTickIndex) +
                                    " is past the declared count of " +
                                    std::to_string(declaredTicks));
    }
    for (const ReplayCheckpoint& point : recording.checkpoints) {
        if (declaredTicks == 0 ? point.tick != 0 : point.tick > declaredTicks) {
            return fail(lineNumber, "a checkpoint names tick " + std::to_string(point.tick) +
                                        ", which the run never reached");
        }
    }
    // A load applied after the last tick ran is at the declared count (the checkpoint's own convention); one past it is a run that was
    // never made.
    for (const ReplaySceneLoad& load : recording.sceneLoads) {
        if (load.tick > declaredTicks) {
            return fail(lineNumber, std::string(load.op == ReplaySceneLoad::Op::Unload ? "an unload" : "a load") + " names tick " + std::to_string(load.tick) + ", which the run never reached");
        }
    }

    // THE BUDGET OF WIDGET LEVELS, before anything is built. A level is carried into every tick after the line that wrote it, so the tick array below holds one UiValue per
    // widget per tick and the file names the widgets and declares the ticks, each for a few bytes: two thousand widgets over the four million ticks the cap above allows were
    // a hundred and thirty gigabytes of a sixty-kilobyte file. What a line carries lasts until the next line (or the end), and the sum cannot overflow: it is at most the
    // widgets a file can name times the ticks it can declare.
    uint64_t widgetLevels = 0;
    for (size_t i = 0; i < pending.size(); ++i) {
        const uint64_t until = i + 1 < pending.size() ? pending[i + 1].index : declaredTicks;
        widgetLevels += pending[i].widgetCount * (until - pending[i].index);
    }
    if (widgetLevels > maxWidgetLevels) {
        return fail(lineNumber, "the widgets this file names are carried into " + std::to_string(widgetLevels) + " (widget, tick) levels, which is more than the " +
                                    std::to_string(maxWidgetLevels) + " this reads - it asks for more memory than a session this long could have used");
    }

    // Materialise. Levels carry forward across the ticks that wrote no line;
    // edges do not, which is what stops one keypress becoming a hundred.
    recording.ticks.assign(static_cast<size_t>(declaredTicks), Input::TickInput{});

    std::vector<uint64_t> down;
    std::unordered_map<uint64_t, uint32_t> axes;
    glm::vec2 pointer{0.0f};
    bool hasViewport = false;
    glm::vec2 viewportMin{0.0f};
    glm::vec2 viewportSize{0.0f};
    bool pointerOverGame = false;
    uint32_t pads = 0;
    std::map<WidgetName, uint32_t> widgets;
    size_t next = 0;

    for (uint64_t index = 0; index < declaredTicks; ++index) {
        const PendingTick* line = nullptr;
        if (next < pending.size() && pending[next].index == index) {
            line = &pending[next];
            down = line->down;
            axes = line->axes;
            pointer = line->pointer;
            hasViewport = line->hasViewport;
            viewportMin = line->viewportMin;
            viewportSize = line->viewportSize;
            pointerOverGame = line->pointerOverGame;
            pads = line->pads;
            for (const PendingTick::WidgetWrite& write : line->widgetWrites) {
                if (write.gone) widgets.erase(write.name);
                else widgets[write.name] = write.bits;
            }
            ++next;
        }

        Input::TickInput& tick = recording.ticks[static_cast<size_t>(index)];
        tick.down = namesOf(down, actionNames);

        // Carried across the ticks that wrote no line, like the levels above
        // and unlike the contacts below, which are an edge in every sense that
        // matters: a tick with no touch line had no touches.
        tick.mousePosition = pointer;
        tick.hasViewport = hasViewport;
        tick.viewportMin = viewportMin;
        tick.viewportSize = viewportSize;
        tick.pointerOverGame = pointerOverGame;
        tick.padMask = pads;

        // The widget levels carry like the pointer's; the edge belongs to the tick that wrote it, as a click does.
        tick.uiValues.reserve(widgets.size());
        for (const auto& [name, bits] : widgets) {
            Input::UiValue value;
            value.key = name.second;
            value.bits = bits;
            value.slider = name.first == 1;
            value.changed = line != nullptr && line->widgetEdges.count(name) != 0;
            tick.uiValues.push_back(value);
        }

        tick.axes.reserve(axes.size());
        for (size_t axisIdx = 0; axisIdx < axisNames.size(); ++axisIdx) {
            const auto found = axes.find(axisIdx);
            if (found == axes.end()) continue;
            tick.axes.emplace_back(axisNames[axisIdx], floatFrom(found->second));
        }

        if (line) {
            tick.pressed = namesOf(line->pressed, actionNames);
            tick.released = namesOf(line->released, actionNames);
            tick.clicked = line->clicked;
            tick.mouseDelta = line->mouse;
            tick.scroll = line->scroll;
            tick.contacts = line->contacts;
        }
    }

    return recording;
}

const ReplayCheckpoint* InputRecording::CheckpointAt(uint64_t tick) const {
    for (const ReplayCheckpoint& point : checkpoints) {
        if (point.tick == tick) return &point;
        if (point.tick > tick) break;   // ascending, so there will not be one
    }
    return nullptr;
}

InputRecording InputRecording::Load(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        InputRecording recording;
        recording.ok = false;
        recording.error = "Could not open " + path + " (nothing was replayed).";
        return recording;
    }

    std::ostringstream contents;
    contents << file.rdbuf();
    return Parse(contents.str(), path);
}

bool InputRecording::Save(const InputRecording& recording, const std::string& path,
                          std::string& error) {
    // Same shape as SceneSerializer's: ofstream will not create the parent
    // directory, and a recording written to a path somebody chose is exactly
    // where that bites.
    const std::filesystem::path target(path);
    if (target.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(target.parent_path(), ec);
        if (ec) {
            error = "Could not create " + target.parent_path().string() + ": " + ec.message();
            return false;
        }
    }

    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) {
        error = "Failed to open " + path + " for writing.";
        return false;
    }

    file << Write(recording);
    file.flush();
    if (!file) {
        error = "Write error while saving " + path + ".";
        return false;
    }
    return true;
}

} // namespace Supersonic
