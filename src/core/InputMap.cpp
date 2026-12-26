#include "core/InputMap.hpp"
#include "core/AssetIO.hpp"

#include "core/AssetVersion.hpp"
#include "core/AtomicFile.hpp"
#include "core/InputNames.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "platform/ExecutablePath.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>

namespace Supersonic {

namespace {

// ---- Reading ---------------------------------------------------------------------------------------------------

std::string at(const std::string& path, const std::string& what) { return path + ": " + what; }

// Every member of `object` must be one of `allowed`. A key nothing reads is a typo ("Deadzon"), and a typo in a controls
// file is a dead control, so it is refused with its path instead of ignored.
bool onlyKeys(const Json::Value& object, std::initializer_list<const char*> allowed, const std::string& path, std::string& error) {
    for (const auto& member : object.AsObject()) {
        bool known = false;
        for (const char* name : allowed) {
            if (member.first == name) known = true;
        }
        if (!known) {
            error = at(path + "." + member.first, "is not something an input map has here");
            return false;
        }
    }
    return true;
}

bool number(const Json::Value& value, const std::string& path, double& out, std::string& error) {
    if (!value.IsNumber()) {
        error = at(path, "is not a number");
        return false;
    }
    out = value.AsNumber();
    if (!std::isfinite(out)) {
        error = at(path, "is not a finite number");
        return false;
    }
    return true;
}

// An optional float member: `out` keeps its default when the key is absent.
bool optionalFloat(const Json::Value& object, const char* key, const std::string& path, float lo, float hi, float& out,
                   std::string& error) {
    if (!object.Has(key)) return true;
    double value = 0.0;
    if (!number(object[key], path + "." + key, value, error)) return false;
    // Judged as the float it will be: 0.95 as a double is above the float 0.95f widened, so the top of a range that is not a binary
    // fraction (the dead zone's) was refused, and so was the file Save wrote for it. (Clamped first: a double out of float's range
    // has no defined conversion.)
    const float narrowed = static_cast<float>(std::clamp(value, -1.0e30, 1.0e30));
    if (narrowed < lo || narrowed > hi) {
        std::ostringstream message;
        message << "is " << value << ", outside " << lo << ".." << hi;
        error = at(path + "." + key, message.str());
        return false;
    }
    out = narrowed;
    return true;
}

bool slotOf(const Json::Value& object, const std::string& path, int& out, std::string& error) {
    out = Pad::kAnyPad;
    if (!object.Has("Pad")) return true;
    double value = 0.0;
    if (!number(object["Pad"], path + ".Pad", value, error)) return false;
    if (value != std::floor(value) || value < 0.0 || value >= Pad::kMaxPads) {
        std::ostringstream message;
        message << "is " << value << ", not a pad slot (0 to " << Pad::kMaxPads - 1 << ")";
        error = at(path + ".Pad", message.str());
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

// A key: a name, or a bare number of a valid code. A missing member is `fallback` when the caller allows one (-1).
bool keyOf(const Json::Value& object, const char* key, const std::string& path, bool required, int& out, std::string& error) {
    out = -1;
    if (!object.Has(key)) {
        if (!required) return true;
        error = at(path + "." + key, "is missing");
        return false;
    }
    const Json::Value& value = object[key];
    if (value.IsString()) {
        if (!InputNames::KeyFromName(value.AsString(), out)) {
            error = at(path + "." + key, "'" + value.AsString() + "' is not a key name");
            return false;
        }
        return true;
    }
    double code = 0.0;
    if (!number(value, path + "." + key, code, error)) return false;
    if (code != std::floor(code) || code < Key::Space || code > Key::Last) {
        std::ostringstream message;
        message << "is " << code << ", not a key code (" << Key::Space << " to " << Key::Last << ")";
        error = at(path + "." + key, message.str());
        return false;
    }
    out = static_cast<int>(code);
    return true;
}

bool namedOf(const Json::Value& object, const char* key, const std::string& path, bool (*fromName)(const std::string&, int&),
             const char* what, bool required, int& out, std::string& error) {
    out = -1;
    if (!object.Has(key)) {
        if (!required) return true;
        error = at(path + "." + key, "is missing");
        return false;
    }
    const Json::Value& value = object[key];
    if (!value.IsString() || !fromName(value.AsString(), out)) {
        error = at(path + "." + key, "'" + value.AsString() + "' is not " + what);
        return false;
    }
    return true;
}

bool readSource(const Json::Value& json, bool forAxis, const std::string& path, InputSource& out, std::string& error) {
    if (!json.IsObject()) {
        error = at(path, "is not an object");
        return false;
    }
    if (!json["Type"].IsString()) {
        error = at(path + ".Type", "is missing or not a string");
        return false;
    }
    const std::string type = json["Type"].AsString();
    InputSource source;
    int slot = Pad::kAnyPad;

    if (type == "Key" || type == "MouseButton" || type == "PadButton") {
        if (forAxis) {
            error = at(path + ".Type", "'" + type + "' is an action's source; an axis takes KeyPair, PadAxis and PadButtonPair");
            return false;
        }
        if (type == "Key") {
            if (!onlyKeys(json, {"Type", "Key"}, path, error)) return false;
            source.kind = InputSource::Kind::Key;
            if (!keyOf(json, "Key", path, true, source.a, error)) return false;
        } else if (type == "MouseButton") {
            if (!onlyKeys(json, {"Type", "Button"}, path, error)) return false;
            source.kind = InputSource::Kind::MouseButton;
            if (!namedOf(json, "Button", path, InputNames::MouseButtonFromName, "a mouse button name", true, source.a, error)) return false;
        } else {
            if (!onlyKeys(json, {"Type", "Button", "Pad"}, path, error)) return false;
            source.kind = InputSource::Kind::PadButton;
            if (!namedOf(json, "Button", path, InputNames::PadButtonFromName, "a pad button name", true, source.a, error)) return false;
            if (!slotOf(json, path, slot, error)) return false;
        }
    } else if (type == "PadAxis") {
        source.kind = InputSource::Kind::PadAxis;
        if (!namedOf(json, "Axis", path, InputNames::PadAxisFromName, "a pad axis name", true, source.a, error)) return false;
        if (!slotOf(json, path, slot, error)) return false;
        if (forAxis) {
            if (!onlyKeys(json, {"Type", "Axis", "Scale", "Pad"}, path, error)) return false;
            source.value = 1.0f;
            if (!optionalFloat(json, "Scale", path, -16.0f, 16.0f, source.value, error)) return false;
        } else {
            if (!onlyKeys(json, {"Type", "Axis", "Threshold", "Pad"}, path, error)) return false;
            source.value = 0.5f;
            if (!optionalFloat(json, "Threshold", path, -1.0f, 1.0f, source.value, error)) return false;
            if (source.value == 0.0f) {
                error = at(path + ".Threshold", "is 0, which no axis position is above or below; use 0.5 or -0.5");
                return false;
            }
        }
    } else if (type == "KeyPair" || type == "PadButtonPair") {
        if (!forAxis) {
            error = at(path + ".Type", "'" + type + "' is an axis's source; an action takes Key, MouseButton, PadButton and PadAxis");
            return false;
        }
        if (type == "KeyPair") {
            if (!onlyKeys(json, {"Type", "Positive", "Negative"}, path, error)) return false;
            source.kind = InputSource::Kind::KeyPair;
            if (!keyOf(json, "Positive", path, false, source.a, error)) return false;
            if (!keyOf(json, "Negative", path, false, source.b, error)) return false;
            if (source.a < 0 && source.b < 0) {
                error = at(path, "names neither a Positive nor a Negative key");
                return false;
            }
        } else {
            if (!onlyKeys(json, {"Type", "Positive", "Negative", "Pad"}, path, error)) return false;
            source.kind = InputSource::Kind::PadButtonPair;
            if (!namedOf(json, "Positive", path, InputNames::PadButtonFromName, "a pad button name", false, source.a, error)) return false;
            if (!namedOf(json, "Negative", path, InputNames::PadButtonFromName, "a pad button name", false, source.b, error)) return false;
            if (source.a < 0 && source.b < 0) {
                error = at(path, "names neither a Positive nor a Negative button");
                return false;
            }
            if (!slotOf(json, path, slot, error)) return false;
        }
    } else {
        error = at(path + ".Type", "'" + type + "' is not a source type (Key, MouseButton, PadButton, PadAxis, KeyPair, PadButtonPair)");
        return false;
    }

    source.pad = slot;
    out = source;
    return true;
}

bool readBindings(const Json::Value& list, bool forAxis, const std::string& listPath, std::vector<InputBinding>& out,
                  std::string& error) {
    if (!list.IsArray()) {
        error = at(listPath, "is not an array");
        return false;
    }
    if (list.AsArray().size() > InputMap::kMaxBindings) {
        error = at(listPath, "has more than " + std::to_string(InputMap::kMaxBindings) + " entries");
        return false;
    }

    for (std::size_t i = 0; i < list.AsArray().size(); ++i) {
        const Json::Value& entry = list.AsArray()[i];
        const std::string path = listPath + "[" + std::to_string(i) + "]";
        if (!entry.IsObject()) {
            error = at(path, "is not an object");
            return false;
        }
        if (!onlyKeys(entry, {"Name", "Sources"}, path, error)) return false;
        if (!entry["Name"].IsString() || entry["Name"].AsString().empty()) {
            error = at(path + ".Name", "is missing or empty");
            return false;
        }

        InputBinding binding;
        binding.name = entry["Name"].AsString();
        if (binding.name.size() > InputMap::kMaxNameLength) {
            error = at(path + ".Name", "is longer than " + std::to_string(InputMap::kMaxNameLength) + " characters");
            return false;
        }
        if (!InputMap::IsPlainName(binding.name)) {
            error = at(path + ".Name", "has a control character in it (a line break or the like), which a recording could not write");
            return false;
        }
        for (const InputBinding& earlier : out) {
            if (earlier.name == binding.name) {
                error = at(path + ".Name", "'" + binding.name + "' is already " + (forAxis ? "an axis" : "an action") + " of this map");
                return false;
            }
        }

        if (!entry["Sources"].IsArray()) {
            error = at(path + ".Sources", "is missing or not an array");
            return false;
        }
        if (entry["Sources"].AsArray().size() > InputMap::kMaxSources) {
            error = at(path + ".Sources", "has more than " + std::to_string(InputMap::kMaxSources) + " entries");
            return false;
        }
        for (std::size_t s = 0; s < entry["Sources"].AsArray().size(); ++s) {
            InputSource source;
            if (!readSource(entry["Sources"].AsArray()[s], forAxis, path + ".Sources[" + std::to_string(s) + "]", source, error)) {
                return false;
            }
            binding.sources.push_back(source);
        }
        out.push_back(std::move(binding));
    }
    return true;
}

bool readStick(const Json::Value& json, const std::string& path, StickProcessing& out, std::string& error) {
    if (!json.IsObject()) {
        error = at(path, "is not an object");
        return false;
    }
    if (!onlyKeys(json, {"Shape", "Deadzone", "Saturation", "Exponent"}, path, error)) return false;

    StickProcessing stick;
    if (json.Has("Shape")) {
        const std::string shape = json["Shape"].AsString("?");
        if (shape == "Axial") stick.shape = StickProcessing::Shape::Axial;
        else if (shape == "Radial") stick.shape = StickProcessing::Shape::Radial;
        else {
            error = at(path + ".Shape", "'" + shape + "' is not Axial or Radial");
            return false;
        }
    }
    if (!optionalFloat(json, "Deadzone", path, 0.0f, 0.95f, stick.deadzone, error)) return false;
    if (!optionalFloat(json, "Saturation", path, 0.0f, 1.0f, stick.saturation, error)) return false;
    if (!(stick.saturation > stick.deadzone)) {
        error = at(path + ".Saturation", "must be above the Deadzone (full deflection is reached past where rest ends)");
        return false;
    }
    if (!optionalFloat(json, "Exponent", path, 0.25f, 8.0f, stick.exponent, error)) return false;
    out = stick;
    return true;
}

// ---- Writing ---------------------------------------------------------------------------------------------------

// The shortest text that reads back as exactly this float, and always with a '.' for a point whatever the locale says.
std::string floatText(float value, float fallback) {
    if (!std::isfinite(value)) value = fallback;
    char text[32];
    for (int digits = 1; digits <= 9; ++digits) {
        std::snprintf(text, sizeof text, "%.*g", digits, static_cast<double>(value));
        if (std::strtof(text, nullptr) == value) break;
    }
    std::string result = text;
    for (char& c : result) {
        if (c == ',') c = '.';
    }
    return result;
}

std::string quoted(const std::string& text) { return "\"" + Json::Escape(text) + "\""; }

std::string keyText(int key) {
    if (const char* name = InputNames::KeyName(key)) return quoted(name);
    return std::to_string(key);
}

std::string padText(int pad) { return pad == Pad::kAnyPad ? std::string() : ", \"Pad\": " + std::to_string(pad); }

std::string sourceText(const InputSource& source, bool forAxis) {
    std::ostringstream out;
    switch (source.kind) {
        case InputSource::Kind::Key:
            out << "{ \"Type\": \"Key\", \"Key\": " << keyText(source.a) << " }";
            break;
        case InputSource::Kind::MouseButton: {
            const char* name = InputNames::MouseButtonName(source.a);
            out << "{ \"Type\": \"MouseButton\", \"Button\": " << quoted(name != nullptr ? name : "Left") << " }";
            break;
        }
        case InputSource::Kind::PadButton: {
            const char* name = InputNames::PadButtonName(source.a);
            out << "{ \"Type\": \"PadButton\", \"Button\": " << quoted(name != nullptr ? name : "A") << padText(source.pad) << " }";
            break;
        }
        case InputSource::Kind::PadAxis: {
            const char* name = InputNames::PadAxisName(source.a);
            out << "{ \"Type\": \"PadAxis\", \"Axis\": " << quoted(name != nullptr ? name : "LeftX") << ", "
                << (forAxis ? "\"Scale\": " : "\"Threshold\": ") << floatText(source.value, forAxis ? 1.0f : 0.5f) << padText(source.pad)
                << " }";
            break;
        }
        case InputSource::Kind::KeyPair:
            out << "{ \"Type\": \"KeyPair\"";
            if (source.a >= 0) out << ", \"Positive\": " << keyText(source.a);
            if (source.b >= 0) out << ", \"Negative\": " << keyText(source.b);
            out << " }";
            break;
        case InputSource::Kind::PadButtonPair: {
            out << "{ \"Type\": \"PadButtonPair\"";
            if (const char* name = InputNames::PadButtonName(source.a)) out << ", \"Positive\": " << quoted(name);
            if (const char* name = InputNames::PadButtonName(source.b)) out << ", \"Negative\": " << quoted(name);
            out << padText(source.pad) << " }";
            break;
        }
    }
    return out.str();
}

void writeBindings(std::ostringstream& out, const char* key, const std::vector<InputBinding>& bindings, bool forAxis) {
    out << "  \"" << key << "\": [";
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        out << (i == 0 ? "\n" : ",\n") << "    { \"Name\": " << quoted(bindings[i].name) << ", \"Sources\": [";
        for (std::size_t s = 0; s < bindings[i].sources.size(); ++s) {
            out << (s == 0 ? "\n" : ",\n") << "      " << sourceText(bindings[i].sources[s], forAxis);
        }
        out << (bindings[i].sources.empty() ? "" : "\n    ") << "] }";
    }
    out << (bindings.empty() ? "" : "\n  ") << "]";
}

void writeStick(std::ostringstream& out, const char* name, const StickProcessing& stick) {
    const StickProcessing defaults;
    out << "    \"" << name << "\": { \"Shape\": \"" << (stick.shape == StickProcessing::Shape::Radial ? "Radial" : "Axial")
        << "\", \"Deadzone\": " << floatText(stick.deadzone, defaults.deadzone)
        << ", \"Saturation\": " << floatText(stick.saturation, defaults.saturation)
        << ", \"Exponent\": " << floatText(stick.exponent, defaults.exponent) << " }";
}

} // namespace

bool InputMap::operator==(const InputMap& other) const {
    return actions == other.actions && axes == other.axes &&
           sticks[0].shape == other.sticks[0].shape && sticks[0].deadzone == other.sticks[0].deadzone &&
           sticks[0].saturation == other.sticks[0].saturation && sticks[0].exponent == other.sticks[0].exponent &&
           sticks[1].shape == other.sticks[1].shape && sticks[1].deadzone == other.sticks[1].deadzone &&
           sticks[1].saturation == other.sticks[1].saturation && sticks[1].exponent == other.sticks[1].exponent;
}

bool InputMap::IsPlainName(const std::string& name) {
    for (const char c : name) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if ((byte < 0x20 && byte != '\t') || byte == 0x7f) return false;
    }
    return true;
}

bool InputMap::Parse(const std::string& text, InputMap& out, std::string& error) {
    if (text.size() > kMaxTextBytes) {
        error = "the text is " + std::to_string(text.size()) + " bytes, too large for an input map (at most " + std::to_string(kMaxTextBytes) + ")";
        return false;
    }
    Json::Value root;
    std::string jsonError;
    if (!Json::ParseStrict(text, root, jsonError)) {
        error = "not valid JSON: " + jsonError;
        return false;
    }
    if (!root.IsObject()) {
        error = at("(root)", "is not an object");
        return false;
    }

    const int version = AssetVersion::Read(root);
    if (!AssetVersion::IsReadable(version, kVersion)) {
        error = AssetVersion::TooNewMessage("This input map", version, kVersion);
        return false;
    }
    if (!onlyKeys(root, {"Version", "Sticks", "Actions", "Axes"}, "(root)", error)) return false;

    InputMap result;
    if (root.Has("Sticks")) {
        const Json::Value& sticks = root["Sticks"];
        if (!sticks.IsObject()) {
            error = at("Sticks", "is not an object");
            return false;
        }
        if (!onlyKeys(sticks, {"Left", "Right"}, "Sticks", error)) return false;
        if (sticks.Has("Left") && !readStick(sticks["Left"], "Sticks.Left", result.sticks[0], error)) return false;
        if (sticks.Has("Right") && !readStick(sticks["Right"], "Sticks.Right", result.sticks[1], error)) return false;
    }
    if (root.Has("Actions") && !readBindings(root["Actions"], false, "Actions", result.actions, error)) return false;
    if (root.Has("Axes") && !readBindings(root["Axes"], true, "Axes", result.axes, error)) return false;

    out = std::move(result);
    return true;
}

std::string InputMap::Serialize(const InputMap& map) {
    std::ostringstream out;
    out << "{\n  \"Version\": " << kVersion << ",\n  \"Sticks\": {\n";
    writeStick(out, "Left", map.sticks[0]);
    out << ",\n";
    writeStick(out, "Right", map.sticks[1]);
    out << "\n  },\n";
    writeBindings(out, "Actions", map.actions, false);
    out << ",\n";
    writeBindings(out, "Axes", map.axes, true);
    out << "\n}\n";
    return out.str();
}

bool InputMap::Load(const std::string& path, InputMap& out, std::string& error) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path;
        return false;
    }
    const AssetIO::Info info = AssetIO::Stat(path);
    const std::uint64_t size = info.kind == AssetIO::Kind::File ? info.size : 0;
    if (size > kMaxTextBytes) {
        error = path + " is " + std::to_string(size) + " bytes, too large for an input map (at most " + std::to_string(kMaxTextBytes) + ")";
        return false;
    }
    std::ostringstream text;
    text << file->rdbuf();   // read straight from the buffer: a read that fails part way is a text that is cut short, which Parse refuses with its own words
    return Parse(text.str(), out, error);
}

bool InputMap::Save(const InputMap& map, const std::string& path, std::string& error) {
    std::error_code ec;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);

    // What is written must read back: a map past the limits or with a name no reader accepts (made by hand, or by a panel
    // that let one through) is refused HERE, rather than written as a file the next start would refuse.
    const std::string text = Serialize(map);
    InputMap reread;
    std::string readError;
    if (!Parse(text, reread, readError)) {
        error = "refusing to write " + path + ", which would not read back: " + readError;
        return false;
    }

    AtomicFile file(path);
    if (!file.IsOpen()) {
        error = "cannot write " + path;
        return false;
    }
    file.Stream() << text;
    if (!file.Commit()) {
        error = "cannot finish writing " + path;
        return false;
    }
    return true;
}

namespace {

// The map the game started with (what its manifest named, or empty): the player's changes are a difference from it.
InputMap g_authored;
bool g_haveAuthored = false;

const InputBinding* find(const std::vector<InputBinding>& list, const std::string& name) {
    for (const InputBinding& binding : list) {
        if (binding.name == name) return &binding;
    }
    return nullptr;
}

// `list` with each of `changes` replacing its namesake whole, and the names it does not have added at the end.
void overlayList(std::vector<InputBinding>& list, const std::vector<InputBinding>& changes) {
    for (const InputBinding& change : changes) {
        bool found = false;
        for (InputBinding& binding : list) {
            if (binding.name == change.name) {
                binding.sources = change.sources;
                found = true;
                break;
            }
        }
        if (!found) list.push_back(change);
    }
}

void diffList(const std::vector<InputBinding>& mine, const std::vector<InputBinding>& base, std::vector<InputBinding>& out) {
    for (const InputBinding& binding : mine) {
        const InputBinding* was = find(base, binding.name);
        if (!was || was->sources != binding.sources) out.push_back(binding);
    }
}

} // namespace

namespace {

// What a physical input is, for asking whether two sources share one: a kind, an id and the slot it is read from.
struct Atom {
    int type;   // 0 key, 1 mouse button, 2 pad button, 3 pad axis
    int id;
    int pad;
};

// The inputs one source listens to: at most two (a pair), held in the object so that asking costs no allocation.
struct Atoms {
    Atom items[2]{};
    int count{0};
    void add(int type, int id, int pad) {
        if (id >= 0) items[count++] = {type, id, pad};
    }
};

Atoms atomsOf(const InputSource& source) {
    Atoms atoms;
    switch (source.kind) {
        case InputSource::Kind::Key: atoms.add(0, source.a, Pad::kAnyPad); break;
        case InputSource::Kind::MouseButton: atoms.add(1, source.a, Pad::kAnyPad); break;
        case InputSource::Kind::PadButton: atoms.add(2, source.a, source.pad); break;
        case InputSource::Kind::PadAxis: atoms.add(3, source.a, source.pad); break;
        case InputSource::Kind::KeyPair: atoms.add(0, source.a, Pad::kAnyPad); atoms.add(0, source.b, Pad::kAnyPad); break;
        case InputSource::Kind::PadButtonPair: atoms.add(2, source.a, source.pad); atoms.add(2, source.b, source.pad); break;
    }
    return atoms;
}

bool samePadOrAny(int a, int b) { return a == Pad::kAnyPad || b == Pad::kAnyPad || a == b; }

bool sharesAnInput(const Atoms& wanted, const InputSource& source) {
    const Atoms mine = atomsOf(source);
    for (int i = 0; i < wanted.count; ++i) {
        for (int j = 0; j < mine.count; ++j) {
            if (wanted.items[i].type == mine.items[j].type && wanted.items[i].id == mine.items[j].id &&
                samePadOrAny(wanted.items[i].pad, mine.items[j].pad)) {
                return true;
            }
        }
    }
    return false;
}

void conflictsIn(const std::vector<InputBinding>& list, const Atoms& wanted, const std::string& exceptName,
                 std::vector<std::string>& out) {
    for (const InputBinding& binding : list) {
        if (binding.name == exceptName || std::find(out.begin(), out.end(), binding.name) != out.end()) continue;
        for (const InputSource& other : binding.sources) {
            if (sharesAnInput(wanted, other)) {
                out.push_back(binding.name);
                break;
            }
        }
    }
}

std::uint64_t atomKey(const Atom& atom) {
    return (static_cast<std::uint64_t>(atom.type) << 32) | static_cast<std::uint32_t>(atom.id);
}

} // namespace

std::vector<std::string> InputMap::Conflicts(const InputSource& source, const std::string& exceptName) const {
    const Atoms wanted = atomsOf(source);
    std::vector<std::string> out;
    if (wanted.count == 0) return out;
    conflictsIn(actions, wanted, exceptName, out);
    conflictsIn(axes, wanted, exceptName, out);
    return out;
}

ConflictIndex::ConflictIndex(const InputMap& map) {
    const auto add = [&](const std::vector<InputBinding>& list) {
        for (const InputBinding& binding : list) {
            const std::uint32_t order = static_cast<std::uint32_t>(m_names.size());
            m_names.push_back(binding.name);
            for (const InputSource& source : binding.sources) {
                const Atoms atoms = atomsOf(source);
                for (int i = 0; i < atoms.count; ++i) {
                    std::vector<Entry>& bucket = m_byInput[atomKey(atoms.items[i])];
                    // One entry per binding and slot is all a question needs: a binding that listens to an input twice is no more in conflict.
                    bool have = false;
                    for (auto it = bucket.rbegin(); it != bucket.rend() && it->order == order; ++it) have = have || it->pad == atoms.items[i].pad;
                    if (!have) bucket.push_back({order, atoms.items[i].pad});
                }
            }
        }
    };
    add(map.actions);
    add(map.axes);
}

std::vector<std::string> ConflictIndex::Of(const InputSource& source, const std::string& exceptName) const {
    const Atoms wanted = atomsOf(source);
    std::vector<std::uint32_t> orders;
    for (int i = 0; i < wanted.count; ++i) {
        const auto bucket = m_byInput.find(atomKey(wanted.items[i]));
        if (bucket == m_byInput.end()) continue;
        for (const Entry& entry : bucket->second) {
            if (samePadOrAny(wanted.items[i].pad, entry.pad)) orders.push_back(entry.order);
        }
    }
    std::sort(orders.begin(), orders.end());
    orders.erase(std::unique(orders.begin(), orders.end()), orders.end());
    std::vector<std::string> out;
    for (const std::uint32_t order : orders) {
        const std::string& name = m_names[order];
        if (name == exceptName || std::find(out.begin(), out.end(), name) != out.end()) continue;
        out.push_back(name);
    }
    return out;
}

InputMap InputMap::Overlay(const InputMap& overrides) const {
    InputMap result = *this;
    overlayList(result.actions, overrides.actions);
    overlayList(result.axes, overrides.axes);
    // A stick differing from the engine's default is a stick the overrides CHANGED: the format has no "unset", so a
    // player cannot put a stick back to the default over an authored map that moved it (DiffAgainst writes the same rule).
    const StickProcessing defaults;
    for (int i = 0; i < 2; ++i) {
        const StickProcessing& s = overrides.sticks[i];
        if (s.shape != defaults.shape || s.deadzone != defaults.deadzone || s.saturation != defaults.saturation || s.exponent != defaults.exponent) {
            result.sticks[i] = s;
        }
    }
    return result;
}

InputMap InputMap::DiffAgainst(const InputMap& base) const {
    InputMap result;
    diffList(actions, base.actions, result.actions);
    diffList(axes, base.axes, result.axes);
    for (int i = 0; i < 2; ++i) {
        const StickProcessing& a = sticks[i];
        const StickProcessing& b = base.sticks[i];
        if (a.shape != b.shape || a.deadzone != b.deadzone || a.saturation != b.saturation || a.exponent != b.exponent) result.sticks[i] = a;
    }
    return result;
}

bool InputMap::IsEmpty() const {
    const StickProcessing defaults;
    for (int i = 0; i < 2; ++i) {
        const StickProcessing& s = sticks[i];
        if (s.shape != defaults.shape || s.deadzone != defaults.deadzone || s.saturation != defaults.saturation || s.exponent != defaults.exponent) return false;
    }
    return actions.empty() && axes.empty();
}

std::string DescribeInputSource(const InputSource& source, bool forAxis) {
    const auto number = [](float value) {
        char text[32];
        std::snprintf(text, sizeof text, "%g", static_cast<double>(value));
        return std::string(text);
    };
    const auto key = [](int code) -> std::string {
        if (code < 0) return "none";
        const char* name = InputNames::KeyName(code);
        return name ? name : std::to_string(code);
    };
    const auto button = [](int code) -> std::string {
        if (code < 0) return "none";
        const char* name = InputNames::PadButtonName(code);
        return name ? name : std::to_string(code);
    };
    const auto slot = [&](int pad) { return pad == Pad::kAnyPad ? std::string() : " (pad " + std::to_string(pad + 1) + ")"; };
    switch (source.kind) {
        case InputSource::Kind::Key: return "Key " + key(source.a);
        case InputSource::Kind::MouseButton: {
            const char* name = InputNames::MouseButtonName(source.a);
            return std::string("Mouse ") + (name ? name : std::to_string(source.a));
        }
        case InputSource::Kind::PadButton: return "Pad " + button(source.a) + slot(source.pad);
        case InputSource::Kind::PadAxis: {
            const char* name = InputNames::PadAxisName(source.a);
            const std::string axis = name ? name : std::to_string(source.a);
            if (forAxis) return "Pad " + axis + " x" + number(source.value) + slot(source.pad);
            return "Pad " + axis + (source.value < 0.0f ? " at or below " : " at or above ") + number(source.value) + slot(source.pad);
        }
        case InputSource::Kind::KeyPair: return "Keys +" + key(source.a) + " -" + key(source.b);
        case InputSource::Kind::PadButtonPair: return "Pad buttons +" + button(source.a) + " -" + button(source.b) + slot(source.pad);
    }
    return "?";
}

bool AdoptListenedSource(InputMap& map, bool isAxis, std::size_t bindingIndex, int sourceIndex, SourcePart part,
                         const InputSource& heard, std::string& why) {
    std::vector<InputBinding>& list = isAxis ? map.axes : map.actions;
    if (bindingIndex >= list.size()) {
        why = "that binding does not exist";
        return false;
    }
    InputBinding& binding = list[bindingIndex];
    if (sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) >= binding.sources.size()) {
        why = "that source does not exist";
        return false;
    }

    InputSource made = heard;
    if (!isAxis) {
        // An action takes what was heard; a pad axis keeps its direction as the threshold's sign.
        if (made.kind != InputSource::Kind::Key && made.kind != InputSource::Kind::MouseButton &&
            made.kind != InputSource::Kind::PadButton && made.kind != InputSource::Kind::PadAxis) {
            why = "an action listens to a key, a mouse button, a pad button or a pad axis";
            return false;
        }
    } else {
        const bool replacing = sourceIndex >= 0;
        const InputSource* old = replacing ? &binding.sources[static_cast<std::size_t>(sourceIndex)] : nullptr;
        switch (heard.kind) {
            case InputSource::Kind::Key: {
                if (part == SourcePart::Whole) {
                    why = "a key on an axis is one side of a pair: choose the positive or the negative side";
                    return false;
                }
                InputSource pair;
                pair.kind = InputSource::Kind::KeyPair;
                pair.a = -1;
                pair.b = -1;
                if (old && old->kind == InputSource::Kind::KeyPair) pair = *old;
                else if (old) {
                    why = "that source is not a pair of keys";
                    return false;
                }
                (part == SourcePart::Positive ? pair.a : pair.b) = heard.a;
                made = pair;
                break;
            }
            case InputSource::Kind::PadAxis: {
                if (old && old->kind != InputSource::Kind::PadAxis) {
                    why = "that source is not a pad axis";
                    return false;
                }
                // The way the player pushed is the way the axis reads positive; a scale already there keeps its size.
                const float size = old && old->value != 0.0f ? std::fabs(old->value) : 1.0f;
                made.value = heard.value < 0.0f ? -size : size;
                break;
            }
            case InputSource::Kind::PadButton: {
                if (part == SourcePart::Whole) {
                    why = "a pad button on an axis is one side of a pair: choose the positive or the negative side";
                    return false;
                }
                InputSource pair;
                pair.kind = InputSource::Kind::PadButtonPair;
                pair.a = -1;
                pair.b = -1;
                pair.pad = heard.pad;
                if (old && old->kind == InputSource::Kind::PadButtonPair) pair = *old;
                else if (old) {
                    why = "that source is not a pair of pad buttons";
                    return false;
                }
                (part == SourcePart::Positive ? pair.a : pair.b) = heard.a;
                made = pair;
                break;
            }
            default:
                why = "an axis listens to keys, pad buttons and pad axes, not a mouse button";
                return false;
        }
    }

    if (sourceIndex >= 0) binding.sources[static_cast<std::size_t>(sourceIndex)] = made;
    else binding.sources.push_back(made);
    return true;
}

std::string ControlOverridesPath(const std::string& title) {
    const std::filesystem::path folder = UserDataDirectory(title);
    if (folder.empty()) return {};
    return (folder / "controls.inputmap").string();
}

const InputMap& AuthoredInputMap() { return g_authored; }

bool ApplyStartupInputMap(const std::string& manifestMap, bool isGame, const std::string& title, const std::string& overridesPath) {
    namespace fs = std::filesystem;
    g_authored = InputMap{};
    g_haveAuthored = false;

    std::string path = manifestMap;
    if (path.empty()) {
        // A packaged game that names no map has none: nothing to apply, and nothing here may change what it does.
        if (isGame) return false;
        path = "assets/input/default.inputmap";
        if (!AssetIO::IsFile(path)) return false;
    }

    InputMap map;
    std::string error;
    if (!InputMap::Load(path, map, error)) {
        SUPERSONIC_LOG_ERROR("InputMap") << path << ": " << error << " The default bindings stay." << std::endl;
        return false;
    }
    if (!Input::ApplyMap(map)) {
        SUPERSONIC_LOG_ERROR("InputMap") << path << " could not be applied. The default bindings stay." << std::endl;
        return false;
    }
    g_authored = map;
    g_haveAuthored = true;
    SUPERSONIC_LOG_INFO("InputMap") << "Applied " << path << " (" << map.actions.size() << " actions, " << map.axes.size() << " axes)." << std::endl;

    // The player's changes, over the authored map, and only for a game that named one (opt-in: a game with no map has no
    // controls file to find). A file that does not read is logged and ignored whole, never half applied.
    if (isGame && !manifestMap.empty()) {
        const std::string overrides = overridesPath.empty() ? ControlOverridesPath(title) : overridesPath;
        std::error_code ec;
        if (!overrides.empty() && fs::is_regular_file(overrides, ec)) {
            InputMap changes;
            if (!InputMap::Load(overrides, changes, error)) {
                SUPERSONIC_LOG_ERROR("InputMap") << overrides << ": " << error << " The authored map stays." << std::endl;
            } else if (!Input::ApplyMap(map.Overlay(changes))) {
                SUPERSONIC_LOG_ERROR("InputMap") << overrides << " could not be applied. The authored map stays." << std::endl;
            } else {
                SUPERSONIC_LOG_INFO("InputMap") << "Applied the player's controls " << overrides << " (" << changes.actions.size() << " actions, " << changes.axes.size() << " axes changed)." << std::endl;
            }
        }
    }
    return true;
}

namespace {

bool sameStickSettings(const StickProcessing& a, const StickProcessing& b) {
    return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;
}

// The live bindings as the PLAYER made them: without the sources the game's own code added (Input::CodeBoundMap), which a start
// adds again and so are no part of a file the next start reads, and with a stick the code set standing as the authored map has it.
// A name only the code has, and nothing else, goes too. A name the authored map has stays, empty if the player emptied it.
InputMap playersControls(const InputMap& authored) {
    InputMap live = Input::CurrentMap();
    const InputMap code = Input::CodeBoundMap();
    const auto strip = [](std::vector<InputBinding>& list, const std::vector<InputBinding>& added, const std::vector<InputBinding>& base) {
        for (const InputBinding& from : added) {
            const auto binding = std::find_if(list.begin(), list.end(), [&](const InputBinding& b) { return b.name == from.name; });
            if (binding == list.end()) continue;
            for (const InputSource& source : from.sources) {
                const auto at = std::find(binding->sources.begin(), binding->sources.end(), source);
                if (at != binding->sources.end()) binding->sources.erase(at);
            }
            if (binding->sources.empty() && !find(base, from.name)) list.erase(binding);
        }
    };
    strip(live.actions, code.actions, authored.actions);
    strip(live.axes, code.axes, authored.axes);
    for (int i = 0; i < 2; ++i) {
        const Stick stick = i == 0 ? Stick::Left : Stick::Right;
        if (Input::StickSetByCode(stick)) {
            live.sticks[i] = authored.sticks[i];
        } else if (sameStickSettings(live.sticks[i], StickProcessing{}) && !sameStickSettings(authored.sticks[i], StickProcessing{})) {
            // The file has no way to say "the engine's default" (a stick that differs from it is what it records), so this
            // cannot be saved, and the authored stick is what the next start reads.
            SUPERSONIC_LOG_WARN("InputMap") << "The " << (i == 0 ? "left" : "right")
                                            << " stick was put back to the engine's default over an authored stick, which the controls file cannot say; "
                                               "the authored stick returns at the next start." << std::endl;
        }
    }
    return live;
}

} // namespace

bool SaveControlOverrides(const std::string& overridesPath, std::string& error) {
    if (!g_haveAuthored) {
        error = "no authored map was applied at startup, so there is nothing for the controls to differ from";
        return false;
    }
    if (overridesPath.empty()) {
        error = "there is nowhere to save the controls";
        return false;
    }
    InputMap diff;
    if (!ExportPlayerControls(diff, error)) return false;
    std::error_code ec;
    if (diff.IsEmpty()) {
        // Nothing differs from the authored map: the player's file, if there is one, is out of date, and a next start reads none.
        std::filesystem::remove(overridesPath, ec);
        return true;
    }
    return InputMap::Save(diff, overridesPath, error);
}

bool ExportPlayerControls(InputMap& changes, std::string& error) {
    if (!g_haveAuthored) {
        error = "no authored map was applied at startup, so there is nothing for the controls to differ from";
        return false;
    }
    changes = playersControls(g_authored).DiffAgainst(g_authored);
    return true;
}

bool ImportPlayerControls(const InputMap& changes, std::string& error) {
    if (!g_haveAuthored) {
        error = "no authored map was applied at startup, so there is nothing for the controls to change";
        return false;
    }
    // Through ApplyMapKeepingBinds, as a reset is: what the game's own code bound stays bound, and a replay refuses it.
    if (!Input::ApplyMapKeepingBinds(g_authored.Overlay(changes))) {
        error = "the controls could not be applied (a replay is running)";
        return false;
    }
    return true;
}

bool ResetControlOverrides(const std::string& overridesPath, std::string& error) {
    if (!g_haveAuthored) {
        error = "no authored map was applied at startup";
        return false;
    }
    std::error_code ec;
    if (!overridesPath.empty()) std::filesystem::remove(overridesPath, ec);
    if (!Input::ApplyMapKeepingBinds(g_authored)) {
        error = "the authored map could not be applied (a replay is running)";
        return false;
    }
    return true;
}

} // namespace Supersonic
