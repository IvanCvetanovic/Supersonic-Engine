#include "core/SaveGame.hpp"

#include "core/AssetVersion.hpp"
#include "core/Components.hpp"
#include "core/EntityListCodec.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/JsonWriter.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptPluginApi.h"
#include "core/SimulationClock.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <new>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace Supersonic::SaveGame {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxDepth = 64;                       // the parser's own cap on nesting
constexpr std::uint64_t kListFallbackBytes = 1024 * 1024;   // a slot whose head said nothing is read whole only up to this

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string kib(std::uint64_t bytes) { return std::to_string(bytes / 1024) + " KiB"; }

// [A-Za-z0-9 ._-], by the ASCII table and not by the locale's idea of a letter.
bool nameCharacter(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '_' || c == '-'; }

// The text cut to at most `limit` bytes, never in the middle of a character, and as valid UTF-8 as the writer would make it.
std::string capText(const std::string& text, std::size_t limit, bool* cut = nullptr) {
    const std::string clean = Json::detail::CleanUtf8(text);
    if (clean.size() <= limit) return clean;
    if (cut != nullptr) *cut = true;
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(clean[end]) & 0xC0u) == 0x80u) --end;
    return clean.substr(0, end);
}

void addWarning(std::string& into, const std::string& what) {
    if (!into.empty()) into += "; ";
    into += what;
}

// ---- structure -----------------------------------------------------------------------------------------------------------------------

struct Scan {
    bool ok = false;
    std::uint64_t values = 0;
    std::string error;
};

// A string-aware pass over the text before anything is parsed: the brackets balance and are not nested past what the parser takes, and the document does not hold more values than a
// tree of them can be afforded. The count is by structure (every member, every element after the first, every container), so it is within the number of arrays of the real count;
// it is what stops a hostile 32 MiB array of ones from asking for 600 MB.
Scan scanStructure(const std::string& text) {
    Scan scan;
    if (text.empty()) {
        scan.error = "it is empty";
        return scan;
    }
    std::vector<char> stack;
    stack.reserve(kMaxDepth + 1);
    bool inString = false;
    bool escaped = false;
    for (const char c : text) {
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
            continue;
        }
        switch (c) {
            case '"':
                inString = true;
                break;
            case '{':
            case '[':
                if (stack.size() >= kMaxDepth) {
                    scan.error = "it is nested deeper than " + std::to_string(kMaxDepth) + " levels";
                    return scan;
                }
                stack.push_back(c);
                ++scan.values;
                break;
            case '}':
            case ']':
                if (stack.empty() || stack.back() != (c == '}' ? '{' : '[')) {
                    scan.error = "its brackets do not match";
                    return scan;
                }
                stack.pop_back();
                break;
            case ':':
                ++scan.values;
                break;
            case ',':
                if (!stack.empty() && stack.back() == '[') ++scan.values;
                break;
            default:
                break;
        }
    }
    if (inString) {
        scan.error = "a string is never closed";
        return scan;
    }
    if (!stack.empty()) {
        scan.error = std::to_string(stack.size()) + " bracket(s) are never closed (the file looks cut short)";
        return scan;
    }
    scan.ok = true;
    return scan;
}

char lastNonSpace(const std::string& text) {
    for (std::size_t i = text.size(); i > 0; --i) {
        const char c = text[i - 1];
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') return c;
    }
    return '\0';
}

// Whether a file on disk is worth keeping as a generation: whole in structure, saying Version and Slot at its head, and ending where a slot ends. A cheap look and not a parse: a file
// that fails it is not rotated (it must not push a good generation out), one that passes it may still be unreadable and Read says so.
bool looksWhole(const std::string& text) {
    if (text.empty() || lastNonSpace(text) != '}') return false;
    const std::string head = text.substr(0, static_cast<std::size_t>(std::min<std::uint64_t>(text.size(), kHeadBytes)));
    if (head.find("\"Version\"") == std::string::npos || head.find("\"Slot\"") == std::string::npos) return false;
    // Whole in structure, and not past what Read parses: a slot Read refuses for its value count is not worth a generation.
    const Scan scan = scanStructure(text);
    return scan.ok && scan.values <= kMaxValues;
}

// ---- the metadata a slot says about itself ----------------------------------------------------------------------------------------------

// Fills `info` from the Slot object of an envelope: every member is optional, a wrong type or a number out of range is the default, each saying so in `warnings`.
void readSlotInfo(const Json::Value& slot, SlotInfo& info, std::vector<std::string>& warnings, const std::string& label) {
    const auto text = [&](const char* member, std::size_t limit, std::string& into) {
        if (!slot.Has(member)) return;
        const Json::Value& value = slot[member];
        if (!value.IsString()) {
            warnings.push_back(label + ": Slot." + member + " is not a string and is ignored");
            return;
        }
        bool cut = false;
        into = capText(value.AsString(), limit, &cut);
        if (cut) warnings.push_back(label + ": Slot." + member + " is longer than " + std::to_string(limit) + " bytes and was cut");
    };
    const auto number = [&](const char* member, double& into) {
        if (!slot.Has(member)) return;
        const Json::Value& value = slot[member];
        if (!value.IsNumber() || !std::isfinite(value.AsNumber()) || value.AsNumber() < 0.0) {
            warnings.push_back(label + ": Slot." + member + " is not a finite number of at least 0 and is read as 0");
            return;
        }
        into = value.AsNumber();
    };
    text("Name", kMaxDisplayNameBytes, info.name);
    text("Scene", kMaxSceneBytes, info.scene);
    text("EngineVersion", kMaxEngineVersionBytes, info.engineVersion);
    number("PlayTime", info.playTime);
    number("SavedAt", info.savedAt);
}

// The envelope's Version as a number a build can compare, or false with why.
bool readVersion(const Json::Value& root, double& version, std::string& why) {
    if (!root.Has("Version") || !root["Version"].IsNumber()) {
        why = "it has no Version number";
        return false;
    }
    version = root["Version"].AsNumber();
    if (!std::isfinite(version) || version < 1.0 || version != std::floor(version)) {
        why = "its Version is not a whole number from 1";
        return false;
    }
    return true;
}

int versionForSentence(double version) { return version >= 2147483647.0 ? std::numeric_limits<int>::max() : static_cast<int>(version); }

// ---- files ---------------------------------------------------------------------------------------------------------------------------

bool present(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type() != fs::file_type::not_found;
}

bool renameReplace(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec;
#if defined(_WIN32)
    // A file a scanner or an indexer has open cannot be replaced for the moment it holds it.
    for (int attempt = 0; attempt < 6; ++attempt) {
        ec.clear();
        fs::rename(from, to, ec);
        if (!ec) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20 * (attempt + 1)));
    }
#else
    fs::rename(from, to, ec);
    if (!ec) return true;
#endif
    error = ec.message();
    return false;
}

// The names a slot's files can have: the generations, and the spare one the oldest is moved to while a save is in flight.
constexpr int kGenerationNames = kMaxGenerations + 1;

int generationsOnDisk(const fs::path& primary) {
    int count = 0;
    for (int g = 0; g < kMaxGenerations; ++g) {
        if (present(GenerationPath(primary, g))) ++count;
    }
    return count;
}

// A sentence about a slot file that has no state of its own.
std::string about(const fs::path& file) { return utf8(file); }

} // namespace

// ---- names and places ----------------------------------------------------------------------------------------------------------------

std::string CleanSlotName(const std::string& requested, std::string* why) {
    const auto refuse = [&](const std::string& reason) {
        if (why != nullptr) *why = reason;
        return std::string{};
    };
    std::string name;
    name.reserve(requested.size());
    for (const char c : requested) name += nameCharacter(static_cast<unsigned char>(c)) ? c : '_';
    const auto trim = [](std::string& text) {
        while (!text.empty() && text.front() == ' ') text.erase(text.begin());
        while (!text.empty() && (text.back() == ' ' || text.back() == '.')) text.pop_back();
    };
    trim(name);
    if (name.empty()) return refuse("a slot name needs at least one letter or digit, and '" + capText(requested, 40) + "' has none");
    if (name.front() == '.') name.front() = '_';
    if (name.size() > kMaxSlotNameBytes) {
        name.resize(kMaxSlotNameBytes);
        trim(name);
        if (name.empty()) return refuse("a slot name needs at least one letter or digit");
    }
    std::string guard;
    if (!IsSafeUserRelativePath("saves/" + name + ".sav", &guard)) {
        // A name Windows reserves (CON, NUL, COM1): a prefix makes it an ordinary file.
        const std::string prefixed = "_" + name;
        if (!IsSafeUserRelativePath("saves/" + prefixed + ".sav", nullptr)) return refuse("'" + name + "' is not a name the user-data folder takes: " + guard);
        name = prefixed;
    }
    return name;
}

fs::path SlotFolder(const std::string& application, std::string* why) {
    try {
        return UserDataFile(application, "saves", why);
    } catch (...) {
        if (why != nullptr) *why = "the user-data folder could not be worked out";
        return {};
    }
}

fs::path SlotPath(const fs::path& folder, const std::string& slot, std::string* why) {
    const std::string clean = CleanSlotName(slot, why);
    if (clean.empty()) return {};
    return folder / (clean + ".sav");
}

fs::path GenerationPath(const fs::path& primary, int generation) {
    if (generation <= 0) return primary;
    fs::path path = primary;
    path += generation == 1 ? ".bak" : ".bak" + std::to_string(generation);
    return path;
}

std::string LabelFor(const fs::path& folder, const std::string& slot) {
    const std::string clean = CleanSlotName(slot);
    if (clean.empty()) return {};
    fs::path leaf = folder.filename();
    if (leaf.empty()) leaf = folder.parent_path().filename();
    return utf8(leaf) + "/" + clean + ".sav";
}

double RunSeconds(const entt::registry& registry) {
    const SimulationClock* clock = registry.ctx().find<const SimulationClock>();
    if (clock == nullptr) return 0.0;
    return static_cast<double>(clock->runTick) * static_cast<double>(clock->fixedDelta);
}

// ---- the envelope --------------------------------------------------------------------------------------------------------------------

// The version words a slot of this build says unless the game says its own.
static std::string abiVersion() { return std::to_string(SUPERSONIC_SCRIPT_API_VERSION) + "." + std::to_string(SUPERSONIC_SCRIPT_API_MINOR); }

Composed Compose(const std::string& snapshotText, const SlotInfo& slot, const std::string& slotName, const std::string& runtimeText) {
    Composed composed;
    try {
        Json::Value snapshot;
        std::string parseError;
        if (!Json::Parse(snapshotText, snapshot, parseError)) {
            composed.error = "the snapshot is not JSON: " + parseError;
            return composed;
        }
        if (!snapshot.IsObject() || !snapshot["Entities"].IsArray()) {
            composed.error = "the snapshot has no Entities array";
            return composed;
        }

        bool cut = false;
        std::string name = capText(slot.name.empty() ? slotName : slot.name, kMaxDisplayNameBytes, &cut);
        if (cut) addWarning(composed.warning, "the slot's name was cut to " + std::to_string(kMaxDisplayNameBytes) + " bytes");
        std::string scene = capText(slot.scene, kMaxSceneBytes, &cut);
        if (cut) addWarning(composed.warning, "the scene's path was cut to " + std::to_string(kMaxSceneBytes) + " bytes");
        std::string engineVersion = capText(slot.engineVersion.empty() ? abiVersion() : slot.engineVersion, kMaxEngineVersionBytes, &cut);
        if (cut) addWarning(composed.warning, "the engine version was cut to " + std::to_string(kMaxEngineVersionBytes) + " bytes");
        double playTime = slot.playTime;
        if (!std::isfinite(playTime) || playTime < 0.0) {
            addWarning(composed.warning, "PlayTime was not a finite number of at least 0 and is written as 0");
            playTime = 0.0;
        }
        double savedAt = slot.savedAt;
        if (!std::isfinite(savedAt) || savedAt < 0.0) {
            addWarning(composed.warning, "SavedAt was not a finite number of at least 0 and is written as 0");
            savedAt = 0.0;
        }

        Json::Writer writer(true);
        writer.BeginObject();
        writer.Key("Version").Int(kVersion);
        writer.Key("Slot").BeginObject();
        writer.Key("Name").String(name);
        writer.Key("PlayTime").Number(playTime);
        writer.Key("Scene").String(scene);
        writer.Key("EngineVersion").String(engineVersion);
        writer.Key("SavedAt").Number(savedAt);
        writer.EndObject();
        // The globals live at the top of the file and not inside the snapshot, and only when there is something in them: a slot of a game that never used them is the same bytes as one
        // with the block left out, and reads as having none.
        if (snapshot.Has("Globals")) {
            const Json::Value& globals = snapshot["Globals"];
            if (globals.IsObject() && (!globals["Floats"].AsObject().empty() || !globals["Strings"].AsObject().empty())) writer.Key("Globals").Tree(globals);
        }
        if (!runtimeText.empty()) {
            Json::Value runtime;
            if (!Json::Parse(runtimeText, runtime, parseError) || !runtime.IsObject()) {
                composed.error = "the checkpoint block is not a JSON object: " + parseError;
                return composed;
            }
            writer.Key("Runtime").Tree(runtime);
        }
        writer.Key("Snapshot").BeginObject();
        for (const std::string& key : snapshot.OrderedKeys()) {
            if (key == "Globals") continue;
            writer.Key(key).Tree(snapshot[key]);
        }
        writer.EndObject();
        writer.EndObject();
        if (!writer.Ok()) {
            composed.error = "the slot could not be written: " + writer.Error();
            return composed;
        }
        composed.text = writer.Take();
        composed.text += '\n';
        composed.ok = true;
    } catch (const std::exception& e) {
        composed.ok = false;
        composed.error = std::string("the slot could not be composed: ") + e.what();
    } catch (...) {
        composed.ok = false;
        composed.error = "the slot could not be composed";
    }
    return composed;
}

// ---- the head of a slot ---------------------------------------------------------------------------------------------------------------

namespace {

std::size_t skipSpace(const std::string& text, std::size_t i) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\r' || text[i] == '\t')) ++i;
    return i;
}

// The index just past the JSON value that starts at `i`, or npos when the text ends before the value does.
std::size_t skipValue(const std::string& text, std::size_t i) {
    if (i >= text.size()) return std::string::npos;
    const char first = text[i];
    if (first == '"') {
        for (std::size_t j = i + 1; j < text.size(); ++j) {
            if (text[j] == '\\') {
                ++j;
            } else if (text[j] == '"') {
                return j + 1;
            }
        }
        return std::string::npos;
    }
    if (first == '{' || first == '[') {
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        for (std::size_t j = i; j < text.size(); ++j) {
            const char c = text[j];
            if (inString) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    inString = false;
                }
                continue;
            }
            if (c == '"') {
                inString = true;
            } else if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) return j + 1;
            }
        }
        return std::string::npos;
    }
    std::size_t j = i;
    while (j < text.size() && text[j] != ',' && text[j] != '}' && text[j] != ']' && text[j] != ' ' && text[j] != '\n' && text[j] != '\r' && text[j] != '\t') ++j;
    return j >= text.size() ? std::string::npos : j;
}

struct HeadScan {
    bool found = false;        // Version and Slot were both read
    bool pastHead = false;     // the text ended before they were found
    bool versionKnown = false; // the Version was read, whether or not the Slot was
    std::string error;
    double version = 0.0;
    SlotInfo info;
};

// The Version and the Slot of an envelope, read from the first bytes of it and nothing else: the top-level members in order, each skipped past by its brackets, stopping the moment both
// are in hand. The Snapshot, which is nearly all of the file, is never reached.
HeadScan scanHead(const std::string& head) {
    HeadScan scan;
    bool haveVersion = false;
    bool haveSlot = false;
    // The UTF-8 byte order mark an editor on Windows writes first: the strict parser reads past it, so Read says Ok for a slot that begins with one, and the head must too (List
    // said "does not begin with '{'" for a slot Read loaded).
    std::size_t i = head.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    i = skipSpace(head, i);
    if (i >= head.size() || head[i] != '{') {
        scan.error = "it does not begin with '{', so it is not a save slot";
        return scan;
    }
    ++i;
    for (;;) {
        i = skipSpace(head, i);
        if (i >= head.size()) {
            scan.pastHead = true;
            return scan;
        }
        if (head[i] == '}') break;
        if (head[i] == ',') {
            ++i;
            continue;
        }
        if (head[i] != '"') {
            scan.error = "a member name was expected at byte " + std::to_string(i);
            return scan;
        }
        const std::size_t keyEnd = skipValue(head, i);
        if (keyEnd == std::string::npos) {
            scan.pastHead = true;
            return scan;
        }
        const std::string key = head.substr(i + 1, keyEnd - i - 2);
        i = skipSpace(head, keyEnd);
        if (i >= head.size()) {
            scan.pastHead = true;
            return scan;
        }
        if (head[i] != ':') {
            scan.error = "a ':' was expected after \"" + capText(key, 24) + "\"";
            return scan;
        }
        i = skipSpace(head, i + 1);
        const std::size_t valueEnd = skipValue(head, i);
        if (valueEnd == std::string::npos) {
            scan.pastHead = true;
            return scan;
        }
        if (key == "Version" || key == "Slot") {
            Json::Value value;
            std::string error;
            if (!Json::Parse(head.substr(i, valueEnd - i), value, error)) {
                scan.error = "its " + key + " does not parse: " + error;
                return scan;
            }
            if (key == "Version") {
                std::string why;
                if (!readVersion(Json::Value(Json::Object{{"Version", value}}), scan.version, why)) {
                    scan.error = why;
                    return scan;
                }
                haveVersion = true;
                scan.versionKnown = true;
            } else {
                if (!value.IsObject()) {
                    scan.error = "its Slot is not an object";
                    return scan;
                }
                std::vector<std::string> ignored;
                readSlotInfo(value, scan.info, ignored, "");
                haveSlot = true;
            }
        }
        i = valueEnd;
        if (haveVersion && haveSlot) break;
    }
    if (!haveVersion || !haveSlot) {
        scan.error = std::string("it has no ") + (haveVersion ? "Slot" : "Version") + " member";
        return scan;
    }
    scan.found = true;
    return scan;
}

} // namespace

// ---- write ---------------------------------------------------------------------------------------------------------------------------

WriteResult WriteEnvelope(const fs::path& folder, const std::string& slot, const std::string& envelopeText, const WriteOptions& options) {
    WriteResult result;
    try {
        std::string why;
        const std::string clean = CleanSlotName(slot, &why);
        if (clean.empty()) {
            result.error = "no slot was written: " + why;
            return result;
        }
        result.name = clean;
        result.path = folder / (clean + ".sav");
        int generations = options.generations;
        if (generations < 1 || generations > kMaxGenerations) {
            addWarning(result.warning, "a slot keeps 1 to " + std::to_string(kMaxGenerations) + " generations, and " + std::to_string(options.generations) + " was asked for; " +
                                           std::to_string(std::clamp(generations, 1, kMaxGenerations)) + " is kept");
            generations = std::clamp(generations, 1, kMaxGenerations);
        }
        if (envelopeText.size() > options.maxBytes) {
            result.error = "the slot " + about(result.path) + " would be " + std::to_string(envelopeText.size()) + " bytes, over the limit of " + std::to_string(options.maxBytes) +
                           " bytes for a save slot; it was not written and the old one was left as it was";
            return result;
        }


        // What Read would refuse is not written: a slot of more values than Read parses (kMaxValues) was a save the player could not load, written over the good ones and rotated in.
        // Text that is not whole in structure is left to Read to call damaged, as before.
        const Scan scan = scanStructure(envelopeText);
        if (scan.ok && scan.values > kMaxValues) {
            result.error = "the slot " + about(result.path) + " would hold about " + std::to_string(scan.values) + " values, over the limit of " + std::to_string(kMaxValues) +
                           " values a save slot is read with; it was not written and the old one was left as it was";
            return result;
        }
        if (envelopeText.size() > kMaxSlotBytes) {
            addWarning(result.warning, "the slot " + about(result.path) + " is " + std::to_string(envelopeText.size()) + " bytes, over the " + std::to_string(kMaxSlotBytes) +
                                           " bytes Read accepts by default: a read of it needs ReadOptions::maxBytes (and Restore's RestoreOptions::maxBytes) raised to match");
        }

        // The slot's own file is a file in this folder: a symbolic link there is written THROUGH by UserFile (the file it points at is replaced and the link stays), which puts the
        // temp and the first backup beside the target and every older generation beside the link, so a rotation and a recovery would work on two folders. Refused, with a sentence;
        // a folder that is a link is fine (the slot and every generation are in the one real folder).
        {
            std::error_code linkError;
            if (fs::is_symlink(fs::symlink_status(result.path, linkError))) {
                result.error = "the slot " + about(result.path) + " is a symbolic link, which a save does not write through (its generations would be made beside the link and not beside the file it points at); " +
                               "it was not written. Replace the link with the file, or keep the link on the folder";
                return result;
            }
        }
        // A slot from a newer build is not damaged, and rotating it would push it off the end after a few saves from this one: refused, and left where it is. The envelope's Version is in
        // the head of the file; a newer SNAPSHOT version under the same envelope version is only seen by Read (whoever bumps AssetVersion::kScene bumps the envelope's version too).
        {
            const UserFile::RangeResult head = UserFile::ReadRange(result.path, 0, kHeadBytes);
            if (head.ok() && head.fileSize > 0) {
                const HeadScan existing = scanHead(head.text);
                if (existing.versionKnown && existing.version > static_cast<double>(kVersion)) {
                    result.error = "the slot " + about(result.path) + " was written by a newer build (format version " + std::to_string(versionForSentence(existing.version)) + "; this build reads and writes up to " +
                                   std::to_string(kVersion) + ") and was not overwritten; this save was not made. Save to another slot, or Delete this one first";
                    return result;
                }
            }
        }

        const auto step = [&](const std::string& name) {
            if (options.atStep) options.atStep(name);
        };
        std::string rotationWarning;
        UserFile::WriteOptions write;
        write.keepBackup = generations > 1;
        write.sync = options.sync;
        write.makeDirectories = true;
        write.afterFirstHalf = [&](const fs::path&) { step("temp-half"); };
        write.beforeCommit = [&] { step("commit"); };
        // Every older generation moves up one name, the oldest too: to the SPARE name `.bak<N>`, which no generation holds, so that the oldest save is not written over until the new
        // one is in place and the prune below drops it. Before, the oldest was overwritten by the one before it up front, and a save whose last rename failed had already lost it
        // (and written the primary over the first generation, so three failures left one file three times). A move that was made is remembered and undone when the save does not land.
        std::vector<int> shifted;
        const auto putTheShiftsBack = [&] {
            for (auto it = shifted.rbegin(); it != shifted.rend(); ++it) {
                std::string ignored;
                // g+1 back to g, lowest first: the copy of the primary that took the first generation's name is replaced by the generation that was there.
                renameReplace(GenerationPath(result.path, *it + 1), GenerationPath(result.path, *it), ignored);
            }
            shifted.clear();
        };
        bool firstWasFree = false;
        write.backupIf = [&](const std::string& existing) {
            // A primary that does not look like a slot is not kept and nothing is shifted for it: a cut file must not push the oldest good generation out.
            if (!looksWhole(existing)) return false;
            firstWasFree = !present(GenerationPath(result.path, 1));
            // Only the run of generations from the first name to the first gap moves (a gap is where a save was killed in the middle of a rotation, or where a backup was never made):
            // with no gap among the kept names the run is all of them, and the last of it moves onto the spare name, over a stray generation a killed save left there (which the prune
            // below was going to drop anyway). Oldest first, one rename each: after any of them every generation is where it was or one place older, and none is lost.
            int firstGap = generations;
            for (int g = 1; g < generations; ++g) {
                if (!present(GenerationPath(result.path, g))) {
                    firstGap = g;
                    break;
                }
            }
            for (int g = firstGap - 1; g >= 1; --g) {
                const fs::path from = GenerationPath(result.path, g);
                if (!present(from)) continue;
                step("rotate-" + std::to_string(g) + "-" + std::to_string(g + 1));
                std::string error;
                if (!renameReplace(from, GenerationPath(result.path, g + 1), error)) {
                    putTheShiftsBack();
                    rotationWarning = "the older generations of " + about(result.path) + " could not be moved up (" + error + "); the new save was written without a backup";
                    return false;
                }
                shifted.push_back(g);
            }
            step("rotated");
            return true;
        };

        const UserFile::WriteResult written = UserFile::WriteAtomic(result.path, envelopeText, write);
        if (!written.ok) {
            // The slot was not replaced: the generations are where they were before this save began (the copy of the primary that was made as the first generation is the primary itself,
            // and stays only where there was no generation to put back).
            putTheShiftsBack();
            // A slot with no older generation made one of the primary on the way (the same bytes as the slot): a save that did not land leaves nothing new beside it.
            if (firstWasFree && written.backedUp) {
                std::error_code ignored;
                fs::remove(GenerationPath(result.path, 1), ignored);
            }
            result.error = written.error;
            return result;
        }
        // A save that landed with no backup of the old slot (the copy could not be made) would otherwise leave a gap at the first name and let the prune drop the oldest: put them back.
        if (!written.backedUp) putTheShiftsBack();
        addWarning(result.warning, written.warning);
        addWarning(result.warning, rotationWarning);
        result.rotated = written.backedUp;
        step("committed");

        // A slot that now keeps fewer generations than it did drops the older ones, after the new file is in place and never before; the spare name goes with them.
        for (int g = generations; g < kGenerationNames; ++g) {
            const fs::path old = GenerationPath(result.path, g);
            if (!present(old)) continue;
            std::error_code ec;
            fs::remove(old, ec);
            if (ec) addWarning(result.warning, "the generation " + about(old) + " could not be removed (" + ec.message() + ")");
        }
        step("pruned");
        result.bytes = envelopeText.size();
        result.generations = generationsOnDisk(result.path);
        result.ok = true;
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = std::string("the slot could not be written: ") + e.what();
    } catch (...) {
        result.ok = false;
        result.error = "the slot could not be written";
    }
    return result;
}

namespace {

// A Gameplay slot takes no ragdoll along (HP8), so a ragdolled character is written as Deactivate would leave it, its animator playing as it did before. Put back when the text is made.
class AnimatorsAsIfLetGo {
public:
    explicit AnimatorsAsIfLetGo(entt::registry& registry) : m_registry(registry) {
        const auto* states = std::as_const(registry).storage<RagdollStateComponent>();
        if (states == nullptr || states->empty()) return;
        for (auto [character, state, animator] : registry.view<const RagdollStateComponent, AnimatorComponent>().each()) {
            // A partial or blending one did not stop it.
            if (!state.anchors.empty() || state.blendSeconds > 0.0f || animator.playing == state.wasPlaying) continue;
            m_changed.emplace_back(character, animator.playing);
            animator.playing = state.wasPlaying;
        }
    }
    ~AnimatorsAsIfLetGo() {
        for (const auto& [character, playing] : m_changed) m_registry.get<AnimatorComponent>(character).playing = playing;
    }
    AnimatorsAsIfLetGo(const AnimatorsAsIfLetGo&) = delete;
    AnimatorsAsIfLetGo& operator=(const AnimatorsAsIfLetGo&) = delete;

private:
    entt::registry& m_registry;
    std::vector<std::pair<entt::entity, bool>> m_changed;
};

} // namespace

WriteResult Write(const fs::path& folder, const std::string& slot, entt::registry& registry, const WriteOptions& options) {
    WriteResult result;
    try {
        std::string why;
        const std::string clean = CleanSlotName(slot, &why);
        if (clean.empty()) {
            result.error = "no slot was written: " + why;
            return result;
        }
        SlotInfo info = options.slot;
        if (info.scene.empty()) {
            if (SceneManager* const* manager = registry.ctx().find<SceneManager*>(); manager != nullptr && *manager != nullptr) info.scene = (*manager)->CurrentPath();
        }
        // The simulation's pose and not the frame's picture (InterpolationSystem::WorldPoseScope): a Write from per-frame code, after Apply drew an interpolated entity or camera at the
        // frame's alpha, must be the file the same state gives inside a tick. The registry is left as the frame drew it.
        std::string snapshotText;
        std::string runtimeText;
        {
            InterpolationSystem::WorldPoseScope world(registry);
            std::optional<AnimatorsAsIfLetGo> letGo;
            if (options.mode == SnapshotMode::Gameplay) letGo.emplace(registry);
            if (options.mode == SnapshotMode::Runtime) {
                // The block and the scene are taken from the same world, and a refusal leaves the old file as it was.
                runtimeText = RuntimeState::Capture(registry, why);
                if (runtimeText.empty()) {
                    result.error = "no checkpoint was written: " + why;
                    return result;
                }
            }
            // A checkpoint must hold the world: a number the scene text writes as another one (not finite, or one its field does not allow) would be restored as that other one.
            const SubstitutionWatch substitutions;
            snapshotText = SceneSerializer::SerializeSnapshot(registry);
            if (options.mode == SnapshotMode::Runtime && substitutions.Count() > 0) {
                result.error = "no checkpoint was written: the world holds " + std::to_string(substitutions.Count()) + " number(s) a scene cannot hold (not finite, or not ones their field allows)" +
                               (substitutions.Named().empty() ? std::string() : ", the first named " + substitutions.Named()) + ", so a restore would not be this world";
                return result;
            }
        }
        const Composed composed = Compose(snapshotText, info, clean, runtimeText);
        if (!composed.ok) {
            result.error = composed.error;
            return result;
        }
        result = WriteEnvelope(folder, slot, composed.text, options);
        if (!composed.warning.empty()) addWarning(result.warning, composed.warning);
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = std::string("the slot could not be written: ") + e.what();
    } catch (...) {
        result.ok = false;
        result.error = "the slot could not be written";
    }
    return result;
}

// ---- migration -----------------------------------------------------------------------------------------------------------------------

const Schema& ShippedSchema() {
    static const Schema schema{kVersion, {}};
    return schema;
}

bool Migrate(Json::Value& root, int from, const Schema& schema, std::string* why) {
    const auto refuse = [&](const std::string& reason) {
        if (why != nullptr) *why = reason;
        return false;
    };
    if (from < 1) return refuse("there is no slot version " + std::to_string(from) + " to migrate from");
    if (from > schema.version) return refuse("version " + std::to_string(from) + " is newer than the " + std::to_string(schema.version) + " this build reads");
    for (int version = from; version < schema.version; ++version) {
        const Migration* hop = nullptr;
        for (const Migration& candidate : schema.hops) {
            if (candidate.from == version) {
                hop = &candidate;
                break;
            }
        }
        if (hop == nullptr || !hop->apply) return refuse("no migration from version " + std::to_string(version) + " to " + std::to_string(version + 1));
        std::string hopWhy;
        if (!hop->apply(root, &hopWhy)) return refuse(hopWhy.empty() ? "the migration from version " + std::to_string(version) + " refused the slot" : hopWhy);
        root.Set("Version", Json::Value(static_cast<double>(version + 1)));
    }
    return true;
}

// ---- read ----------------------------------------------------------------------------------------------------------------------------

ReadResult ParseEnvelope(const std::string& text, const std::string& label, const ReadOptions& options) {
    ReadResult result;
    result.status = ReadStatus::Damaged;
    try {
        const Schema& schema = options.schema != nullptr ? *options.schema : ShippedSchema();
        const auto damaged = [&](const std::string& why) {
            result.status = ReadStatus::Damaged;
            result.error = label + " is not a whole save slot: " + why;
            return result;
        };

        const Scan scan = scanStructure(text);
        if (!scan.ok) return damaged(scan.error);
        if (scan.values > kMaxValues) {
            result.status = ReadStatus::TooLarge;
            result.error = label + " holds about " + std::to_string(scan.values) + " values, over the limit of " + std::to_string(kMaxValues) + " values for a save slot; it was refused before it was parsed";
            return result;
        }

        Json::Value root;
        std::string parseError;
        try {
            if (!Json::ParseStrict(text, root, parseError)) return damaged("it could not be parsed: " + parseError);
        } catch (const std::bad_alloc&) {
            result.status = ReadStatus::TooLarge;
            result.error = label + " is too large to hold in memory as a tree";
            return result;
        }
        if (!root.IsObject()) return damaged("the document is not an object");

        double version = 0.0;
        std::string why;
        if (!readVersion(root, version, why)) return damaged(why);
        if (version > static_cast<double>(schema.version)) {
            result.status = ReadStatus::TooNew;
            result.error = AssetVersion::TooNewMessage(label, versionForSentence(version), schema.version);
            return result;
        }
        const int fileVersion = static_cast<int>(version);
        if (!Migrate(root, fileVersion, schema, &why)) return damaged(why);

        if (!root["Slot"].IsObject()) return damaged("it has no Slot object");
        if (!root["Snapshot"].IsObject()) return damaged("it has no Snapshot object");
        if (!root["Snapshot"]["Entities"].IsArray()) return damaged("its Snapshot has no Entities array");
        {
            // The scene codec skips an element that is not an object (an old scene may hold a stray one), which for a slot is a world of nothing: a restore of `[1, 2, 3]` wiped the
            // live world and loaded none. And a world of more entities than the registry numbers is refused before anything is created (EntityListCodec::kMaxSceneEntities).
            const Json::Array& entities = root["Snapshot"]["Entities"].AsArray();
            for (std::size_t i = 0; i < entities.size(); ++i) {
                if (!entities[i].IsObject()) return damaged("element " + std::to_string(i) + " of its Snapshot's Entities array is not an object");
            }
            if (entities.size() > EntityListCodec::kMaxSceneEntities) {
                result.status = ReadStatus::TooLarge;
                result.error = label + " holds " + std::to_string(entities.size()) + " entities, over the limit of " + std::to_string(EntityListCodec::kMaxSceneEntities) +
                               " entities for a scene; it was refused before anything was created";
                return result;
            }
        }

        Envelope envelope;
        envelope.fileVersion = fileVersion;
        readSlotInfo(root["Slot"], envelope.slot, result.warnings, label);

        // The snapshot is its own versioned document, and a restore from a string never ran the migrations a scene FILE does: this is where they run.
        // MOVED out of the parsed document and not copied: the tree is the largest thing a restore holds (about 150 bytes a value), and a copy of it doubled the peak.
        Json::Value snapshot = root.Take("Snapshot");
        const int snapshotVersion = AssetVersion::Read(snapshot);
        if (!AssetVersion::IsReadable(snapshotVersion, AssetVersion::kScene)) {
            result.status = ReadStatus::TooNew;
            result.error = AssetVersion::TooNewMessage(label + " (its snapshot)", snapshotVersion, AssetVersion::kScene);
            return result;
        }
        envelope.snapshotVersion = snapshotVersion;
        AssetVersion::Migrate(snapshot, snapshotVersion);
        if (root.Has("Globals")) {
            if (root["Globals"].IsObject()) {
                envelope.globals = root["Globals"];
                envelope.hasGlobals = true;
            } else {
                result.warnings.push_back(label + ": Globals is not an object and is read as none");
            }
        }
        if (root.Has("Runtime")) {
            envelope.runtime = root.Take("Runtime");
            envelope.hasRuntime = true;
        }
        if (snapshot.Has("Globals")) {
            // A hand-edited slot with a block of its own inside the snapshot: it is not the envelope's word about the globals, and is left out.
            snapshot.Take("Globals");
        }
        envelope.snapshot = std::move(snapshot);
        result.envelope = std::move(envelope);
        result.status = ReadStatus::Ok;
    } catch (const std::exception& e) {
        result.status = ReadStatus::Damaged;
        result.error = label + " could not be read: " + e.what();
    } catch (...) {
        result.status = ReadStatus::Damaged;
        result.error = label + " could not be read";
    }
    return result;
}

namespace {

// One file, read and parsed, with its text kept for a caller that puts it back (recovery).
ReadResult readFileKeeping(const fs::path& file, const ReadOptions& options, std::string* textOut) {
    ReadResult result;
    try {
        UserFile::ReadOptions read;
        read.maxBytes = options.maxBytes;
        const UserFile::ReadResult whole = UserFile::ReadWhole(file, read);
        result.path = file;
        switch (whole.status) {
            case UserFile::ReadStatus::Ok: {
                ReadResult parsed = ParseEnvelope(whole.text, about(file), options);
                parsed.path = file;
                if (textOut != nullptr && parsed.ok()) *textOut = whole.text;
                return parsed;
            }
            case UserFile::ReadStatus::Missing:
                result.status = ReadStatus::Missing;
                result.error = whole.error;
                return result;
            case UserFile::ReadStatus::NotAFile:
                result.status = ReadStatus::Damaged;
                result.error = about(file) + " is not a save slot: it is a folder or a special file";
                return result;
            case UserFile::ReadStatus::TooLarge: {
                std::error_code ec;
                const std::uintmax_t size = fs::file_size(file, ec);
                result.status = ReadStatus::TooLarge;
                result.error = about(file) + " is " + (ec ? std::string("larger than the limit") : std::to_string(size) + " bytes") + ", over the limit of " + std::to_string(options.maxBytes) +
                               " bytes for a save slot; it was not read";
                return result;
            }
            case UserFile::ReadStatus::Unreadable:
            case UserFile::ReadStatus::Unstable:
                result.status = ReadStatus::Unreadable;
                result.error = whole.error;
                return result;
        }
    } catch (const std::exception& e) {
        result.status = ReadStatus::Unreadable;
        result.error = about(file) + " could not be read: " + e.what();
    } catch (...) {
        result.status = ReadStatus::Unreadable;
        result.error = about(file) + " could not be read";
    }
    return result;
}

} // namespace

ReadResult ReadFile(const fs::path& file, const ReadOptions& options) { return readFileKeeping(file, options, nullptr); }

ReadResult Read(const fs::path& folder, const std::string& slot, const ReadOptions& options) {
    ReadResult result;
    try {
        std::string why;
        const fs::path primary = SlotPath(folder, slot, &why);
        if (primary.empty()) {
            result.status = ReadStatus::Missing;
            result.error = "there is no slot to read: " + why;
            return result;
        }
        result = readFileKeeping(primary, options, nullptr);
        if (!options.recover) return result;
        if (result.status == ReadStatus::Ok || result.status == ReadStatus::Missing || result.status == ReadStatus::TooNew) return result;

        // The primary is not usable. A DAMAGED one (or a folder where the file should be) is the FILE's fault: the newest whole older generation is read, and the damaged file is kept as
        // evidence at `.bad-N` and replaced by it. A file over a LIMIT (its size, its value count, its entity count: the caller's, or the engine's) is not damaged and is never moved or
        // cut; and an unreadable one is the machine's (a scanner holding it, a permission): neither is touched, and the older generation is read in its place.
        const ReadResult primaryResult = result;
        const bool fileIsAtFault = primaryResult.status == ReadStatus::Damaged;
        const auto step = [&](const char* name) {
            if (options.atStep) options.atStep(name);
        };

        // The older generation FIRST, with nothing moved: the primary is never taken from its name before there is something to put there.
        ReadResult candidate;
        std::string text;
        bool found = false;
        for (int g = 1; g < kGenerationNames && !found; ++g) {
            const fs::path older = GenerationPath(primary, g);
            if (!present(older)) continue;
            text.clear();
            candidate = readFileKeeping(older, options, &text);
            if (!candidate.ok()) continue;
            candidate.generation = g;
            candidate.path = older;
            found = true;
        }
        if (!found) {
            fs::path movedTo;
            if (fileIsAtFault) {
                // Nothing to put back, and the damaged file is the one thing that says what happened: kept beside, as it always was.
                std::string moveError;
                movedTo = UserFile::MoveAside(primary, &moveError);
            }
            result = primaryResult;
            result.movedTo = movedTo;
            result.error += fileIsAtFault ? "; no older generation of it is whole" : "; no older generation of it could be read in its place";
            return result;
        }

        fs::path evidence;
        std::string notKept;
        bool replaceIt = fileIsAtFault;
        if (fileIsAtFault) {
            // A copy and not a move, so that `primary` is a name that holds a file at every instant (a kill between a move and the put-back left a slot with no file, which a
            // later Read answers Missing and List does not show); the one thing that must be a move is a folder standing where the file should be, which a rename cannot replace.
            std::error_code ec;
            std::string asideError;
            evidence = fs::is_directory(primary, ec) ? UserFile::MoveAside(primary, &asideError) : UserFile::CopyAside(primary, &asideError);
            if (evidence.empty()) {
                replaceIt = false;
                notKept = "the damaged " + about(primary) + " could not be kept as evidence (" + asideError + "), so it was not replaced";
            }
            step("evidence");
        }
        candidate.movedTo = evidence;
        candidate.warnings.push_back(about(primary) + " was not used (" + primaryResult.error + ")" + (evidence.empty() ? "" : "; kept as " + utf8(evidence.filename())) + "; read " +
                                     utf8(GenerationPath(primary, candidate.generation).filename()) + " instead");
        if (!notKept.empty()) candidate.warnings.push_back(notKept);
        if (replaceIt) {
            UserFile::WriteOptions put;
            put.keepBackup = false;
            const UserFile::WriteResult back = UserFile::WriteAtomic(primary, text, put);
            if (back.ok) {
                candidate.recovered = true;
                candidate.path = primary;
            } else {
                candidate.warnings.push_back("it could not be put back as the slot (" + back.error + ")");
            }
            step("promoted");
        }
        return candidate;
    } catch (const std::exception& e) {
        result.status = ReadStatus::Unreadable;
        result.error = std::string("the slot could not be read: ") + e.what();
    } catch (...) {
        result.status = ReadStatus::Unreadable;
        result.error = "the slot could not be read";
    }
    return result;
}

// ---- list ----------------------------------------------------------------------------------------------------------------------------

ListResult List(const fs::path& folder, std::uint64_t maxVisited) {
    ListResult listed;
    try {
        std::error_code ec;
        if (!fs::exists(folder, ec)) return listed;
        // The first kMaxListEntries NAMES, in order, whatever order the file system hands them out in: every entry is looked at and a bounded heap keeps the smallest names seen (a
        // folder of 66,000 slots listed whichever 4,096 came first, which differ between machines). Past `maxVisited` (kMaxVisitedEntries) directory entries it stops looking, and the list is best effort.
        std::priority_queue<std::string> kept;
        std::uint64_t visited = 0;
        bool tooMany = false;
        fs::directory_iterator it(folder, ec);
        if (ec) {
            listed.error = "the slots in " + about(folder) + " could not be listed: " + ec.message();
            return listed;
        }
        for (const fs::directory_iterator end; it != end; it.increment(ec)) {
            if (ec) {
                listed.error = "the slots in " + about(folder) + " could not be listed to the end: " + ec.message();
                break;
            }
            if (++visited > maxVisited) {
                tooMany = true;
                break;
            }
            std::string name = utf8(it->path().filename());
            if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".sav") != 0) continue;
            if (UserFile::IsTempName(name)) continue;
            if (kept.size() < kMaxListEntries) {
                kept.push(std::move(name));
            } else {
                tooMany = true;
                if (name < kept.top()) {
                    kept.pop();
                    kept.push(std::move(name));
                }
            }
        }
        std::vector<std::string> names;
        names.reserve(kept.size());
        for (; !kept.empty(); kept.pop()) names.push_back(kept.top());
        std::sort(names.begin(), names.end());
        if (tooMany) listed.truncated = true;

        for (const std::string& file : names) {
            ListEntry entry;
            entry.file = file;
            entry.slot = file.substr(0, file.size() - 4);
            const fs::path path = folder / fs::path(std::u8string(file.begin(), file.end()));
            for (int g = 1; g < kMaxGenerations; ++g) {
                if (present(GenerationPath(path, g))) ++entry.olderGenerations;
            }
            const auto unreadable = [&](const std::string& reason) {
                entry.readable = false;
                entry.reason = reason;
                listed.entries.push_back(entry);
            };

            if (CleanSlotName(entry.slot) != entry.slot) {
                unreadable("the name '" + capText(entry.slot, 60) + "' is not one Read, Delete or Restore can be given: a slot name keeps letters, digits, space, '.', '_' and '-'");
                continue;
            }
            std::error_code statusError;
            if (fs::is_directory(path, statusError)) {
                unreadable("it is a folder, not a file");
                continue;
            }
            const UserFile::RangeResult head = UserFile::ReadRange(path, 0, kHeadBytes);
            if (!head.ok()) {
                unreadable(head.error);
                continue;
            }
            entry.bytes = head.fileSize;
            if (head.fileSize == 0) {
                unreadable("it is empty");
                continue;
            }
            if (head.fileSize > kMaxSlotBytes) {
                unreadable("it is " + std::to_string(head.fileSize) + " bytes, too large for a save slot (the limit is " + std::to_string(kMaxSlotBytes) + ")");
                continue;
            }
            std::string tail = head.text;
            if (head.fileSize > head.text.size()) {
                const UserFile::RangeResult end = UserFile::ReadRange(path, head.fileSize - std::min<std::uint64_t>(kTailBytes, head.fileSize), kTailBytes);
                if (!end.ok()) {
                    unreadable(end.error);
                    continue;
                }
                tail = end.text;
            }

            HeadScan scan = scanHead(head.text);
            if (!scan.found && scan.pastHead && head.fileSize > head.text.size()) {
                // The Slot is not in the first 16 KiB: a small file is read whole, a large one is not looked at further.
                if (head.fileSize <= kListFallbackBytes) {
                    const ReadResult whole = ReadFile(path);
                    if (whole.ok()) {
                        entry.readable = true;
                        entry.info = whole.envelope.slot;
                        entry.fileVersion = whole.envelope.fileVersion;
                        listed.entries.push_back(entry);
                    } else if (whole.status == ReadStatus::TooNew) {
                        entry.tooNew = true;
                        unreadable(whole.error);
                    } else {
                        unreadable(whole.error);
                    }
                    continue;
                }
                unreadable("its Version and Slot are not within the first " + kib(kHeadBytes) + ", and the file is larger than " + kib(kListFallbackBytes) + ", so it was not read further");
                continue;
            }
            if (!scan.found) {
                unreadable(scan.pastHead ? std::string("it ends before its Version and Slot do (the file looks cut short)") : scan.error);
                continue;
            }
            entry.fileVersion = static_cast<int>(std::min(scan.version, 2147483647.0));
            if (scan.version > static_cast<double>(kVersion)) {
                entry.tooNew = true;
                unreadable("it was written by a newer build (format version " + std::to_string(versionForSentence(scan.version)) + "; this build reads up to " + std::to_string(kVersion) + ")");
                continue;
            }
            if (lastNonSpace(tail) != '}') {
                unreadable("it does not end where a slot ends (the file looks cut short)");
                continue;
            }
            entry.readable = true;
            entry.info = scan.info;
            listed.entries.push_back(entry);
        }
    } catch (const std::exception& e) {
        listed.error = std::string("the slots could not be listed: ") + e.what();
    } catch (...) {
        listed.error = "the slots could not be listed";
    }
    return listed;
}

// ---- delete --------------------------------------------------------------------------------------------------------------------------

DeleteResult Delete(const fs::path& folder, const std::string& slot) {
    DeleteResult result;
    try {
        std::string why;
        const fs::path primary = SlotPath(folder, slot, &why);
        if (primary.empty()) {
            result.error = "no slot was deleted: " + why;
            return result;
        }
        // The oldest generation first and the slot itself last: a delete that stops half way leaves a slot that is still whole, listed and loadable, and never a `.bak` with no slot over it.
        for (int g = kGenerationNames - 1; g >= 0; --g) {
            const fs::path path = GenerationPath(primary, g);
            if (!present(path)) continue;
            result.existed = true;
            std::error_code ec;
            const bool removed = fs::remove(path, ec);
            if (ec || !removed) {
                result.error = "could not remove " + about(path) + (ec ? " (" + ec.message() + ")" : "") + "; " + std::to_string(result.removed) + " file(s) of the slot were removed before it";
                return result;
            }
            ++result.removed;
        }
        result.ok = true;
    } catch (const std::exception& e) {
        result.ok = false;
        result.error = std::string("the slot could not be deleted: ") + e.what();
    } catch (...) {
        result.ok = false;
        result.error = "the slot could not be deleted";
    }
    return result;
}

// ---- restore -------------------------------------------------------------------------------------------------------------------------

bool PlausibleScenePath(const std::string& scene) {
    if (scene.empty() || scene.size() > kMaxSceneBytes) return false;
    for (const char c : scene) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
    }
    if (scene[0] == '/' || scene[0] == '\\') return false;
    if (scene.size() >= 2 && scene[1] == ':' && std::isalpha(static_cast<unsigned char>(scene[0])) != 0) return false;
    std::size_t start = 0;
    while (start <= scene.size()) {
        std::size_t end = scene.find_first_of("/\\", start);
        if (end == std::string::npos) end = scene.size();
        if (scene.compare(start, end - start, "..") == 0) return false;
        start = end + 1;
    }
    return true;
}

namespace {

// What both Queue overloads do once they hold a snapshot of their own to hand on.
bool queueSnapshot(SceneManager& manager, Json::Value snapshot, const Envelope& envelope, const std::string& label, std::string* why,
                   std::shared_ptr<const RuntimeState::Block> runtime = nullptr) {
    try {
        if (!snapshot.IsObject()) {
            if (why != nullptr) *why = "the envelope holds no snapshot to restore";
            return false;
        }
        // The slot's globals and nobody else's: the member the snapshot loader reads is set from the envelope, or to null, which it treats as none and so empties the store.
        snapshot.Set("Globals", envelope.hasGlobals ? envelope.globals : Json::Value{});
        // The scene the slot names becomes the open path only when it is one of the game's (PlausibleScenePath); otherwise the open path is left as it is.
        manager.RequestRestore(std::move(snapshot), label, PlausibleScenePath(envelope.slot.scene) ? envelope.slot.scene : std::string(), std::move(runtime));
        return true;
    } catch (const std::exception& e) {
        if (why != nullptr) *why = std::string("the restore could not be queued: ") + e.what();
        return false;
    }
}

} // namespace

namespace {
bool queueMoved(SceneManager& manager, Envelope& envelope, const std::string& label, std::string* why, std::shared_ptr<const RuntimeState::Block> runtime);
} // namespace

bool Queue(SceneManager& manager, const Envelope& envelope, const std::string& label, std::string* why) {
    // A copy of the tree, for a caller that keeps its envelope. The copy's allocation is inside the try: a sentence, and not a throw out of the game's frame.
    try {
        return queueSnapshot(manager, envelope.snapshot, envelope, label, why);
    } catch (const std::exception& e) {
        if (why != nullptr) *why = std::string("the restore could not be queued: ") + e.what();
        return false;
    }
}

bool Queue(SceneManager& manager, Envelope&& envelope, const std::string& label, std::string* why) {
    return queueMoved(manager, envelope, label, why, nullptr);
}

namespace {

bool queueMoved(SceneManager& manager, Envelope& envelope, const std::string& label, std::string* why, std::shared_ptr<const RuntimeState::Block> runtime) {
    // The snapshot moves into the request and nothing is left of it in the envelope (the slot's own words and the globals stay). A snapshot that is not an object is refused and stays.
    if (!envelope.snapshot.IsObject()) {
        if (why != nullptr) *why = "the envelope holds no snapshot to restore";
        return false;
    }
    // A moved-from Json::Value keeps its type (an empty object), so the empty tree is written out and not left to the move.
    Json::Value snapshot = std::move(envelope.snapshot);
    envelope.snapshot = Json::Value{};
    return queueSnapshot(manager, std::move(snapshot), envelope, label, why, std::move(runtime));
}

} // namespace

RestoreResult Restore(entt::registry& registry, const fs::path& folder, const std::string& slot, const RestoreOptions& options) {
    RestoreResult result;
    try {
        SceneManager* const* published = registry.ctx().find<SceneManager*>();
        if (published == nullptr || *published == nullptr) {
            result.error = "this registry publishes no SceneManager, so a slot cannot be restored through it (SupersonicApp and SimulationHost publish one)";
            return result;
        }
        result.label = LabelFor(folder, slot);
        ReadOptions read;
        read.recover = options.recover;
        read.maxBytes = options.maxBytes;
        read.schema = options.schema;
        result.read = Read(folder, slot, read);
        if (!result.read.ok()) {
            result.error = result.read.error.empty() ? "the slot could not be read" : result.read.error;
            return result;
        }
        std::string why;
        std::shared_ptr<const RuntimeState::Block> runtime;
        if (options.mode == SnapshotMode::Runtime) {
            const Envelope& saved = result.read.envelope;
            if (!saved.hasRuntime) {
                result.error = result.label + " holds no checkpoint (it was written as SnapshotMode::Gameplay); restore it with that mode";
                return result;
            }
            runtime = RuntimeState::Parse(saved.runtime, saved.snapshot, why);
            if (runtime == nullptr || !RuntimeState::CanApply(registry, *runtime, why)) {
                result.error = result.label + " cannot be restored as a checkpoint: " + why;
                return result;
            }
            const std::string mine = options.engineVersion.empty() ? abiVersion() : options.engineVersion;
            if (saved.slot.engineVersion != mine) {
                result.read.warnings.push_back(result.label + " was written by version " + capText(saved.slot.engineVersion, 40) + " and this run is " + capText(mine, 40) +
                                               "; a checkpoint continues bit for bit only on the same build");
            }
            result.read.envelope.runtime = Json::Value{};   // the block is what Parse made of it
        }
        if (!queueMoved(**published, result.read.envelope, result.label, &why, std::move(runtime))) {
            result.error = why;
            return result;
        }
        result.queued = true;
        if (!result.read.envelope.slot.scene.empty() && !PlausibleScenePath(result.read.envelope.slot.scene)) {
            result.read.warnings.push_back(result.label + " names a scene (" + capText(result.read.envelope.slot.scene, 60) + ") that is not a relative path inside the game, so the scene was not adopted as the open one");
        }
    } catch (const std::exception& e) {
        result.queued = false;
        result.error = std::string("the slot could not be restored: ") + e.what();
    } catch (...) {
        result.queued = false;
        result.error = "the slot could not be restored";
    }
    return result;
}

} // namespace Supersonic::SaveGame
