#include "core/UIFonts.hpp"
#include "core/AssetIO.hpp"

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

uint32_t be16(const std::vector<char>& bytes, uint64_t at) {
    return (uint32_t(static_cast<unsigned char>(bytes[at])) << 8) | uint32_t(static_cast<unsigned char>(bytes[at + 1]));
}
uint32_t be32(const std::vector<char>& bytes, uint64_t at) {
    return (be16(bytes, at) << 16) | be16(bytes, at + 2);
}

// The tags of a font that holds outlines: TrueType, OpenType with CFF, and an old Mac TrueType.
bool isSfntTag(uint32_t tag) {
    return tag == 0x00010000u || tag == 0x4F54544Fu /* OTTO */ || tag == 0x74727565u /* true */;
}

// A table's name as a person can read it in a log line.
std::string tagText(const std::vector<char>& bytes, uint64_t at) {
    std::string text;
    for (uint64_t i = 0; i < 4; ++i) {
        const char c = bytes[at + i];
        text += (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    return text;
}

// Why these bytes are not a font stb_truetype can be given, or an empty string when they look like one.
//
// ImGui's loader (stb_truetype) trusts what it is handed. It reads the table directory, then every table, at the offsets the file states and not one byte of the buffer's length
// is known to it, so a file that begins like a font and stops early (a copy that was interrupted, a download that did not finish) is read past its end, and a text file saved as
// .ttf is read as a table directory of garbage. A file whose bytes ImGui cannot parse is, in a build with asserts on, an abort rather than an answer, and AddFontFromMemoryTTF
// asserts on a size of 100 bytes or fewer before it looks at anything. So the file is checked HERE, with its name to hand, before ImGui sees a byte of it:
//   - more than 100 bytes (ImGui's own floor), and under 2 GiB (the size is an int);
//   - one of the four first words a font has: TrueType, OTTO, `true`, or `ttcf` (a collection, whose first font is the one used: its version, its count and the offset of the
//     first font are checked, and then that font's own first word);
//   - the table directory lies inside the file, and so does EVERY table it lists, the sum of an offset and a length taken in 64 bits so that it cannot wrap;
//   - the tables stb_truetype cannot open a font without are there (cmap, head, hhea, hmtx, maxp, and loca beside glyf or else a CFF table), and the ones whose first bytes it reads
//     whatever the glyph (head, hhea, maxp, and the cmap's list of records) are as long as those reads are.
// What it does NOT say: that the inside of a table is right. A font whose tables have the right sizes and wrong contents (an offset in its loca that points past its glyf, an
// outline that claims more points than it holds) is read by stb_truetype as it is read for every user of it, and a game ships fonts it chose. What stays held is what a person meets:
// a file that is half there, and a file that is not a font at all.
std::string whyNotAFont(const std::vector<char>& bytes) {
    const uint64_t size = bytes.size();
    if (size <= 100) return "it is too short to be a font";
    if (size > 0x7FFFFFFFull) return "it is too large to be a font";

    uint64_t start = 0;   // where the font whose tables are used begins: 0, or the first font of a collection
    const uint32_t tag = be32(bytes, 0);
    if (tag == 0x74746366u /* ttcf */) {
        const uint32_t version = be32(bytes, 4);
        if (version != 0x00010000u && version != 0x00020000u) return "it is a collection of a version nothing reads";
        const uint32_t count = be32(bytes, 8);
        if (count == 0) return "it is a collection that holds no font";
        if (12 + 4ull * count > size) return "its list of fonts runs past the end of the file";
        start = be32(bytes, 12);
        if (start + 12 > size) return "its first font starts past the end of the file";
        if (!isSfntTag(be32(bytes, start))) return "its first font does not start like a font";
    } else if (!isSfntTag(tag)) {
        return "it does not start like a font";
    }

    const uint32_t tables = be16(bytes, start + 4);
    if (start + 12 + 16ull * tables > size) return "its table directory runs past the end of the file";

    struct Table {
        bool found{false};
        uint64_t offset{0};
        uint64_t length{0};
    };
    Table cmap, head, hhea, hmtx, maxp, glyf, loca, cff;
    for (uint32_t i = 0; i < tables; ++i) {
        const uint64_t record = start + 12 + 16ull * i;
        const std::string name = tagText(bytes, record);
        const uint64_t offset = be32(bytes, record + 8);
        const uint64_t length = be32(bytes, record + 12);
        if (offset + length > size) return "the '" + name + "' table runs past the end of the file";
        Table* wanted = name == "cmap" ? &cmap : name == "head" ? &head : name == "hhea" ? &hhea : name == "hmtx" ? &hmtx : name == "maxp" ? &maxp
                        : name == "glyf" ? &glyf : name == "loca" ? &loca : name == "CFF " ? &cff : nullptr;
        if (wanted != nullptr && !wanted->found) *wanted = Table{true, offset, length};   // the first of a name, as stb_truetype finds it
    }

    if (!cmap.found) return "it has no 'cmap' table";
    if (!head.found) return "it has no 'head' table";
    if (!hhea.found) return "it has no 'hhea' table";
    if (!hmtx.found) return "it has no 'hmtx' table";
    if (!maxp.found) return "it has no 'maxp' table";   // stb_truetype would take 65535 glyphs for a font without one, and read a glyph's location past the table that holds it
    if (glyf.found) {
        if (!loca.found) return "it has no 'loca' table";
    } else if (!cff.found) {
        return "it has no 'CFF ' table";
    }

    if (head.length < 54) return "the 'head' table is too short";
    if (hhea.length < 36) return "the 'hhea' table is too short";
    if (maxp.length < 6) return "the 'maxp' table is too short";
    if (cmap.length < 4 || cmap.length < 4 + 8ull * be16(bytes, cmap.offset + 2)) return "the 'cmap' table is too short";
    return std::string();
}

bool readFile(const std::string& path, std::vector<char>& out) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) return false;
    out.assign(std::istreambuf_iterator<char>(*file), std::istreambuf_iterator<char>());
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
    // Asking for what is already so costs nothing: the same name with the same files, while the face is built or waiting to be, is left as it is. (Each build puts another copy
    // of every file into the atlas, which never gives one back, so a game that defines its faces at every level load would grow by a font file each time.) A face that was
    // attempted and could not be built (no file of it was usable) is not "so": defining it again with the same files is how a game asks for another try.
    if (found != all.end() && found->second.files == files && (found->second.queued || found->second.font != nullptr)) return true;
    if (found == all.end()) order().push_back(name);
    Face& face = all[name];
    face.files = files;
    face.font = nullptr;
    face.queued = true;
    ++g_generation;
    return true;
}

std::vector<std::string> Table::Files() const {
    std::vector<std::string> files;
    std::set<std::string> seen;
    for (const auto& [name, list] : faces) {
        for (const std::string& file : list) {
            if (seen.insert(file).second) files.push_back(file);
        }
    }
    return files;
}

Table ReadTable(const std::string& path) {
    Table result;
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) {
        result.message = "the font table '" + path + "' cannot be opened";
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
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

    result.hasFonts = true;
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
        result.faces.emplace_back(name, std::move(files));
    }
    result.ok = true;
    return result;
}

TableResult LoadTable(const std::string& path) {
    TableResult result;
    const Table table = ReadTable(path);
    result.message = table.message;
    if (!table.hasFonts) return result;

    tablePath() = path;
    // The faces before a bad one are defined, as they always were.
    for (const auto& [name, files] : table.faces) {
        Define(name, files);   // cannot be refused: the name and every file name were checked above
        ++result.faces;
    }
    result.ok = table.ok;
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
            if (const std::string why = whyNotAFont(bytes); !why.empty()) {
                if (reported().insert(path).second) {
                    SUPERSONIC_LOG_ERROR("UIFonts") << "Face '" << name << "': '" << path << "' is not a font file (" << why << ")"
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
            // A file the checks above let through and stb_truetype will not open (a character map that names no encoding it reads) is, to ImGui, a user error: a debug-log line
            // and a null answer, and in a build with asserts on an assertion that stops the process. It is a file and not a bug, and this log says it with the file's name, so ImGui
            // is asked, for this one call, neither to abort nor to say it a second time.
            const bool assertsWere = io.ConfigErrorRecoveryEnableAssert;
            const bool logWas = io.ConfigErrorRecoveryEnableDebugLog;
            io.ConfigErrorRecoveryEnableAssert = false;
            io.ConfigErrorRecoveryEnableDebugLog = false;
            ImFont* added = io.Fonts->AddFontFromMemoryTTF(memory, static_cast<int>(bytes.size()), 0.0f, &config);
            io.ConfigErrorRecoveryEnableAssert = assertsWere;
            io.ConfigErrorRecoveryEnableDebugLog = logWas;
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
        if (!AssetIO::IsFile(file)) missing.push_back(file);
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
