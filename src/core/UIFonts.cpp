#include "core/UIFonts.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#include "imgui.h"
#include "imgui_internal.h"   // AddContextHook: how a context that goes away tells us its fonts went with it

#include "core/Json.hpp"
#include "core/Log.hpp"

namespace Supersonic {
namespace UIFonts {

namespace {

namespace fs = std::filesystem;

struct Face {
    std::vector<std::string> files;
    ImFont* font{nullptr};
    bool queued{true};
};

// By name, so Names() is sorted for free. Process-wide, like the ImGui context it is built into.
std::map<std::string, Face>& faces() {
    static std::map<std::string, Face> all;
    return all;
}
// The order they were defined in, for Files().
std::vector<std::string>& order() {
    static std::vector<std::string> names;
    return names;
}
std::string& tablePath() {
    static std::string path;
    return path;
}
// Files already reported unreadable, so a file that is missing is one line and not one a frame.
std::set<std::string>& reported() {
    static std::set<std::string> files;
    return files;
}
ImGuiContext*& builtInto() {
    static ImGuiContext* context = nullptr;
    return context;
}
// The contexts we hold a hook on, so a context is hooked once.
ImGuiContext*& hookedContext() {
    static ImGuiContext* context = nullptr;
    return context;
}
uint32_t g_generation = 0;

// The context's own shutdown tells us its atlas is gone: every ImFont handed out for it went with it. A comparison of the context's ADDRESS would not: a context
// made after another was destroyed may well be allocated where the first was, and its fonts would be believed built.
void onContextShutdown(ImGuiContext* context, ImGuiContextHook*) {
    if (hookedContext() == context) hookedContext() = nullptr;
    if (builtInto() == context) builtInto() = nullptr;   // the next flush, into whatever context is then current, builds every face afresh
}

// The four things a font file starts with (TrueType, OpenType with CFF, an old Mac TrueType, a collection). ImGui's loader asserts on bytes that are not a font
// rather than answering no, so a file that is plainly not one (a text file saved as .ttf, an HTML error page) is turned away here, with its name, instead of
// reaching it. A file with the right first bytes and nothing behind them is still ImGui's to refuse.
bool looksLikeAFont(const std::vector<char>& bytes) {
    if (bytes.size() < 12) return false;
    const auto at = [&bytes](size_t i) { return static_cast<unsigned char>(bytes[i]); };
    const uint32_t tag = (uint32_t(at(0)) << 24) | (uint32_t(at(1)) << 16) | (uint32_t(at(2)) << 8) | uint32_t(at(3));
    return tag == 0x00010000u || tag == 0x4F54544Fu /* OTTO */ || tag == 0x74727565u /* true */ || tag == 0x74746366u /* ttcf */;
}

bool readFile(const std::string& path, std::vector<char>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !out.empty();
}

} // namespace

bool Define(const std::string& name, const std::vector<std::string>& files) {
    if (name.empty() || files.empty()) return false;
    for (const std::string& file : files) {
        if (file.empty()) return false;
    }
    auto& all = faces();
    const auto found = all.find(name);
    if (found == all.end()) order().push_back(name);
    Face& face = all[name];
    face.files = files;
    face.font = nullptr;
    face.queued = true;
    ++g_generation;
    return true;
}

TableResult LoadTable(const std::string& path) {
    TableResult result;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        result.message = "the font table '" + path + "' cannot be opened";
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error) || !root.IsObject()) {
        result.message = "the font table '" + path + "' is not a JSON object" + (error.empty() ? "" : ": " + error);
        return result;
    }
    if (!root.Has("Fonts") || !root["Fonts"].IsObject()) {
        result.message = "the font table '" + path + "' has no \"Fonts\" object";
        return result;
    }

    tablePath() = path;
    const fs::path folder = fs::path(path).parent_path();
    for (const auto& [name, list] : root["Fonts"].AsObject()) {
        if (name.empty()) {
            result.message = "the font table '" + path + "' has a face with no name";
            return result;
        }
        std::vector<std::string> files;
        bool good = list.IsArray() && !list.AsArray().empty();
        if (good) {
            for (const Json::Value& item : list.AsArray()) {
                if (!item.IsString() || item.AsString("").empty()) {
                    good = false;
                    break;
                }
                const fs::path given = item.AsString("");
                files.push_back(given.is_absolute() ? given.generic_string() : (folder / given).generic_string());
            }
        }
        if (!good) {
            result.message = "the font table '" + path + "' face '" + name + "' is not a non-empty list of file names";
            return result;
        }
        Define(name, files);   // cannot be refused: the name and every file name were checked above
        ++result.faces;
    }
    result.ok = true;
    return result;
}

void FlushPending() {
    ImGuiContext* context = ImGui::GetCurrentContext();
    if (context == nullptr) return;
    auto& all = faces();

    // A face built into an ImGui context that is gone is not built: its ImFont went with the atlas. (A suite makes and destroys contexts; a process that does
    // it twice must not hand out a pointer into the first.)
    if (hookedContext() != context) {
        ImGuiContextHook hook;
        hook.Type = ImGuiContextHookType_Shutdown;
        hook.Callback = &onContextShutdown;
        ImGui::AddContextHook(context, &hook);
        hookedContext() = context;
    }
    if (builtInto() != context) {
        builtInto() = context;
        for (auto& [name, face] : all) {
            if (face.font != nullptr || !face.queued) {
                face.font = nullptr;
                face.queued = true;
            }
        }
    }

    bool any = false;
    for (const auto& name : order()) {
        Face& face = all[name];
        if (!face.queued) continue;
        face.queued = false;
        any = true;

        ImGuiIO& io = ImGui::GetIO();
        // The default font must exist BEFORE the first face of ours does: ImGui takes the first font of the atlas as the default for every piece of text that
        // names none, and a game with no editor fonts has none yet (ImGui makes its own at the first frame). Without this the first face of the table would
        // become every unnamed label's font, which is the one thing an empty `font` promises not to change.
        if (io.Fonts->Fonts.Size == 0) io.Fonts->AddFontDefault();

        ImFont* primary = nullptr;
        for (const std::string& path : face.files) {
            std::vector<char> bytes;
            if (!readFile(path, bytes)) {
                if (reported().insert(path).second) {
                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face '" << name << "': the font file '" << path << "' cannot be read"
                                                    << (primary != nullptr ? "; the face is built without it." : ".") << std::endl;
                }
                continue;
            }
            if (!looksLikeAFont(bytes)) {
                if (reported().insert(path).second) {
                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face '" << name << "': '" << path << "' is not a font file"
                                                    << (primary != nullptr ? "; the face is built without it." : ".") << std::endl;
                }
                continue;
            }
            // Handed to the atlas, which owns and frees it (FontDataOwnedByAtlas), so it is made by ImGui's own allocator.
            void* memory = ImGui::MemAlloc(bytes.size());
            std::memcpy(memory, bytes.data(), bytes.size());
            ImFontConfig config;
            config.FontDataOwnedByAtlas = true;
            config.MergeMode = primary != nullptr;   // later files go under the first: ImGui falls back file by file for a code point
            std::snprintf(config.Name, sizeof(config.Name), "%s", (name + ":" + fs::path(path).filename().string()).c_str());
            ImFont* added = io.Fonts->AddFontFromMemoryTTF(memory, static_cast<int>(bytes.size()), 0.0f, &config);
            if (added == nullptr) {
                if (reported().insert(path).second) {
                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face '" << name << "': '" << path << "' is not a font ImGui can read." << std::endl;
                }
                continue;
            }
            if (primary == nullptr) primary = added;
        }
        face.font = primary;
    }
    if (any) ++g_generation;
}

ImFont* Resolve(const std::string& name) {
    if (name.empty()) return nullptr;
    const auto found = faces().find(name);
    if (found == faces().end()) return nullptr;
    if (builtInto() != ImGui::GetCurrentContext()) return nullptr;   // built into another context (or none)
    return found->second.font;
}

bool Has(const std::string& name) {
    return faces().find(name) != faces().end();
}

std::vector<std::string> Names() {
    std::vector<std::string> names;
    for (const auto& [name, face] : faces()) names.push_back(name);
    return names;
}

std::vector<std::string> Files() {
    std::vector<std::string> files;
    std::set<std::string> seen;
    for (const std::string& name : order()) {
        const auto found = faces().find(name);
        if (found == faces().end()) continue;
        for (const std::string& file : found->second.files) {
            if (seen.insert(file).second) files.push_back(file);
        }
    }
    return files;
}

std::vector<std::string> MissingFiles() {
    std::vector<std::string> missing;
    for (const std::string& file : Files()) {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) missing.push_back(file);
    }
    return missing;
}

const std::string& TablePath() {
    return tablePath();
}

uint32_t Generation() {
    return g_generation;
}

void Reset() {
    faces().clear();
    order().clear();
    tablePath().clear();
    reported().clear();
    builtInto() = nullptr;   // (the hook on a live context stays: it is cleared when that context goes)
    ++g_generation;
}

} // namespace UIFonts
} // namespace Supersonic
