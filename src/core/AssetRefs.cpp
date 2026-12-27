#include "core/AssetRefs.hpp"

#include "core/AnimationGraphSystem.hpp"
#include "core/RagdollSystem.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/AssetDatabase.hpp"
#include "core/EntityIds.hpp"
#include "core/SceneMembership.hpp"
#include "core/AssetWatcher.hpp"
#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/RenderTextures.hpp"
#include "core/SoundCue.hpp"
#include "core/WeaponEffects.hpp"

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
    X(MaterialComponent, emissiveTexturePath, MaterialComponent, emissiveTexturePath, Texture, Standard, Color)       \
    X(MaterialComponent, soilBlend.weightMapPath, SoilBlend, weightMapPath, Texture, Standard, Data)                  \
    X(MaterialComponent, soilBlend.soilAPath, SoilBlend, soilAPath, Texture, Standard, Color)                         \
    X(MaterialComponent, soilBlend.soilBPath, SoilBlend, soilBPath, Texture, Standard, Color)                         \
    X(MaterialComponent, soilBlend.soilCPath, SoilBlend, soilCPath, Texture, Standard, Color)                         \
    X(MaterialComponent, soilBlend.soilDPath, SoilBlend, soilDPath, Texture, Standard, Color)                         \
    X(MaterialComponent, materialPath, MaterialComponent, materialPath, Material, Standard, None)                     \
    X(MaterialComponent, surfaceShaderPath, MaterialComponent, surfaceShaderPath, SurfaceShader, Standard, None)     \
    X(ParticleEmitterComponent, texturePath, ParticleEmitterComponent, texturePath, Texture, Standard, Color)         \
    X(BeamComponent, texturePath, BeamComponent, texturePath, Texture, Standard, Color)                               \
    X(DecalComponent, materialPath, DecalComponent, materialPath, Material, Standard, None)                           \
    X(ConvexHullColliderComponent, sourcePath, ConvexHullColliderComponent, sourcePath, Hull, Standard, None)         \
    X(HeightfieldColliderComponent, sourcePath, HeightfieldColliderComponent, sourcePath, Heightmap, Standard, None)  \
    X(MeshColliderComponent, sourcePath, MeshColliderComponent, sourcePath, CollisionMesh, Standard, None)          \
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
    X(UISliderComponent, handleImage, UISliderComponent, handleImage, UIImage, Standard, None)                        \
    X(AnimationGraphComponent, graphPath, AnimationGraphComponent, graphPath, AnimationGraph, Standard, None)          \
    X(RagdollComponent, definitionPath, RagdollComponent, definitionPath, Ragdoll, Standard, None)                    \
    X(WeaponFeedbackComponent, surfaceTable, WeaponFeedbackComponent, surfaceTable, SurfaceTable, Standard, None)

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
    // A level of detail's meshes (HK3): a LIST, which no macro row can name, so the two visits below walk it themselves.
    {"LodComponent", "levels[].filePath", "LodLevel", "filePath", AssetKind::Mesh, AssetTier::Standard, TextureSpace::None, false, false},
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
    {"WeaponFeedbackComponent", "muzzlePrefab", "a prefab, which has no asset kind: the Effects world reads it by its path, as Effects::Play's caller does (HP9)"},
    {"WeaponFeedbackComponent", "casingPrefab", "a prefab, as muzzlePrefab is: the Effects world reads it by its path (HP9)"},
    {"EjectSite", "prefab", "runtime: WeaponEffects::Eject's argument, copied from casingPrefab or set by a game's code; never serialised"},
    {"ImpactSite", "table", "runtime: WeaponEffects::Impact's argument, copied from a surfaceTable field or set by a game's code; never serialised"},
    {"DecalSpawn", "material", "runtime: what Decals::Place or DecalPool::Spawn is asked for; a placed DecalComponent's materialPath is the row"},
    {"DecalLook", "material", "runtime: the path a look was read from, held by the pool and dropped with the scene"},
    {"EffectsWorld", "m_tables", "runtime: the surface tables the effects world has read, by path; reloaded through AssetReload, never serialised"},
};

// Whether a path names a file: not empty, and not a render texture ("rt:<name>", core/RenderTextures.hpp), which is nothing to watch, fetch, package or move.
bool isFile(const std::string& path) { return !path.empty() && !RenderTextures::IsPath(path); }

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
        case AssetKind::Heightmap: return "Heightmap";
        case AssetKind::Texture: return "Texture";
        case AssetKind::UIImage: return "UIImage";
        case AssetKind::Material: return "Material";
        case AssetKind::Audio: return "Audio";
        case AssetKind::SoundCue: return "SoundCue";
        case AssetKind::Environment: return "Environment";
        case AssetKind::SurfaceShader: return "SurfaceShader";
        case AssetKind::CollisionMesh: return "CollisionMesh";
        case AssetKind::AnimationGraph: return "AnimationGraph";
        case AssetKind::Ragdoll: return "Ragdoll";
        case AssetKind::SurfaceTable: return "SurfaceTable";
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
                if (isFile(component.expr)) fn(AssetRef{row, entity, component.expr});                              \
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
                if (isFile(component->expr)) fn(AssetRef{row, entt::null, component->expr});                        \
            }                                                                                                         \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT

    // The list row: every level of every LodComponent.
    const AssetRefRow& lodRow = kRows[index++];
    if (wants(lodRow, options)) {
        for (auto [entity, lod] : registry.view<LodComponent>().each()) {
            for (const LodLevel& level : lod.levels) {
                if (!level.filePath.empty()) fn(AssetRef{lodRow, entity, level.filePath});
            }
        }
    }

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
            if (!isFile(component.expr)) continue;                                                                    \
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
            if (isFile(component->expr)) {                                                                            \
                AssetRefEdit edit{row, entt::null, component->expr};                                                  \
                fn(edit);                                                                                             \
            }                                                                                                         \
        }                                                                                                             \
    }
    SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT)
#undef SUPERSONIC_VISIT
    const AssetRefRow& lodRow = kRows[index++];
    for (auto [entity, lod] : registry.view<LodComponent>().each()) {
        for (LodLevel& level : lod.levels) {
            if (level.filePath.empty()) continue;
            AssetRefEdit edit{lodRow, entity, level.filePath};
            fn(edit);
        }
    }
    // The derived row has no visit here: it is read out of an asset this does not own.
}

std::vector<CollectedAssetRef> Collect(entt::registry& registry, const AssetRefOptions& options) {
    std::vector<CollectedAssetRef> out;
    ForEach(registry, [&](const AssetRef& ref) { out.push_back({ref.path, &ref.row, ref.entity}); }, options);
    return out;
}

bool SweepSignal::Moved(const entt::registry& registry) {
    const auto* scene = registry.ctx().find<SceneGeneration>();
    const uint64_t sceneNow = scene != nullptr ? scene->value : 0;
    const LoadedScenes* loaded = SceneMembership::Find(registry);
    const uint64_t operationsNow = loaded != nullptr ? loaded->operations : 0;
    const bool moved = sceneNow != generation || operationsNow != operations;
    generation = sceneNow;
    operations = operationsNow;
    return moved;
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

std::string collapsed(const std::string& text) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            space = true;
        } else {
            if (space && !out.empty()) out.push_back(' ');
            space = false;
            out.push_back(c);
        }
    }
    return out;
}

// A `'` between two digits is a digit separator (`1'000'000`), not the start of a character literal.
bool isDigitSeparator(const std::string& text, size_t i) {
    return i > 0 && i + 1 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i - 1])) && std::isxdigit(static_cast<unsigned char>(text[i + 1]));
}

// The end (one past the closing quote) of the string or character literal that starts at `i`, whose quote is `quote`: a backslash takes the next character with it.
size_t endOfLiteral(const std::string& text, size_t i, char quote) {
    size_t j = i + 1;
    while (j < text.size() && text[j] != quote) j += (text[j] == '\\') ? 2 : 1;
    return std::min(j + 1, text.size());
}

// Whether the `R` just before the quote at `quote` is all of a raw string's prefix (`R`, `LR`, `uR`, `UR` or `u8R`) and not the end of a name: `kFOR"x"` is a macro that is a
// string, then a string, and has no raw string in it. The caller has checked that the character before the quote is an `R`.
bool endsARawPrefix(const std::string& text, size_t quote) {
    size_t start = quote - 1;
    if (start >= 2 && text[start - 2] == 'u' && text[start - 1] == '8') start -= 2;
    else if (start >= 1 && (text[start - 1] == 'L' || text[start - 1] == 'u' || text[start - 1] == 'U')) start -= 1;
    return start == 0 || !(std::isalnum(static_cast<unsigned char>(text[start - 1])) || text[start - 1] == '_');
}

// The end of the raw string literal whose `R"` starts at `i` (`R"delim( ... )delim"`), or `i` when it is not one.
size_t endOfRawString(const std::string& text, size_t i) {
    if (i == 0 || text[i] != '"' || text[i - 1] != 'R' || !endsARawPrefix(text, i)) return i;
    const size_t open = text.find('(', i);
    if (open == std::string::npos) return i;
    const std::string closing = ")" + text.substr(i + 1, open - i - 1) + "\"";
    const size_t close = text.find(closing, open);
    return close == std::string::npos ? text.size() : close + closing.size();
}

// The text with its comments and its preprocessor lines taken out (a `#include` has no `;` to end it, and would be glued to the statement after it; a `#define` of
// several lines ends at the first line that does not end in a backslash). A `//` inside a string or character literal is not a comment, and a `"` inside a
// character literal does not start a string.
std::string stripComments(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    bool lineStart = true;
    while (i < text.size()) {
        if (lineStart && text[i] == '#') {
            while (i < text.size()) {
                if (text[i] == '\n') {
                    size_t before = i;
                    if (before > 0 && text[before - 1] == '\r') --before;
                    if (before == 0 || text[before - 1] != '\\') break;
                }
                ++i;
            }
            continue;
        }
        if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n') lineStart = false;
        if (text[i] == '\n') lineStart = true;
        if (text[i] == '"') {
            const size_t raw = endOfRawString(text, i);
            const size_t to = raw != i ? raw : endOfLiteral(text, i, '"');
            out.append(text, i, to - i);
            i = to;
        } else if (text[i] == '\'' && !isDigitSeparator(text, i)) {
            const size_t to = endOfLiteral(text, i, '\'');
            out.append(text, i, to - i);
            i = to;
        } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
        } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) ++i;
            i += 2;
            out.push_back(' ');
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

// `text` split at the commas that are not inside a bracket of any of the four kinds (`<>` included: a template's arguments are one piece).
std::vector<std::string> splitTopLevel(const std::string& text) {
    std::vector<std::string> parts;
    int depth = 0;
    std::string current;
    for (const char c : text) {
        if (c == '(' || c == '[' || c == '{' || c == '<') ++depth;
        else if (c == ')' || c == ']' || c == '}' || c == '>') --depth;
        if (c == ',' && depth == 0) {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    return parts;
}

// Whether `type` (the text of a declaration's type) holds file names: a string, a string view, a path, a `const char*`, an alias of one of those the header made, or
// a standard container with one of those among its arguments (`std::optional<std::string>`, `std::array<std::string, 3>`, `std::map<std::string, ...>`).
bool isStringLike(std::string type, const std::set<std::string>& aliases) {
    static const std::regex constWord(R"(\bconst\b)");
    type = collapsed(std::regex_replace(type, constWord, " "));
    if (type == "char *" || type == "char*") return true;
    const size_t angle = type.find('<');
    std::string name = collapsed(type.substr(0, angle));
    if (name.rfind("::", 0) == 0) name = name.substr(2);
    if (name.rfind("std::", 0) == 0) name = name.substr(5);
    if (name == "string" || name == "string_view" || name == "filesystem::path" || name == "fs::path") return true;
    if (aliases.count(name)) return true;
    static const std::set<std::string> containers = {"optional", "vector", "array", "set", "unordered_set", "list", "deque", "map", "unordered_map", "pair"};
    if (angle != std::string::npos && containers.count(name) && type.back() == '>') {
        for (const std::string& argument : splitTopLevel(type.substr(angle + 1, type.size() - angle - 2))) {
            if (isStringLike(argument, aliases)) return true;
        }
    }
    return false;
}

struct Declaration {
    std::string type;
    std::vector<std::string> names;
};

// What `statement` (the text up to a `;`, or up to the `{` of an initialiser) declares when it is a data member of a string-like type: `std::string a, b = "x";`,
// `[[maybe_unused]] const std::optional<std::string> c;`, `char d[64];`. Nothing for any other statement, and the shape of the text is what says so: a function is a
// name followed by `(`, a reference has an `&` where a name is, and a static, a typedef, a friend or a template starts with a word that is no type, so none of them
// is a type followed by a list of names (a sweep of the statements found a regex that named those words and could not change an answer, and it was taken out).
std::optional<Declaration> readDeclaration(std::string statement, const std::set<std::string>& aliases) {
    static const std::regex attributes(R"(\[\[[^\]]*\]\])");
    static const std::regex alignas_(R"(\balignas\s*\([^)]*\))");
    static const std::regex declarator(R"(^(\w+)\s*(\[[^\]]*\])?\s*(?:=.*)?$)");
    static const std::regex specifier(R"(^(?:inline|mutable|const|volatile)\b\s*)");
    statement = collapsed(std::regex_replace(std::regex_replace(statement, attributes, " "), alignas_, " "));
    std::smatch match;
    while (std::regex_search(statement, match, specifier)) statement = statement.substr(match.length());

    // The type: a qualified name, its template arguments, and what follows it (`const`, `*`).
    size_t at = 0;
    const auto isNameChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':'; };
    while (at < statement.size() && isNameChar(statement[at])) ++at;
    if (at == 0) return std::nullopt;
    if (at < statement.size() && statement[at] == ' ' && at + 1 < statement.size() && statement[at + 1] == '<') ++at;
    if (at < statement.size() && statement[at] == '<') {
        int depth = 0;
        while (at < statement.size()) {
            if (statement[at] == '<') ++depth;
            else if (statement[at] == '>' && --depth == 0) { ++at; break; }
            ++at;
        }
        if (depth != 0) return std::nullopt;
    }
    for (;;) {
        size_t next = at;
        while (next < statement.size() && statement[next] == ' ') ++next;
        if (statement.compare(next, 5, "const") == 0 && (next + 5 == statement.size() || !isNameChar(statement[next + 5]))) at = next + 5;
        else if (next < statement.size() && statement[next] == '*') at = next + 1;
        else break;
    }
    Declaration declaration;
    declaration.type = collapsed(statement.substr(0, at));
    const bool characters = declaration.type == "char" || declaration.type == "unsigned char";
    const bool stringLike = isStringLike(declaration.type, aliases);
    if (!stringLike && !characters) return std::nullopt;

    for (const std::string& piece : splitTopLevel(statement.substr(at))) {
        const std::string one = collapsed(piece);
        std::smatch parts;
        if (!std::regex_match(one, parts, declarator)) return std::nullopt;
        // A character is no name of a file, an array of them is (`char path[260]`).
        if (stringLike || parts[2].matched) declaration.names.push_back(parts[1].str());
    }
    if (declaration.names.empty()) return std::nullopt;
    if (!stringLike) declaration.type += "[]";
    return declaration;
}

// The string-like members of every struct, class or union in `text`: the text is walked once, a statement at a time, with a stack of the scopes it is inside (a
// struct by name, anything else by nothing), so a local of an inline function and a member of a nested enum are not members. An anonymous struct or union inside a
// struct is the struct's own members. `aliases` is what `using` and `typedef` have made of a string so far (it carries from one header to the next).
//
// It is a TEXT scan and not a parser, and it does not see: a member declared by a macro (the `#define` is taken out), a type it cannot tell is a string (a
// template parameter, an alias made in a header it was not given, `using namespace`), a member of a type that merely holds one (`std::vector<std::pair<int,
// std::string>>` is read, a struct of its own is not: its own members are), or a struct whose name sits behind an export macro.
std::vector<Member> membersOf(const HeaderText& header, std::set<std::string>& aliases) {
    static const std::regex structHead(R"(\b(?:struct|class|union)\s+(\w+)\b[^()]*$)");
    static const std::regex anonymousHead(R"(\b(?:struct|union)\s*$)");
    static const std::regex enumHead(R"(\benum\b)");
    static const std::regex accessSpecifier(R"(\b(?:public|private|protected)\s*:)");
    static const std::regex attributes(R"(\[\[[^\]]*\]\])");
    static const std::regex alignas_(R"(\balignas\s*\([^)]*\))");
    static const std::regex usingAlias(R"(^\s*using\s+(\w+)\s*=\s*(.+)$)");
    static const std::regex typedefAlias(R"(^\s*typedef\s+(.+?)\s+(\w+)\s*$)");

    const std::string text = stripComments(header.text);
    std::vector<Member> members;
    std::vector<std::string> scopes;   // "" for a scope that is not a struct
    std::string statement;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, i))) {
            const size_t raw = c == '"' ? endOfRawString(text, i) : i;
            const size_t to = raw != i ? raw : endOfLiteral(text, i, c);
            statement += c == '"' ? "\"\"" : "''";
            i = to;
            continue;
        }
        if (c == '{') {
            statement = std::regex_replace(statement, accessSpecifier, "");
            if (!scopes.empty() && !scopes.back().empty() && readDeclaration(statement, aliases)) {
                // `std::string name{...};`: a member's initialiser, not a scope.
                int depth = 1;
                size_t j = i + 1;
                while (j < text.size() && depth > 0) {
                    if (text[j] == '"' || (text[j] == '\'' && !isDigitSeparator(text, j))) {
                        j = endOfLiteral(text, j, text[j]);
                        continue;
                    }
                    if (text[j] == '{') ++depth;
                    else if (text[j] == '}') --depth;
                    ++j;
                }
                i = j;
                continue;
            }
            std::smatch head;
            const std::string named = std::regex_replace(std::regex_replace(statement, attributes, " "), alignas_, " ");
            const bool isEnum = std::regex_search(named, enumHead);
            std::string scope;
            if (!isEnum && std::regex_search(named, head, structHead)) scope = head[1].str();
            else if (!isEnum && std::regex_search(named, anonymousHead) && !scopes.empty()) scope = scopes.back();
            scopes.push_back(scope);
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
            statement = collapsed(std::regex_replace(statement, accessSpecifier, ""));
            if (std::regex_match(statement, match, usingAlias)) {
                if (isStringLike(match[2].str(), aliases)) aliases.insert(match[1].str());
            } else if (std::regex_match(statement, match, typedefAlias)) {
                if (isStringLike(match[1].str(), aliases)) aliases.insert(match[2].str());
            } else if (!scopes.empty() && !scopes.back().empty()) {
                if (const auto declared = readDeclaration(statement, aliases)) {
                    for (const std::string& name : declared->names) members.push_back({header.name, scopes.back(), name, declared->type});
                }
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
    const std::initializer_list<const char*> suffixes = {"path", "file", "texture", "image", "hdri", "cue", "clip", "sound", "mesh", "material", "prefab", "scene", "atlas", "sheet", "table"};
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
    std::set<std::string> aliases;   // what `using` and `typedef` made of a string, carried from header to header in the order given
    for (const AssetRefRow& row : rows) {
        if (row.declaredStruct[0] != '\0') listed.insert({row.declaredStruct, row.declaredField});
    }
    for (const AssetRefExemption& exemption : exemptions) listed.insert({exemption.declaredStruct, exemption.declaredField});

    for (const HeaderText& header : headers) {
        for (const Member& member : membersOf(header, aliases)) {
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
