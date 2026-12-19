#include "core/AssetRefs.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <utility>

#include "core/AssetDatabase.hpp"
#include "core/AssetWatcher.hpp"
#include "core/Components.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/SoundCue.hpp"

namespace Supersonic {

// The table. One line per path field of a component: the component, the expression on it, the struct and member a header declares it as (they differ for the
// members of UIStateSkin), the kind, the tier and the colour space. THE ONLY PLACE a path field is listed: the rows below and the visits are both made from
// these lines, and FindDrift holds the lines to the headers.
#define SUPERSONIC_ASSET_COMPONENT_ROWS(X)                                                                           \
    X(MeshComponent, filePath, MeshComponent, filePath, Mesh, Standard, None)                                         \
    X(MaterialComponent, albedoTexturePath, MaterialComponent, albedoTexturePath, Texture, Standard, Color)           \
    X(MaterialComponent, normalTexturePath, MaterialComponent, normalTexturePath, Texture, Standard, Data)            \
    X(MaterialComponent, ormTexturePath, MaterialComponent, ormTexturePath, Texture, Standard, Data)                  \
    X(MaterialComponent, overlayTexturePath, MaterialComponent, overlayTexturePath, Texture, Bulk, Color)             \
    X(MaterialComponent, glossTexturePath, MaterialComponent, glossTexturePath, Texture, Standard, Data)              \
    X(MaterialComponent, materialPath, MaterialComponent, materialPath, Material, Standard, None)                     \
    X(ConvexHullColliderComponent, sourcePath, ConvexHullColliderComponent, sourcePath, Hull, Standard, None)         \
    X(AudioSourceComponent, soundFile, AudioSourceComponent, soundFile, Audio, Standard, None)                        \
    X(AudioSourceComponent, cue, AudioSourceComponent, cue, SoundCue, Standard, None)                                 \
    X(ReflectionProbeComponent, hdriPath, ReflectionProbeComponent, hdriPath, Environment, Standard, None)            \
    X(UIImageComponent, path, UIImageComponent, path, UIImage, Standard, None)                                        \
    X(UIButtonComponent, skin.normal, UIStateSkin, normal, UIImage, Standard, None)                                   \
    X(UIButtonComponent, skin.hover, UIStateSkin, hover, UIImage, Standard, None)                                     \
    X(UIButtonComponent, skin.pressed, UIStateSkin, pressed, UIImage, Standard, None)                                 \
    X(UIButtonComponent, skin.disabled, UIStateSkin, disabled, UIImage, Standard, None)                               \
    X(UIButtonComponent, skin.focused, UIStateSkin, focused, UIImage, Standard, None)                                 \
    X(UIToggleComponent, onImage, UIToggleComponent, onImage, UIImage, Standard, None)                                \
    X(UIToggleComponent, offImage, UIToggleComponent, offImage, UIImage, Standard, None)                              \
    X(UISliderComponent, trackImage, UISliderComponent, trackImage, UIImage, Standard, None)                          \
    X(UISliderComponent, fillImage, UISliderComponent, fillImage, UIImage, Standard, None)                            \
    X(UISliderComponent, handleImage, UISliderComponent, handleImage, UIImage, Standard, None)

// The same for what lives in the registry's context instead of on an entity.
#define SUPERSONIC_ASSET_CONTEXT_ROWS(X) \
    X(EnvironmentSettings, hdriPath, EnvironmentSettings, hdriPath, Environment, Standard, None)

namespace {

constexpr AssetRefRow kRows[] = {
#define SUPERSONIC_ROW(Comp, expr, DeclStruct, declField, kind, tier, space)                                          \
    {#Comp, #expr, #DeclStruct, #declField, AssetKind::kind, AssetTier::tier, TextureSpace::space, false, false},
    SUPERSONIC_ASSET_COMPONENT_ROWS(SUPERSONIC_ROW)
#undef SUPERSONIC_ROW
#define SUPERSONIC_ROW(Comp, expr, DeclStruct, declField, kind, tier, space)                                          \
    {#Comp, #expr, #DeclStruct, #declField, AssetKind::kind, AssetTier::tier, TextureSpace::space, false, true},
    SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_ROW)
#undef SUPERSONIC_ROW
    // The clips a cue names. Read out of the cue file, so nothing here declares them and nothing may rewrite them: the cue's author moves a clip.
    {"AudioSourceComponent", "cue->clips", "", "", AssetKind::Audio, AssetTier::Standard, TextureSpace::None, true, false},
};

// The members the lint finds that are NOT asset paths, each with why. A member added here is a decision that the engine never reads its file.
constexpr AssetRefs::AssetRefExemption kExemptions[] = {
    {"AudioSourceComponent", "finishedFile", "runtime: a copy of soundFile once it has played to its end; not serialised, not hashed"},
    {"AudioSourceComponent", "cueClip", "runtime: the clip a cue chose; the cue's clips are the derived row"},
    {"AudioSourceComponent", "finishedCue", "runtime: a copy of cue once its one sound has played"},
    {"AnimatorComponent", "blendFromClip", "a clip NAME inside the animator's own asset, not a file"},
    {"AnimatorComponent", "activeClip", "a clip NAME inside the animator's own asset, not a file"},
};

bool wants(const AssetRefRow& row, const AssetRefOptions& options) {
    if (row.derived && !options.derived) return false;
    if (row.tier == AssetTier::Bulk && !options.bulk) return false;
    return true;
}

} // namespace

const char* AssetKindName(AssetKind kind) {
    switch (kind) {
        case AssetKind::Mesh: return "Mesh";
        case AssetKind::Hull: return "Hull";
        case AssetKind::Texture: return "Texture";
        case AssetKind::UIImage: return "UIImage";
        case AssetKind::Material: return "Material";
        case AssetKind::Audio: return "Audio";
        case AssetKind::SoundCue: return "SoundCue";
        case AssetKind::Environment: return "Environment";
    }
    return "?";
}

namespace AssetRefs {

std::span<const AssetRefRow> Table() { return kRows; }

std::span<const AssetRefExemption> Exemptions() { return kExemptions; }

void ForEach(entt::registry& registry, const std::function<void(const AssetRef&)>& fn, const AssetRefOptions& options) {
    size_t index = 0;
#define SUPERSONIC_VISIT(Comp, expr, DeclStruct, declField, kind, tier, space)                                        \
    {                                                                                                                 \
        const AssetRefRow& row = kRows[index++];                                                                      \
        if (wants(row, options)) {                                                                                    \
            for (auto [entity, component] : registry.view<Comp>().each()) {                                           \
                if (!component.expr.empty()) fn(AssetRef{row, entity, component.expr});                              \
            }                                                                                                         \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_COMPONENT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT
#define SUPERSONIC_VISIT(Comp, expr, DeclStruct, declField, kind, tier, space)                                        \
    {                                                                                                                 \
        const AssetRefRow& row = kRows[index++];                                                                      \
        if (wants(row, options)) {                                                                                    \
            if (const Comp* component = registry.ctx().find<Comp>()) {                                                \
                if (!component->expr.empty()) fn(AssetRef{row, entt::null, component->expr});                        \
            }                                                                                                         \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT

    // The derived row: each cue source's cue file names the clips it plays, so those are watched and fetched too.
    const AssetRefRow& clipsRow = kRows[index++];
    if (wants(clipsRow, options)) {
        for (auto [entity, source] : registry.view<AudioSourceComponent>().each()) {
            if (source.cue.empty()) continue;
            const SoundCue* cue = SoundCueLibrary::For(registry).Acquire(source.cue);
            if (!cue) continue;
            for (const SoundCueClip& clip : cue->clips) {
                if (!clip.path.empty()) fn(AssetRef{clipsRow, entity, clip.path});
            }
        }
    }
}

void ForEachMutable(entt::registry& registry, const std::function<void(AssetRefEdit&)>& fn) {
    size_t index = 0;
#define SUPERSONIC_VISIT(Comp, expr, DeclStruct, declField, kind, tier, space)                                        \
    {                                                                                                                 \
        const AssetRefRow& row = kRows[index++];                                                                      \
        for (auto [entity, component] : registry.view<Comp>().each()) {                                               \
            if (component.expr.empty()) continue;                                                                     \
            AssetRefEdit edit{row, entity, component.expr};                                                           \
            fn(edit);                                                                                                 \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_COMPONENT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT
#define SUPERSONIC_VISIT(Comp, expr, DeclStruct, declField, kind, tier, space)                                        \
    {                                                                                                                 \
        const AssetRefRow& row = kRows[index++];                                                                      \
        if (Comp* component = registry.ctx().find<Comp>()) {                                                          \
            if (!component->expr.empty()) {                                                                           \
                AssetRefEdit edit{row, entt::null, component->expr};                                                  \
                fn(edit);                                                                                             \
            }                                                                                                         \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT
    // The derived row has no visit here: it is read out of an asset this does not own.
}

std::vector<CollectedAssetRef> Collect(entt::registry& registry, const AssetRefOptions& options) {
    std::vector<CollectedAssetRef> out;
    ForEach(registry, [&](const AssetRef& ref) { out.push_back({ref.path, &ref.row, ref.entity}); }, options);
    return out;
}

size_t WatchAll(entt::registry& registry, AssetWatcher& watcher, const WatchPolicy& policy) {
    size_t named = 0;
    AssetRefOptions options;
    options.bulk = policy.bulk;
    options.derived = true;
    ForEach(registry, [&](const AssetRef& ref) {
        watcher.Watch(ref.path);
        ++named;
        if (policy.meta && (ref.row.kind == AssetKind::Texture || ref.row.kind == AssetKind::UIImage)) {
            watcher.Watch(AssetDatabase::MetaPathFor(ref.path));
        }
    }, options);
    return named;
}

// ---- The lint ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Member {
    std::string header;
    std::string structName;
    std::string name;
    std::string type;
};

bool endsWithOneOf(const std::string& lower, std::initializer_list<const char*> suffixes) {
    for (const char* suffix : suffixes) {
        const std::string s = suffix;
        if (lower.size() >= s.size() && lower.compare(lower.size() - s.size(), s.size(), s) == 0) return true;
    }
    return false;
}

// The text with its comments and its preprocessor lines taken out (a `#include` has no `;` to end it, and would be glued to the statement after it).
std::string stripComments(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    bool lineStart = true;
    while (i < text.size()) {
        if (lineStart && text[i] == '#') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n') lineStart = false;
        if (text[i] == '\n') lineStart = true;
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
        } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) ++i;
            i += 2;
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

// The string-like members of every struct or class in `text`: the text is walked once, a statement at a time, with a stack of the scopes it is inside (a
// struct by name, anything else by nothing), so a local of an inline function and a member of a nested enum are not members.
std::vector<Member> membersOf(const HeaderText& header) {
    static const std::regex declaration(
        R"(^\s*(?:(?:inline|mutable|const)\s+)*(std::string|std::filesystem::path|std::vector<std::string>)\s+(\w+)\s*(?:=[^;{}]*)?$)");
    static const std::regex structHead(R"(\b(?:struct|class)\s+(\w+)\b[^()]*$)");
    static const std::regex enumHead(R"(\benum\b)");
    static const std::regex staticMember(R"(\bstatic\b)");
    static const std::regex accessSpecifier(R"(\b(?:public|private|protected)\s*:)");

    const std::string text = stripComments(header.text);
    std::vector<Member> members;
    std::vector<std::string> scopes;   // "" for a scope that is not a struct
    std::string statement;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"') {
            size_t j = i + 1;
            while (j < text.size() && text[j] != '"') j += (text[j] == '\\') ? 2 : 1;
            statement += "\"\"";
            i = j + 1;
            continue;
        }
        if (c == '{') {
            std::smatch match;
            statement = std::regex_replace(statement, accessSpecifier, "");
            if (!scopes.empty() && !scopes.back().empty() && std::regex_match(statement, match, declaration)) {
                // `std::string name{...};`: a member's initialiser, not a scope.
                int depth = 1;
                size_t j = i + 1;
                while (j < text.size() && depth > 0) {
                    if (text[j] == '{') ++depth;
                    else if (text[j] == '}') --depth;
                    ++j;
                }
                i = j;
                continue;
            }
            std::smatch head;
            const bool isEnum = std::regex_search(statement, enumHead);
            scopes.push_back(!isEnum && std::regex_search(statement, head, structHead) ? head[1].str() : std::string());
            statement.clear();
            ++i;
            continue;
        }
        if (c == '}') {
            if (!scopes.empty()) scopes.pop_back();
            statement.clear();
            ++i;
            continue;
        }
        if (c == ';') {
            std::smatch match;
            statement = std::regex_replace(statement, accessSpecifier, "");
            if (!scopes.empty() && !scopes.back().empty() && std::regex_match(statement, match, declaration) &&
                !std::regex_search(statement, staticMember)) {
                members.push_back({header.name, scopes.back(), match[2].str(), match[1].str()});
            }
            statement.clear();
            ++i;
            continue;
        }
        statement.push_back(c);
        ++i;
    }
    return members;
}

bool looksLikeAPath(const Member& member) {
    if (member.structName == "UIStateSkin") return true;
    std::string lower = member.name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    // The singular too: a `std::vector<std::string>` of them is named in the plural (`extraTextures`, `meshes`).
    const std::initializer_list<const char*> suffixes = {"path", "file", "texture", "image", "hdri", "cue", "clip", "sound", "mesh", "material", "prefab", "scene", "atlas", "sheet"};
    if (endsWithOneOf(lower, suffixes)) return true;
    if (lower.size() > 2 && lower.compare(lower.size() - 2, 2, "es") == 0 && endsWithOneOf(lower.substr(0, lower.size() - 2), suffixes)) return true;
    return lower.size() > 1 && lower.back() == 's' && endsWithOneOf(lower.substr(0, lower.size() - 1), suffixes);
}

} // namespace

std::vector<std::string> FindDrift(const std::vector<HeaderText>& headers) {
    return FindDrift(headers, Table(), Exemptions());
}

std::vector<std::string> FindDrift(const std::vector<HeaderText>& headers, std::span<const AssetRefRow> rows,
                                   std::span<const AssetRefExemption> exemptions) {
    std::vector<std::string> problems;
    std::set<std::pair<std::string, std::string>> declared;   // every string-like member of every header, listed or not
    std::set<std::pair<std::string, std::string>> listed;
    for (const AssetRefRow& row : rows) {
        if (row.declaredStruct[0] != '\0') listed.insert({row.declaredStruct, row.declaredField});
    }
    for (const AssetRefExemption& exemption : exemptions) listed.insert({exemption.declaredStruct, exemption.declaredField});

    for (const HeaderText& header : headers) {
        for (const Member& member : membersOf(header)) {
            declared.insert({member.structName, member.name});
            if (looksLikeAPath(member) && !listed.count({member.structName, member.name})) {
                problems.push_back(member.header + ": " + member.structName + "::" + member.name + " (" + member.type +
                                   ") looks like an asset path and is neither a row of AssetRefs::Table nor on the exemption list");
            }
        }
    }
    for (const AssetRefRow& row : rows) {
        if (row.declaredStruct[0] != '\0' && !declared.count({row.declaredStruct, row.declaredField})) {
            problems.push_back(std::string("AssetRefs::Table names ") + row.declaredStruct + "::" + row.declaredField + " and no header declares it");
        }
    }
    for (const AssetRefExemption& exemption : exemptions) {
        if (!declared.count({exemption.declaredStruct, exemption.declaredField})) {
            problems.push_back(std::string("the exemption list names ") + exemption.declaredStruct + "::" + exemption.declaredField +
                               " and no header declares it");
        }
    }
    return problems;
}

} // namespace AssetRefs

} // namespace Supersonic
