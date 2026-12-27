#include "core/PrefabSerializer.hpp"
#include "core/AssetIO.hpp"
#include "core/AtomicFile.hpp"

#include <unordered_map>
#include <unordered_set>
#include "core/AssetVersion.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/Json.hpp"
#include "core/JsonInts.hpp"
#include "core/SceneSwitch.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Supersonic {

SerializationResult PrefabSerializer::SavePrefab(entt::registry& registry, entt::entity entity,
                                                 const std::string& filepath) {
    if (entity == entt::null || !registry.valid(entity)) {
        return { false, "Cannot save prefab: no valid entity selected." };
    }

    // The entity and everything under it, the root first. Collected BEFORE a file is touched, because what may be saved is decided
    // by what it holds, and a refusal must leave the previous file as it was.
    std::vector<entt::entity> subtree;
    TransformSystem::CollectSubtree(registry, entity, subtree);

    // A file SavePrefab writes is one InstantiatePrefab accepts, or it is not written: "Saved prefab (17001 entities)" over a file
    // every later spawn refuses is worse than a refusal at the save. The two rules a registry can break (ValidateTree's others
    // cannot be, by how the subtree is collected): a tree holds at most kMaxTreeEntities, and its root hangs from nothing inside it.
    if (subtree.size() > EntityListCodec::kMaxTreeEntities) {
        return { false, "Cannot save prefab: the subtree holds " + std::to_string(subtree.size()) + " entities, more than the " +
                            std::to_string(EntityListCodec::kMaxTreeEntities) + " a prefab tree may hold." };
    }
    if (subtree.size() > 1) {
        const auto* rootLink = registry.try_get<HierarchyComponent>(entity);
        if (rootLink != nullptr && std::find(subtree.begin(), subtree.end(), rootLink->parent) != subtree.end()) {
            return { false, "Cannot save prefab: the entity hangs from something in its own subtree (a Parent cycle), so the file would have no root." };
        }
    }

    const std::filesystem::path path(filepath);
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return { false, "Could not create " + path.parent_path().string() + ": " + ec.message() };
        }
    }

    // Through a temporary, so a save that dies part-way leaves the previous prefab.
    AtomicFile file(filepath);
    if (!file.IsOpen()) {
        return { false, "Failed to open " + filepath + " for writing." };
    }

    // THE ROOT TRANSFORM RULE, stated once. A root that hangs from a parent with a transform stands where its
    // WORLD matrix says, and the file carries no parent, so it is written there: a COPY of its transform is
    // overwritten with the decomposed world matrix and handed to the codec as the override. A root with no such
    // parent writes its stored local transform verbatim, which is what makes an unparented prefab byte for byte
    // what it was: the decomposition re-derives Euler angles with asin and atan2 and is NOT an identity on every
    // triple (rotation.y beyond a quarter turn does not come back), so it must never touch a root that needs
    // nothing. A single parented entity therefore changes from its parent-relative placement to its world one,
    // deliberately: it used to come back unparented and land somewhere else.
    TransformComponent placement;
    const TransformComponent* placed = nullptr;
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
        hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent) &&
        registry.all_of<TransformComponent>(hierarchy->parent)) {
        if (const auto* local = registry.try_get<TransformComponent>(entity)) {
            placement = *local;
            TransformSystem::DecomposeWorld(TransformSystem::GetWorldMatrix(registry, entity), placement);
            placed = &placement;
        }
    }

    // An entity of the subtree that a reference inside it names (EntityRef, a stable id) says its id in the file, "PrefabId", so that an instance's references can be pointed at its own
    // entities. A prefab with no such reference holds none. A reference to something outside is written as it is.
    std::unordered_set<EntityIds::Id> named;
    for (const entt::entity member : subtree) {
        SceneSwitch::ForEachReference(registry, member, [&named](EntityRef& reference) {
            if (reference.id != EntityIds::kNone) named.insert(reference.id);
        });
    }
    const EntityListCodec::LeadingMembers identity = [&registry, &named](entt::entity member, std::ostream& stream, const std::string& indent) {
        const EntityIds::Id id = EntityIds::Of(registry, member);
        if (id != EntityIds::kNone && named.count(id) != 0) stream << indent << "\"PrefabId\": " << id << ",\n";
    };

    // The same writer the scene uses, so a prefab carries everything an entity
    // has rather than the five components this file used to know about. A
    // prefab of a scripted, lit, animated entity used to come back as a bare
    // mesh, and nothing said so.
    std::ostream& out = file.Stream();
    out << "{\n";
    if (subtree.size() <= 1) {
        // One entity: the flat layout, exactly as it has always been written.
        out << "  \"Version\": " << AssetVersion::kPrefab << ",\n";
        identity(entity, out, "  ");
        ComponentCodec::Write(registry, entity, out, "  ", placed);
        out << "}\n";
    } else {
        // More than one: a tree. Its own version, so an older build refuses it rather than instantiating the root alone.
        out << "  \"Version\": " << AssetVersion::kPrefabTree << ",\n";
        out << "  \"Entities\": [\n";
        EntityListCodec::WriteArray(registry, subtree, out, "    ", placed, identity);
        out << "  ]\n}\n";
    }

    if (!file.Commit()) {
        return { false, "Write to " + filepath + " failed." };
    }
    // The file on disk has changed, so whatever was parsed from it is now the
    // previous version. Without this, saving a prefab and immediately dragging
    // it back into the scene gives you what it used to be.
    ClearCache();

    if (subtree.size() > 1) {
        return { true, "Saved prefab to " + filepath + " (" + std::to_string(subtree.size()) + " entities)." };
    }
    return { true, "Saved prefab to " + filepath + "." };
}

namespace {

// Prefabs that have already been read and parsed, by path.
//
// Every spawn used to open the file, read it into a string and run the whole
// JSON parser over it. That is a syscall, an allocation of the file's contents
// and a full parse to produce a document that is identical to the one produced
// the last time - and a game that spawns units from a prefab does this at
// whatever rate it spawns units. A parsed document is the thing worth keeping;
// the file is not going to have changed between two spawns in the same frame.
//
// A function-local static for the same reason the others in this library are:
// one definition however many translation units reach it.
//
// Holds the PARSED document rather than the text, because parsing is the
// expensive half and holding the text would mean doing it again anyway.
std::unordered_map<std::string, Json::Value>& prefabCache() {
    static std::unordered_map<std::string, Json::Value> cache;
    return cache;
}

// The id a prefab's element says its saved entity had, and the one the entity made for it has: what the references inside the instance are pointed by.
void noteIdentity(const entt::registry& registry, const Json::Value& node, entt::entity made, std::unordered_map<EntityIds::Id, EntityIds::Id>& renumbered) {
    if (!node.Has("PrefabId")) return;
    const EntityIds::Id was = asId(node["PrefabId"].AsNumber(0.0));
    const EntityIds::Id now = EntityIds::Of(registry, made);
    if (was != EntityIds::kNone && now != EntityIds::kNone) renumbered.emplace(was, now);
}

} // namespace

void PrefabSerializer::ClearCache() { prefabCache().clear(); }

std::size_t PrefabSerializer::CachedPrefabCount() { return prefabCache().size(); }

entt::entity PrefabSerializer::InstantiatePrefab(entt::registry& registry, const std::string& filepath,
                                                 SerializationResult* outResult,
                                                 EntityIds::Id reservedId,
                                                 std::vector<entt::entity>* created) {
    auto report = [outResult](bool ok, const std::string& message) {
        if (outResult) *outResult = { ok, message };
    };
    if (created != nullptr) created->clear();

    auto& cache = prefabCache();
    auto cached = cache.find(filepath);

    if (cached == cache.end()) {
        // The original version never opened the file at all; it created a
        // hardcoded cube and reported success even for a path that did not
        // exist.
        const std::unique_ptr<std::istream> file = AssetIO::Open(filepath);
        if (!file) {
            report(false, "No prefab at " + filepath + ".");
            return entt::null;
        }

        std::stringstream ss;
        ss << file->rdbuf();

        Json::Value parsed;
        std::string error;
        if (!Json::Parse(ss.str(), parsed, error) || !parsed.IsObject()) {
            report(false, "Could not parse " + filepath + ": " + error);
            return entt::null;
        }

        // The policy a scene load follows, which a prefab did not: a file from
        // a newer build is refused with a message rather than instantiated
        // without the parts this build does not know. Not cached, for the
        // reason a parse failure is not.
        //
        // THE PREFAB READER'S OWN NEWEST: a tree prefab is version 3, a flat one 2. The scene and the material
        // readers pass theirs and are not told that a prefab learnt something.
        const int version = AssetVersion::Read(parsed);
        if (!AssetVersion::IsReadable(version, AssetVersion::kPrefabTree)) {
            report(false, AssetVersion::TooNewMessage(filepath, version, AssetVersion::kPrefabTree));
            return entt::null;
        }

        // Only a document that parsed is kept. Caching a failure would make a
        // prefab that was broken once stay broken until the editor restarts,
        // even after the file is fixed.
        cached = cache.emplace(filepath, std::move(parsed)).first;
    }

    const Json::Value& root = cached->second;

    // A key called "Entities" that is not an array is a damaged TREE, not a flat prefab: falling through would instantiate one bare
    // entity and report success, the silent loss of the rest that a version per file kind exists to prevent.
    if (root.Has("Entities") && !root["Entities"].IsArray()) {
        report(false, filepath + " is not a usable prefab tree: Entities is not an array (nothing was created).");
        return entt::null;
    }

    // A TREE: an "Entities" array, each element an entity, with its links as indices into the array. Checked as a
    // whole BEFORE anything exists, so a bad file creates nothing and a registry that was fine stays fine.
    if (root["Entities"].IsArray()) {
        const Json::Array& array = root["Entities"].AsArray();
        std::string error;
        if (!EntityListCodec::ValidateTree(array, error)) {
            report(false, filepath + " is not a usable prefab tree: " + error + " (nothing was created).");
            return entt::null;
        }

        // Created in file order, which is part of determinism (see the header), and every entity given its own
        // id in that order: the root the one a queued spawn promised if it did, the others fresh. Nothing is
        // read from the file: it carries none.
        std::size_t index = 0;
        const std::vector<entt::entity> made = EntityListCodec::ReadArray(
            registry, array, [&](entt::entity member, const Json::Value&) {
                if (index++ == 0 && reservedId != EntityIds::kNone &&
                    EntityIds::AssignExact(registry, member, reservedId)) {
                    return;
                }
                EntityIds::AssignIfInUse(registry, member);
            });

        std::unordered_map<EntityIds::Id, EntityIds::Id> renumbered;
        for (std::size_t i = 0; i < made.size(); ++i) noteIdentity(registry, array[i], made[i], renumbered);
        SceneSwitch::RewriteReferences(registry, made, renumbered);

        const entt::entity top = made.front();
        if (!registry.all_of<TransformComponent>(top)) {
            registry.emplace<TransformComponent>(top).position = glm::vec3(0.0f, 2.0f, 0.0f);
        }
        if (!registry.all_of<TagComponent>(top)) {
            registry.emplace<TagComponent>(top, "Prefab Entity");
        }
        if (created != nullptr) *created = made;
        report(true, "Instantiated " + filepath + " (" + std::to_string(made.size()) + " entities).");
        return top;
    }

    const entt::entity entity = registry.create();

    // The engine's own creation path, so in an in-use registry the entity has an id from the
    // moment it exists. Not read from the file, which holds none: the same prefab spawned
    // twice is two entities. A promised id (a queued spawn) is kept; failing that, a new one.
    if (reservedId == EntityIds::kNone || !EntityIds::AssignExact(registry, entity, reservedId)) {
        EntityIds::AssignIfInUse(registry, entity);
    }

    // A prefab describes one entity, so it carries no parent link: that is an
    // index into a scene's entity array and means nothing on its own.
    ComponentCodec::Read(registry, entity, root);
    std::unordered_map<EntityIds::Id, EntityIds::Id> renumbered;
    noteIdentity(registry, root, entity, renumbered);
    SceneSwitch::RewriteReferences(registry, {entity}, renumbered);

    // A prefab with no transform still needs one, or it cannot be placed.
    if (!registry.all_of<TransformComponent>(entity)) {
        auto& transform = registry.emplace<TransformComponent>(entity);
        transform.position = glm::vec3(0.0f, 2.0f, 0.0f);
    }
    if (!registry.all_of<TagComponent>(entity)) {
        registry.emplace<TagComponent>(entity, "Prefab Entity");
    }

    if (created != nullptr) created->push_back(entity);
    report(true, "Instantiated " + filepath + ".");
    return entity;
}

} // namespace Supersonic
