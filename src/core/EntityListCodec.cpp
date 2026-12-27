#include "core/EntityListCodec.hpp"
#include "core/Assert.hpp"

#include "core/ComponentCodec.hpp"
#include "core/EntityIds.hpp"
#include "core/JsonInts.hpp"
#include "core/Log.hpp"
#include "core/SceneSwitch.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace Supersonic::EntityListCodec {

void WriteArray(entt::registry& registry, const std::vector<entt::entity>& ordered, std::ostream& out,
                const std::string& indent, const TransformComponent* rootTransform,
                const LeadingMembers& leading) {
    // Parent links are written as an index into this array, not as a raw entt::entity: handles are
    // recycled and carry a version, so persisting them would reattach to whatever occupied that slot
    // on load. Lookup only - nothing walks this map, so its order cannot reach the file.
    std::unordered_map<entt::entity, std::size_t> indexOf;
    indexOf.reserve(ordered.size());
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        indexOf.emplace(ordered[i], i);
    }

    const std::string members = indent + "  ";

    for (std::size_t i = 0; i < ordered.size(); ++i) {
        const entt::entity entity = ordered[i];
        out << indent << "{\n";

        // Ahead of the links to other entities, as the scene's "Id" always was.
        if (leading) leading(entity, out, members);

        if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity)) {
            if (hierarchy->parent != entt::null) {
                if (const auto it = indexOf.find(hierarchy->parent); it != indexOf.end()) {
                    out << members << "\"Parent\": " << it->second << ",\n";
                }
            }
        }

        // The other end of a joint, as an index for exactly the reason a parent link is one: a handle
        // carries a version and is recycled, so writing it down reattaches the joint to whatever
        // occupies that slot next time the file is loaded - which would be a rope tied to a lamp.
        //
        // A joint with no connected body is anchored to a point in the WORLD and needs nothing
        // written; that is what the absence of this key means on the way back in.
        if (const auto* joint = registry.try_get<JointComponent>(entity)) {
            if (joint->connectedBody != entt::null) {
                if (const auto it = indexOf.find(joint->connectedBody); it != indexOf.end()) {
                    out << members << "\"JointConnectedBody\": " << it->second << ",\n";
                }
            }
        }

        ComponentCodec::Write(registry, entity, out, members, i == 0 ? rootTransform : nullptr);

        out << indent << "}" << (i + 1 < ordered.size() ? "," : "") << "\n";
    }
}

bool Validate(const Json::Array& array, std::string& error, const EntityCheck& each) {
    std::size_t objectCount = 0;
    for (const auto& node : array) {
        if (!node.IsObject()) continue;
        ++objectCount;
    }
    // Before any is created, and for every caller (a scene file, a snapshot, a save slot): the registry's entity number is twenty bits wide (kMaxSceneEntities).
    if (objectCount > kMaxSceneEntities) {
        error = "the Entities array holds " + std::to_string(objectCount) + " entities, more than the " + std::to_string(kMaxSceneEntities) + " a scene may hold";
        return false;
    }

    std::size_t index = 0;
    for (const auto& node : array) {
        if (!node.IsObject()) continue;
        if (each && !each(node, index, error)) return false;
        if (node.Has("Parent")) {
            const double raw = node["Parent"].AsNumber(-1.0);
            // asIndex, and `!(raw >= 0)` so NaN fails it too. The cast this replaced was undefined
            // for anything past 64 bits and gave 0 for 1e20 on x86 GCC - which is "in range", so a
            // Parent of 1e20 was accepted as entity 0.
            if (!(raw >= 0.0) || asIndex(raw) >= objectCount) {
                error = "entity " + std::to_string(index) +
                        " has an out-of-range Parent index (" + std::to_string(raw) + ")";
                return false;
            }
        }
        if (node.Has("JointConnectedBody")) {
            const double raw = node["JointConnectedBody"].AsNumber(-1.0);
            if (!(raw >= 0.0) || asIndex(raw) >= objectCount) {
                error = "entity " + std::to_string(index) +
                        " has an out-of-range JointConnectedBody index (" +
                        std::to_string(raw) + ")";
                return false;
            }
        }
        ++index;
    }
    return true;
}

bool ValidateTree(const Json::Array& array, std::string& error) {
    if (array.empty()) {
        error = "the Entities array is empty";
        return false;
    }
    if (array.size() > kMaxTreeEntities) {
        error = "the Entities array holds " + std::to_string(array.size()) +
                " entities, more than the " + std::to_string(kMaxTreeEntities) + " a prefab tree may hold";
        return false;
    }
    for (std::size_t i = 0; i < array.size(); ++i) {
        if (!array[i].IsObject()) {
            error = "element " + std::to_string(i) + " of the Entities array is not an object";
            return false;
        }
    }

    // Every element is an object from here, so element i is entity i.
    if (!Validate(array, error)) return false;

    if (array[0].Has("Parent")) {
        error = "entity 0, the root, has a Parent: the root hangs from nothing inside the prefab";
        return false;
    }

    // Every other entity must reach entity 0 by following Parent: one root, no cycle, nothing
    // hanging from nowhere. Three states per entity so the whole check is one visit each however
    // deep the chains are: 0 not looked at, 1 on the chain being followed, 2 known to reach the root.
    std::vector<std::uint8_t> state(array.size(), 0);
    state[0] = 2;
    std::vector<std::size_t> chain;
    for (std::size_t start = 1; start < array.size(); ++start) {
        if (state[start] == 2) continue;

        chain.clear();
        std::size_t current = start;
        while (state[current] != 2) {
            if (state[current] == 1) {
                error = "entity " + std::to_string(current) + " is in a Parent cycle that never reaches entity 0";
                return false;
            }
            if (!array[current].Has("Parent")) {
                error = "entity " + std::to_string(current) +
                        " has no Parent: a prefab tree has one root, entity 0";
                return false;
            }
            state[current] = 1;
            chain.push_back(current);
            current = asIndex(array[current]["Parent"].AsNumber(-1.0));
        }
        for (const std::size_t member : chain) state[member] = 2;
    }
    return true;
}

std::vector<entt::entity> ReadArray(entt::registry& registry, const Json::Array& array,
                                    const BeforeEach& beforeEach, const std::function<entt::entity(std::size_t)>& make) {
    // Created up front so a Parent reference resolves even when the parent appears later in the array.
    std::vector<entt::entity> created;
    created.reserve(array.size());
    for (const auto& node : array) {
        if (!node.IsObject()) continue;
        created.push_back(make ? make(created.size()) : registry.create());
    }

    std::size_t cursor = 0;
    for (const auto& node : array) {
        if (!node.IsObject()) continue;
        const entt::entity entity = created[cursor++];

        if (beforeEach) beforeEach(entity, node);

        if (node.Has("Parent")) {
            // asIndex: -1, NaN and anything past the array are all "no parent", which is what the
            // cast to size_t used to give by being undefined behaviour.
            const auto parentIndex = asIndex(node["Parent"].AsNumber(-1.0));
            if (parentIndex < created.size() && created[parentIndex] != entity) {
                registry.emplace<HierarchyComponent>(entity, created[parentIndex]);
            }
        }

        // Tag included: the codec owns every component, so there is exactly one place that knows how
        // an entity is written and read.
        ComponentCodec::Read(registry, entity, node);

        // After the read, because the component has to exist before its other end can be filled in.
        // `created` is populated up front, so a joint may point forwards in the array as well as
        // backwards.
        if (node.Has("JointConnectedBody")) {
            if (auto* joint = registry.try_get<JointComponent>(entity)) {
                const auto index = asIndex(node["JointConnectedBody"].AsNumber(-1.0));
                if (index < created.size() && created[index] != entity) {
                    joint->connectedBody = created[index];
                }
            }
        }
    }
    return created;
}

std::vector<entt::entity> CloneSubtree(entt::registry& registry, entt::entity root) {
    if (root == entt::null || !registry.valid(root)) return {};

    std::vector<entt::entity> source;
    TransformSystem::CollectSubtree(registry, root, source);
    // The limit a tree prefab has, so that nothing is copied that "Save as Prefab" would refuse (see kMaxTreeEntities).
    if (source.size() > kMaxTreeEntities) {
        SUPERSONIC_LOG_WARN("EntityListCodec") << "Could not copy a subtree of " << source.size() << " entities: more than the "
                                               << kMaxTreeEntities << " a tree may hold." << std::endl;
        return {};
    }

    // The copy's text is made and read in memory. The digits that name a float uniquely, because a
    // duplicate that rounded its position to six places was not a copy of anything.
    std::ostringstream text;
    text.precision(std::numeric_limits<float>::max_digits10);
    text << "{\n  \"Entities\": [\n";
    WriteArray(registry, source, text, "    ");
    text << "  ]\n}\n";

    Json::Value document;
    std::string error;
    if (!Json::Parse(text.str(), document, error)) {
        SUPERSONIC_LOG_WARN("EntityListCodec") << "Could not copy a subtree: " << error << std::endl;
        return {};
    }

    // A FRESH id for each copy, never the original's: the codec writes none, and an entity does not
    // share its identity with its copy. Inert in a registry that is not in use.
    std::vector<entt::entity> copies = ReadArray(
        registry, document["Entities"].AsArray(),
        [&registry](entt::entity entity, const Json::Value&) { EntityIds::AssignIfInUse(registry, entity); });
    if (!SUPERSONIC_ENSURE(copies.size() == source.size())) return copies;   // cannot happen: every element is an object

    std::unordered_set<entt::entity> inside(source.begin(), source.end());   // membership only

    // The root's copy sits beside the original: same parent, same local transform (the codec wrote the
    // local one, and the copy's parent is the original's, so the placement is the same). A parent INSIDE the
    // subtree is a Parent ring that a hand-edited scene can hold: the copy's root already hangs from the copy of
    // that parent (ReadArray remapped it), so there is nothing to add, and adding it would be a second
    // HierarchyComponent on one entity.
    entt::entity originalParent = entt::null;
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(source.front())) originalParent = hierarchy->parent;
    if (originalParent != entt::null && registry.valid(originalParent) && inside.count(originalParent) == 0) {
        registry.emplace<HierarchyComponent>(copies.front(), originalParent);
    }

    // A joint whose partner is OUTSIDE the subtree is still hung from that partner: the array held no
    // index for it, so the read left it on the world anchor, and a copy that lost its other end swung
    // from the wrong place. A partner inside the subtree was remapped to its copy by ReadArray.
    for (std::size_t i = 0; i < source.size(); ++i) {
        const auto* sourceJoint = registry.try_get<JointComponent>(source[i]);
        auto* copyJoint = registry.try_get<JointComponent>(copies[i]);
        if (sourceJoint == nullptr || copyJoint == nullptr) continue;
        const entt::entity partner = sourceJoint->connectedBody;
        if (partner != entt::null && registry.valid(partner) && inside.count(partner) == 0) {
            copyJoint->connectedBody = partner;
        }
    }

    // A reference by stable id to something inside the subtree (a menu's neighbour, a prop's skinned entity) names the copy's own; one to something outside stays as it was.
    std::unordered_map<EntityIds::Id, EntityIds::Id> renumbered;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const EntityIds::Id was = EntityIds::Of(registry, source[i]);
        const EntityIds::Id now = EntityIds::Of(registry, copies[i]);
        if (was != EntityIds::kNone && now != EntityIds::kNone) renumbered.emplace(was, now);
    }
    SceneSwitch::RewriteReferences(registry, copies, renumbered);
    return copies;
}

} // namespace Supersonic::EntityListCodec
