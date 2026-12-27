// Entity subtrees as a first-class thing (card S5): the one codec that turns an entity's links into array
// indices and back, the subtree primitives (collect, destroy, decompose), tree prefabs, and what Ctrl+D copies.
//
// A prefab used to be ONE entity. SavePrefab wrote a single entity's components and InstantiatePrefab read them
// back with no parent link, so a prefab of a vehicle with four wheels came back as a bare chassis, and saving a
// parented entity wrote its parent-relative placement and landed somewhere else. Destroying a parent promoted its
// children to roots, which is right for "delete, keep children" and wrong for everything else, and the editor's
// duplicate copied one entity and hung a copy of a joint from the world point its anchor names.
//
// What is held here:
//  - the flat layout of an entity with no parent and no children is the file it always was, bit for bit (the
//    rotated root whose Euler angles a decompose would not reproduce is the case that proves it);
//  - a tree prefab keeps every parent and joint link INSIDE each instance, and writes version 3 where a flat prefab
//    writes 2 (the version is per file kind), and a malformed tree is refused before anything is created;
//  - saving a parented entity writes where it IS, not where it is relative to a parent it will not have;
//  - the subtree primitives answer in an order that is a function of the registry's state and nothing else, which
//    is what decides the entity indices a later spawn is given (the state hash is seeded by them);
//  - CloneSubtree: an outside joint partner stays, an inside one is remapped, the copy sits beside the original.
//  - references by stable id (EntityRef) inside a duplicated subtree or a prefab instance name the copy's own entities; those naming something outside stay as written.

#include "TestHarness.hpp"

#include "core/AssetVersion.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/Json.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/UINavigationNeighbours.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity makeEntity(entt::registry& registry, const char* tag, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity).position = position;
    return entity;
}

entt::entity makeChild(entt::registry& registry, entt::entity parent, const char* tag, const glm::vec3& position) {
    const entt::entity entity = makeEntity(registry, tag, position);
    registry.emplace<HierarchyComponent>(entity, parent);
    return entity;
}

glm::mat4 worldOf(entt::registry& registry, entt::entity entity) {
    TransformSystem::UpdateWorldTransforms(registry);
    return TransformSystem::GetWorldMatrix(registry, entity);
}

float maxDifference(const glm::mat4& a, const glm::mat4& b) {
    float worst = 0.0f;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) worst = std::max(worst, std::fabs(a[column][row] - b[column][row]));
    }
    return worst;
}

size_t liveEntities(entt::registry& registry) {
    size_t count = 0;
    for ([[maybe_unused]] const auto entity : registry.view<entt::entity>()) ++count;
    return count;
}

std::string slurp(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

void writeFile(const std::string& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
}

// A prefab file in the working directory, removed with the object.
struct TempFile {
    std::string path;
    explicit TempFile(std::string name) : path(std::move(name)) { std::remove(path.c_str()); }
    ~TempFile() { std::remove(path.c_str()); }
};

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) {
    return bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
}

// A root with a child and a grandchild, each placed away from the origin and rotated, so a world matrix is
// not the sum of three positions.
struct Chain {
    entt::entity root{entt::null}, child{entt::null}, grandchild{entt::null};
};

Chain buildChain(entt::registry& registry) {
    Chain chain;
    chain.root = makeEntity(registry, "Root", glm::vec3(10.0f, 0.0f, 0.0f));
    registry.get<TransformComponent>(chain.root).rotation = glm::vec3(0.0f, 0.5f, 0.0f);
    chain.child = makeChild(registry, chain.root, "Child", glm::vec3(2.0f, 1.0f, 0.0f));
    registry.get<TransformComponent>(chain.child).rotation = glm::vec3(0.25f, 0.0f, 0.0f);
    chain.grandchild = makeChild(registry, chain.child, "Grandchild", glm::vec3(0.0f, 0.0f, 3.0f));
    registry.get<TransformComponent>(chain.grandchild).scale = glm::vec3(2.0f, 2.0f, 2.0f);
    return chain;
}

} // namespace

// --- the flat layout ---------------------------------------------------------------------------------------------

static void testPrefabWithoutDescendantsKeepsTheFlatLayout() {
    TempFile file("test_prefabtree_flat.prefab");
    entt::registry registry;
    const entt::entity entity = makeEntity(registry, "Lone", glm::vec3(1.0f, 2.0f, 3.0f));
    // Euler angles a decompose would NOT give back (rotation.y past a quarter turn): the flat layout of an
    // unparented entity must write the stored triple verbatim, so a re-derivation must never touch it.
    registry.get<TransformComponent>(entity).rotation = glm::vec3(0.3f, 2.0f, -0.4f);

    CHECK(PrefabSerializer::SavePrefab(registry, entity, file.path).ok);

    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse(slurp(file.path), root, error), error);
    CHECK_MSG(!root.Has("Entities"), "one unparented entity with no children is the flat layout");
    CHECK_EQ(AssetVersion::Read(root), AssetVersion::kPrefab);
    const auto& rotation = root["Transform"]["Rotation"].AsArray();
    CHECK_EQ(rotation.size(), size_t{3});
    CHECK_NEAR(rotation[0].AsFloat(), 0.3f);
    CHECK_NEAR(rotation[1].AsFloat(), 2.0f);
    CHECK_NEAR(rotation[2].AsFloat(), -0.4f);

    PrefabSerializer::ClearCache();
    entt::registry other;
    std::vector<entt::entity> created;
    const entt::entity placed = PrefabSerializer::InstantiatePrefab(other, file.path, nullptr, EntityIds::kNone, &created);
    CHECK(placed != entt::null);
    CHECK_EQ(created.size(), size_t{1});
    CHECK(!created.empty() && created.front() == placed);
    CHECK_NEAR(other.get<TransformComponent>(placed).rotation.y, 2.0f);
    PrefabSerializer::ClearCache();
}

// --- tree prefabs ------------------------------------------------------------------------------------------------

static void testPrefabTreeKeepsParentLinksInsideEachInstance() {
    TempFile file("test_prefabtree_chain.prefab");
    entt::registry source;
    const Chain chain = buildChain(source);
    const glm::mat4 rootWorld = worldOf(source, chain.root);
    const glm::mat4 childWorld = worldOf(source, chain.child);
    const glm::mat4 grandchildWorld = worldOf(source, chain.grandchild);

    const SerializationResult saved = PrefabSerializer::SavePrefab(source, chain.root, file.path);
    CHECK_MSG(saved.ok, saved.message);

    Json::Value document;
    std::string error;
    CHECK_MSG(Json::Parse(slurp(file.path), document, error), error);
    CHECK_EQ(AssetVersion::Read(document), AssetVersion::kPrefabTree);
    const auto& entities = document["Entities"].AsArray();
    CHECK_EQ(entities.size(), size_t{3});
    if (entities.size() == 3) {
        CHECK_MSG(!entities[0].Has("Parent"), "the root hangs from nothing inside the prefab");
        CHECK_EQ(static_cast<int>(entities[1]["Parent"].AsNumber(-1.0)), 0);
        CHECK_EQ(static_cast<int>(entities[2]["Parent"].AsNumber(-1.0)), 1);
    }

    PrefabSerializer::ClearCache();
    entt::registry world;
    // An entity already there, so the new ones are not entity 0 of the registry by luck.
    makeEntity(world, "Bystander", glm::vec3(0.0f));

    std::vector<entt::entity> first;
    std::vector<entt::entity> second;
    SerializationResult firstResult;
    const entt::entity firstRoot = PrefabSerializer::InstantiatePrefab(world, file.path, &firstResult, EntityIds::kNone, &first);
    const entt::entity secondRoot = PrefabSerializer::InstantiatePrefab(world, file.path, nullptr, EntityIds::kNone, &second);
    CHECK_MSG(firstResult.ok && firstResult.message.find("(3 entities)") != std::string::npos,
              "a tree says how many entities it made: " + firstResult.message);

    CHECK_EQ(first.size(), size_t{3});
    CHECK_EQ(second.size(), size_t{3});
    CHECK_EQ(liveEntities(world), size_t{7});
    if (first.size() == 3 && second.size() == 3) {
        CHECK_MSG(firstRoot == first[0] && secondRoot == second[0], "the returned entity is entity 0 of the file");
        for (const auto* instance : {&first, &second}) {
            CHECK(!world.all_of<HierarchyComponent>((*instance)[0]));
            // Each link points inside ITS instance: the other instance is never the parent.
            CHECK(world.get<HierarchyComponent>((*instance)[1]).parent == (*instance)[0]);
            CHECK(world.get<HierarchyComponent>((*instance)[2]).parent == (*instance)[1]);
        }
        CHECK(first[0] != second[0]);

        TransformSystem::UpdateWorldTransforms(world);
        for (const auto* instance : {&first, &second}) {
            CHECK_MSG(maxDifference(TransformSystem::GetWorldMatrix(world, (*instance)[0]), rootWorld) < 1e-4f,
                      "the instance's root is where the original's root is");
            CHECK(maxDifference(TransformSystem::GetWorldMatrix(world, (*instance)[1]), childWorld) < 1e-4f);
            CHECK(maxDifference(TransformSystem::GetWorldMatrix(world, (*instance)[2]), grandchildWorld) < 1e-4f);
        }
        CHECK_MSG(world.get<TagComponent>(first[1]).tag == "Child", "a child keeps the tag it was authored with");
    }
    PrefabSerializer::ClearCache();
}

static void testATreeRootWithNoTagOrTransformGetsTheDefaultsAFlatPrefabGets() {
    // The flat path gives an entity that names neither a "Prefab Entity" tag and a place two metres up, so it can be found and
    // placed; the tree path does the same for its root (entity 0), and for nothing else.
    TempFile file("test_prefabtree_defaults.prefab");
    writeFile(file.path, "{ \"Version\": 3, \"Entities\": [ {}, {\"Parent\": 0, \"Tag\": \"Kid\"} ] }");
    entt::registry registry;
    std::vector<entt::entity> made;
    const entt::entity root = PrefabSerializer::InstantiatePrefab(registry, file.path, nullptr, EntityIds::kNone, &made);
    CHECK_MSG(root != entt::null && made.size() == 2, "the file loads");
    if (root == entt::null || made.size() != 2) return;
    const auto* tag = registry.try_get<TagComponent>(root);
    CHECK_MSG(tag != nullptr && tag->tag == "Prefab Entity", "a root that names no Tag is called \"Prefab Entity\"");
    const auto* transform = registry.try_get<TransformComponent>(root);
    CHECK_MSG(transform != nullptr && transform->position == glm::vec3(0.0f, 2.0f, 0.0f), "and stands two metres up");
    const auto* kid = registry.try_get<TagComponent>(made[1]);
    CHECK_MSG(kid != nullptr && kid->tag == "Kid", "a child keeps the Tag it names");
    CHECK_MSG(registry.try_get<TransformComponent>(made[1]) == nullptr, "and a child that names no Transform is not given one");
}

static void testPrefabTreeRemapsJointConnectedBody() {
    TempFile file("test_prefabtree_joint.prefab");
    entt::registry source;
    const entt::entity outsider = makeEntity(source, "Outsider", glm::vec3(-5.0f, 0.0f, 0.0f));
    const entt::entity root = makeEntity(source, "Root", glm::vec3(0.0f));
    const entt::entity arm = makeChild(source, root, "Arm", glm::vec3(1.0f, 0.0f, 0.0f));
    const entt::entity hand = makeChild(source, arm, "Hand", glm::vec3(1.0f, 0.0f, 0.0f));
    // The arm hangs from the hand (partner INSIDE the subtree) and the hand from the outsider (OUTSIDE it).
    auto& armJoint = source.emplace<JointComponent>(arm);
    armJoint.type = JointComponent::Type::Hinge;
    armJoint.connectedBody = hand;
    auto& handJoint = source.emplace<JointComponent>(hand);
    handJoint.connectedBody = outsider;

    CHECK(PrefabSerializer::SavePrefab(source, root, file.path).ok);

    PrefabSerializer::ClearCache();
    entt::registry world;
    std::vector<entt::entity> first;
    std::vector<entt::entity> second;
    PrefabSerializer::InstantiatePrefab(world, file.path, nullptr, EntityIds::kNone, &first);
    PrefabSerializer::InstantiatePrefab(world, file.path, nullptr, EntityIds::kNone, &second);

    CHECK_EQ(first.size(), size_t{3});
    CHECK_EQ(second.size(), size_t{3});
    if (first.size() == 3 && second.size() == 3) {
        for (const auto* instance : {&first, &second}) {
            const auto& arms = world.get<JointComponent>((*instance)[1]);
            CHECK_MSG(arms.connectedBody == (*instance)[2], "an inside partner is the partner of THIS instance");
            CHECK(arms.type == JointComponent::Type::Hinge);
            const auto& hands = world.get<JointComponent>((*instance)[2]);
            CHECK_MSG(hands.connectedBody == entt::null,
                      "a partner outside the subtree writes nothing, so the joint hangs from its world anchor");
        }
        CHECK(world.get<JointComponent>(first[1]).connectedBody != world.get<JointComponent>(second[1]).connectedBody);
    }
    PrefabSerializer::ClearCache();
}

static void testSavingAParentedEntityAsPrefabWritesWorldPlacement() {
    TempFile flat("test_prefabtree_world_flat.prefab");
    TempFile tree("test_prefabtree_world_tree.prefab");
    entt::registry source;
    // A rotated, uniformly scaled parent: the child's parent-relative transform is not where it stands.
    const entt::entity parent = makeEntity(source, "Parent", glm::vec3(10.0f, 4.0f, -2.0f));
    source.get<TransformComponent>(parent).rotation = glm::vec3(0.0f, 0.75f, 0.0f);
    source.get<TransformComponent>(parent).scale = glm::vec3(2.0f);
    const entt::entity child = makeChild(source, parent, "Child", glm::vec3(1.0f, 0.5f, 0.0f));
    source.get<TransformComponent>(child).rotation = glm::vec3(0.0f, 0.25f, 0.0f);
    const entt::entity leaf = makeChild(source, child, "Leaf", glm::vec3(0.0f, 0.0f, 1.0f));
    const glm::mat4 childWorld = worldOf(source, child);
    const glm::mat4 leafWorld = worldOf(source, leaf);

    // Alone: a parented entity with no children is the flat layout, at its world placement.
    CHECK(PrefabSerializer::SavePrefab(source, leaf, flat.path).ok);
    {
        Json::Value document;
        std::string error;
        CHECK_MSG(Json::Parse(slurp(flat.path), document, error), error);
        CHECK_MSG(!document.Has("Entities"), "one entity is the flat layout even when it was parented");
        PrefabSerializer::ClearCache();
        entt::registry world;
        const entt::entity placed = PrefabSerializer::InstantiatePrefab(world, flat.path);
        CHECK(placed != entt::null);
        if (placed != entt::null) {
            CHECK_MSG(maxDifference(worldOf(world, placed), leafWorld) < 1e-4f,
                      "the instance stands where the original stood, not where its local transform would put it");
        }
    }

    // As the root of a tree: the root at its world placement, the descendant relative to it as before.
    CHECK(PrefabSerializer::SavePrefab(source, child, tree.path).ok);
    {
        PrefabSerializer::ClearCache();
        entt::registry world;
        std::vector<entt::entity> created;
        PrefabSerializer::InstantiatePrefab(world, tree.path, nullptr, EntityIds::kNone, &created);
        CHECK_EQ(created.size(), size_t{2});
        if (created.size() == 2) {
            CHECK(maxDifference(worldOf(world, created[0]), childWorld) < 1e-4f);
            CHECK(maxDifference(worldOf(world, created[1]), leafWorld) < 1e-4f);
            CHECK_MSG(!world.all_of<HierarchyComponent>(created[0]), "the instance's root has no parent");
        }
    }
    PrefabSerializer::ClearCache();

    // The source is untouched by being saved.
    CHECK_NEAR(source.get<TransformComponent>(child).position.x, 1.0f);
}

static void testMalformedPrefabTreesAreRefusedBeforeAnythingIsCreated() {
    struct Case {
        const char* name;
        std::string text;
        const char* mention;   // what the refusal has to say, so that it says WHY and not only no
    };
    const auto tree = [](const std::string& entities) {
        return "{ \"Version\": 3, \"Entities\": [" + entities + "] }";
    };
    std::string oversize;
    for (size_t i = 0; i <= EntityListCodec::kMaxTreeEntities; ++i) {
        oversize += i == 0 ? "{}" : ",{\"Parent\": 0}";
    }
    const std::vector<Case> cases = {
        {"an out-of-range Parent", tree("{}, {\"Parent\": 7}"), "out-of-range Parent"},
        {"a negative Parent", tree("{}, {\"Parent\": -1}"), "out-of-range Parent"},
        {"a Parent on entity 0", tree("{\"Parent\": 1}, {\"Parent\": 0}"), "the root, has a Parent"},
        {"a second root", tree("{}, {\"Parent\": 0}, {}"), "has no Parent"},
        {"a cycle", tree("{}, {\"Parent\": 2}, {\"Parent\": 1}"), "Parent cycle"},
        {"an entity that is its own parent", tree("{}, {\"Parent\": 1}"), "Parent cycle"},
        {"an unreachable entity", tree("{}, {\"Parent\": 0}, {\"Parent\": 3}, {\"Parent\": 2}"), "Parent cycle"},
        {"an out-of-range joint partner", tree("{}, {\"Parent\": 0, \"JointConnectedBody\": 9}"), "out-of-range JointConnectedBody"},
        {"an oversize array", tree(oversize), "more than"},
        {"a non-object element", tree("{}, 5"), "is not an object"},
        {"an empty array", tree(""), "is empty"},
    };

    for (const Case& c : cases) {
        TempFile file("test_prefabtree_bad.prefab");
        writeFile(file.path, c.text);
        PrefabSerializer::ClearCache();

        entt::registry registry;
        makeEntity(registry, "Bystander", glm::vec3(0.0f));
        const size_t before = liveEntities(registry);

        SerializationResult result;
        std::vector<entt::entity> created;
        const entt::entity entity = PrefabSerializer::InstantiatePrefab(registry, file.path, &result, EntityIds::kNone, &created);
        CHECK_MSG(entity == entt::null, std::string(c.name) + " must be refused");
        CHECK_MSG(!result.ok && !result.message.empty(), std::string(c.name) + " must say why");
        CHECK_MSG(liveEntities(registry) == before, std::string(c.name) + " must create nothing");
        CHECK_MSG(created.empty(), std::string(c.name) + " must leave the out list empty");

        // The words themselves: the validator is what says why, and a refusal with no reason is a refusal nobody can act on.
        Json::Value parsed;
        std::string parseError;
        std::string why;
        if (Json::Parse(c.text, parsed, parseError)) {
            CHECK_MSG(!EntityListCodec::ValidateTree(parsed["Entities"].AsArray(), why), std::string(c.name) + " is refused by the validator itself");
            CHECK_MSG(why.find(c.mention) != std::string::npos, std::string(c.name) + " must say '" + c.mention + "', not: " + why);
        }
    }
    PrefabSerializer::ClearCache();

    // The limit itself is fine: a tree of exactly kMaxTreeEntities is accepted by the validator.
    Json::Value document;
    std::string error;
    std::string atLimit;
    for (size_t i = 0; i < EntityListCodec::kMaxTreeEntities; ++i) atLimit += i == 0 ? "{}" : ",{\"Parent\": 0}";
    CHECK_MSG(Json::Parse(tree(atLimit), document, error), error);
    CHECK(EntityListCodec::ValidateTree(document["Entities"].AsArray(), error));
}

static void testAnEntitiesKeyThatIsNotAnArrayIsRefusedAndNotReadAsOneBareEntity() {
    // "Entities" present but not an array is a damaged TREE prefab. It used to fall through to the flat layout and instantiate ONE bare
    // "Prefab Entity" with ok = true: the silent drop-the-rest outcome that a per-kind version exists to prevent.
    const char* values[] = {"{\"a\": 1}", "\"abc\"", "5", "true", "null"};
    for (const char* value : values) {
        TempFile file("test_prefabtree_notanarray.prefab");
        writeFile(file.path, std::string("{ \"Version\": 3, \"Entities\": ") + value + " }");
        PrefabSerializer::ClearCache();
        entt::registry registry;
        makeEntity(registry, "Bystander", glm::vec3(0.0f));
        SerializationResult result;
        std::vector<entt::entity> created;
        const entt::entity entity = PrefabSerializer::InstantiatePrefab(registry, file.path, &result, EntityIds::kNone, &created);
        CHECK_MSG(entity == entt::null && !result.ok, std::string("Entities: ") + value + " is refused");
        CHECK_MSG(result.message.find("Entities") != std::string::npos && result.message.find("not an array") != std::string::npos,
                  std::string("Entities: ") + value + " says why: " + result.message);
        CHECK_MSG(liveEntities(registry) == 1 && created.empty(), std::string("Entities: ") + value + " creates nothing");
    }
    PrefabSerializer::ClearCache();

    // The control: a flat prefab has no such key at all, and is the entity it always was.
    TempFile flat("test_prefabtree_flat_after.prefab");
    writeFile(flat.path, "{ \"Version\": 2, \"Tag\": \"Plain\" }");
    entt::registry registry;
    CHECK_MSG(PrefabSerializer::InstantiatePrefab(registry, flat.path) != entt::null, "a flat prefab with no Entities key is still instantiated");
    PrefabSerializer::ClearCache();
}

static void testAssetVersionIsPerFileKind() {
    CHECK_EQ(AssetVersion::kPrefab, 2);
    CHECK_EQ(AssetVersion::kPrefabTree, 3);

    // A flat prefab writes the version it always did, a tree prefab the tree's.
    TempFile flat("test_prefabtree_version_flat.prefab");
    TempFile tree("test_prefabtree_version_tree.prefab");
    entt::registry registry;
    const Chain chain = buildChain(registry);
    CHECK(PrefabSerializer::SavePrefab(registry, chain.grandchild, flat.path).ok);
    CHECK(PrefabSerializer::SavePrefab(registry, chain.root, tree.path).ok);
    Json::Value document;
    std::string error;
    CHECK(Json::Parse(slurp(flat.path), document, error));
    CHECK_EQ(AssetVersion::Read(document), 2);
    CHECK(Json::Parse(slurp(tree.path), document, error));
    CHECK_EQ(AssetVersion::Read(document), 3);

    // The prefab reader reads up to the tree's version and refuses the next, saying how far it reads.
    {
        TempFile newer("test_prefabtree_version_future.prefab");
        writeFile(newer.path, "{ \"Version\": 4, \"Entities\": [ {} ] }");
        PrefabSerializer::ClearCache();
        entt::registry world;
        SerializationResult result;
        CHECK(PrefabSerializer::InstantiatePrefab(world, newer.path, &result) == entt::null);
        CHECK_MSG(result.message.find("newer build") != std::string::npos, result.message);
        CHECK_MSG(result.message.find("reads up to 3") != std::string::npos, result.message);
        CHECK_EQ(liveEntities(world), size_t{0});
    }
    {
        TempFile ok("test_prefabtree_version_three.prefab");
        writeFile(ok.path, "{ \"Version\": 3, \"Entities\": [ { \"Tag\": \"Only\" } ] }");
        PrefabSerializer::ClearCache();
        entt::registry world;
        CHECK(PrefabSerializer::InstantiatePrefab(world, ok.path) != entt::null);
    }
    PrefabSerializer::ClearCache();

    // The other readers keep THEIR maximum. A scene one version past the scene's, and a material one past the
    // material's, are refused: the tree's version is the prefab reader's and nobody else's.
    {
        TempFile scene("test_prefabtree_version.scene");
        writeFile(scene.path, "{ \"Version\": " + std::to_string(AssetVersion::kScene + 1) + ", \"Entities\": [] }");
        entt::registry world;
        const SerializationResult result = SceneSerializer::Deserialize(world, scene.path);
        CHECK_MSG(!result.ok, "a scene past the scene's version is refused");
        CHECK_MSG(result.message.find("newer build") != std::string::npos, result.message);
    }
    {
        TempFile material("test_prefabtree_version.material");
        writeFile(material.path, "{ \"Version\": " + std::to_string(AssetVersion::kMaterial + 1) +
                                     ", \"Albedo\": [1, 1, 1, 1] }");
        MaterialLibrary library;
        CHECK_MSG(library.Acquire(material.path) == MaterialLibrary::kInvalidMaterial, "a material past the material version is refused");
    }
}

// --- CloneSubtree --------------------------------------------------------------------------------------------------

static void testCloneSubtreeKeepsAnOutsideJointPartnerAndRemapsAnInsideOne() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity anchorBody = makeEntity(registry, "AnchorBody", glm::vec3(-3.0f, 0.0f, 0.0f));
    const entt::entity folder = makeEntity(registry, "Folder", glm::vec3(5.0f, 1.0f, 0.0f));
    registry.get<TransformComponent>(folder).rotation = glm::vec3(0.1234567f, 0.7654321f, 0.0f);
    // Positions a six-digit rendering cannot hold: a copy made through default-precision text would round them.
    const entt::entity door = makeChild(registry, folder, "Door", glm::vec3(1.2345678f, 0.33333334f, -7.7654321f));
    const entt::entity handle = makeChild(registry, door, "Handle", glm::vec3(0.012345679f, 0.0f, 0.0f));
    for (const entt::entity e : {anchorBody, folder, door, handle}) EntityIds::AssignIfInUse(registry, e);

    registry.emplace<JointComponent>(door).connectedBody = anchorBody;     // outside the subtree of `door`
    registry.emplace<JointComponent>(handle).connectedBody = door;         // inside it

    // The subtree of the door: [door, handle]. The door sits under `folder`, which is not copied.
    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(registry, door);
    CHECK_EQ(copies.size(), size_t{2});
    if (copies.size() != 2) return;

    CHECK_MSG(registry.get<TagComponent>(copies[0]).tag == "Door", "the codec copies the tag; the editor adds ' Copy'");
    CHECK(registry.get<HierarchyComponent>(copies[0]).parent == folder);
    CHECK_MSG(registry.get<HierarchyComponent>(copies[1]).parent == copies[0], "a descendant hangs from the copy of its parent");

    // Same LOCAL transform, to the bit: a duplicate is not a rounding of the original.
    CHECK(sameBits(registry.get<TransformComponent>(copies[0]).position, registry.get<TransformComponent>(door).position));
    CHECK(sameBits(registry.get<TransformComponent>(copies[1]).position, registry.get<TransformComponent>(handle).position));

    // The joint of the door hangs from the SAME outside body (what Ctrl+D has always done); the handle's
    // hangs from the copy of the door.
    CHECK_MSG(registry.get<JointComponent>(copies[0]).connectedBody == anchorBody, "an outside partner is kept");
    CHECK_MSG(registry.get<JointComponent>(copies[1]).connectedBody == copies[0], "an inside partner is remapped to its copy");
    // And the originals are untouched.
    CHECK(registry.get<JointComponent>(door).connectedBody == anchorBody);
    CHECK(registry.get<JointComponent>(handle).connectedBody == door);

    // Fresh ids, never the original's.
    CHECK(EntityIds::Of(registry, copies[0]) != EntityIds::kNone);
    CHECK(EntityIds::Of(registry, copies[0]) != EntityIds::Of(registry, door));
    CHECK(EntityIds::Of(registry, copies[1]) != EntityIds::Of(registry, handle));
    CHECK(EntityIds::Of(registry, copies[0]) != EntityIds::Of(registry, copies[1]));

    // A single entity, then a root with no parent: the same rules, the copy a root.
    const std::vector<entt::entity> alone = EntityListCodec::CloneSubtree(registry, anchorBody);
    CHECK_EQ(alone.size(), size_t{1});
    if (alone.size() == 1) CHECK(!registry.all_of<HierarchyComponent>(alone[0]));

    CHECK(EntityListCodec::CloneSubtree(registry, entt::null).empty());
}

static void testCloneSubtreeOfARingParentsTheCopyOnce() {
    // A hand-edited scene can load a Parent ring (the scene reader does not check for cycles). The root of the ring has a parent INSIDE
    // its own subtree, so the copy's root already hangs from the copy of that parent when ReadArray is done, and "sit beside the
    // original" must not add a second HierarchyComponent to it (EnTT asserts on a second emplace in a Debug build and, in Release,
    // puts the same entity in the pool twice). The copy is a ring of its own, as faithful as the original.
    entt::registry ring;
    const entt::entity a = makeEntity(ring, "A", glm::vec3(1.0f, 0.0f, 0.0f));
    const entt::entity b = makeEntity(ring, "B", glm::vec3(2.0f, 0.0f, 0.0f));
    ring.emplace<HierarchyComponent>(a, b);
    ring.emplace<HierarchyComponent>(b, a);

    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(ring, a);
    CHECK_EQ(copies.size(), size_t{2});
    if (copies.size() != 2) return;

    const auto* pool = static_cast<const entt::registry&>(ring).storage<HierarchyComponent>();
    CHECK_MSG(pool != nullptr && pool->size() == 4, "four parented entities, each once in the pool: " + std::to_string(pool ? pool->size() : 0));
    size_t iterated = 0;
    for ([[maybe_unused]] const entt::entity entity : ring.view<HierarchyComponent>()) ++iterated;
    CHECK_MSG(iterated == 4, "and the view yields each of them once: " + std::to_string(iterated));
    CHECK_MSG(ring.get<HierarchyComponent>(copies[0]).parent == copies[1] && ring.get<HierarchyComponent>(copies[1]).parent == copies[0],
              "the copy is a ring of its own");
    CHECK_MSG(ring.get<HierarchyComponent>(a).parent == b && ring.get<HierarchyComponent>(b).parent == a, "and the original ring is as it was");
}

static void testASubtreeLargerThanATreePrefabMayBeIsNeitherSavedNorCloned() {
    // The limit InstantiatePrefab refuses above, applied where the file or the copy is MADE, so that nothing is saved that cannot be
    // instantiated: "Save as Prefab" on a root with 17000 children used to report "Saved prefab (17001 entities)" and write a file
    // every later spawn refused. The header's "the most entities a tree prefab or a clone may hold" is now the code's too.
    const auto build = [](entt::registry& registry, size_t total) {
        const entt::entity root = makeEntity(registry, "Root", glm::vec3(0.0f));
        for (size_t i = 1; i < total; ++i) makeChild(registry, root, "Leaf", glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
        return root;
    };
    TempFile file("test_prefabtree_toolarge.prefab");

    entt::registry big;
    const entt::entity root = build(big, EntityListCodec::kMaxTreeEntities + 1);
    writeFile(file.path, "previous prefab contents\n");
    const SerializationResult refused = PrefabSerializer::SavePrefab(big, root, file.path);
    CHECK_MSG(!refused.ok, "a subtree one over the limit is not saved");
    CHECK_MSG(refused.message.find(std::to_string(EntityListCodec::kMaxTreeEntities)) != std::string::npos &&
                  refused.message.find("more than") != std::string::npos,
              "and says why, with the limit: " + refused.message);
    CHECK_MSG(slurp(file.path) == "previous prefab contents\n", "and the file that was there is untouched, not truncated or replaced");
    CHECK_MSG(::test::tempFilesBeside(file.path).empty(), "with no temporary left beside it");

    const size_t before = liveEntities(big);
    CHECK_MSG(EntityListCodec::CloneSubtree(big, root).empty(), "and it is not cloned");
    CHECK_MSG(liveEntities(big) == before, "a refused clone makes nothing");

    // The limit itself is fine, both ways, and what is saved there instantiates.
    entt::registry atLimit;
    const entt::entity top = build(atLimit, EntityListCodec::kMaxTreeEntities);
    std::remove(file.path.c_str());
    const SerializationResult saved = PrefabSerializer::SavePrefab(atLimit, top, file.path);
    CHECK_MSG(saved.ok, saved.message);
    PrefabSerializer::ClearCache();
    entt::registry world;
    SerializationResult loaded;
    std::vector<entt::entity> created;
    CHECK_MSG(PrefabSerializer::InstantiatePrefab(world, file.path, &loaded, EntityIds::kNone, &created) != entt::null && created.size() == EntityListCodec::kMaxTreeEntities,
              "a subtree of exactly the limit is saved and instantiates: " + loaded.message);
    PrefabSerializer::ClearCache();
    CHECK_MSG(EntityListCodec::CloneSubtree(atLimit, top).size() == EntityListCodec::kMaxTreeEntities, "and is cloned");
}

static void testARootThatHangsFromItsOwnSubtreeIsNotSavedAsAPrefabNoOneCouldInstantiate() {
    // The root of a Parent ring has a parent inside its own subtree, so the tree writer gives element 0 a "Parent", which ValidateTree
    // refuses (the root hangs from nothing inside the prefab): the file could never be instantiated. Refused where it would be made.
    entt::registry ring;
    const entt::entity a = makeEntity(ring, "A", glm::vec3(0.0f));
    const entt::entity b = makeEntity(ring, "B", glm::vec3(0.0f));
    ring.emplace<HierarchyComponent>(a, b);
    ring.emplace<HierarchyComponent>(b, a);
    TempFile file("test_prefabtree_ring.prefab");
    const SerializationResult refused = PrefabSerializer::SavePrefab(ring, a, file.path);
    CHECK_MSG(!refused.ok && refused.message.find("cycle") != std::string::npos, "a ring is refused, and says so: " + refused.message);
    CHECK_MSG(!std::filesystem::exists(file.path), "and nothing is written");

    // A SINGLE entity that is its own parent is malformed too, but its file is the flat layout, which carries no Parent at all: it saves
    // and instantiates as the one entity it is (the refusal is the tree layout's, for a root that would be written with a Parent).
    entt::registry selfish;
    const entt::entity loop = makeEntity(selfish, "Loop", glm::vec3(0.0f));
    selfish.emplace<HierarchyComponent>(loop, loop);
    CHECK_MSG(PrefabSerializer::SavePrefab(selfish, loop, file.path).ok, "an entity that is its own parent is saved as the one entity it is");
    PrefabSerializer::ClearCache();
    entt::registry world;
    CHECK_MSG(PrefabSerializer::InstantiatePrefab(world, file.path) != entt::null, "and the file instantiates");
    PrefabSerializer::ClearCache();
}

// --- the subtree primitives ----------------------------------------------------------------------------------

static void testCollectSubtreesListsEachRootBeforeItsDescendants() {
    entt::registry registry;
    const entt::entity a = makeEntity(registry, "A", glm::vec3(0.0f));
    const entt::entity b = makeChild(registry, a, "B", glm::vec3(0.0f));
    const entt::entity c = makeChild(registry, a, "C", glm::vec3(0.0f));
    const entt::entity d = makeChild(registry, b, "D", glm::vec3(0.0f));
    const entt::entity e = makeChild(registry, b, "E", glm::vec3(0.0f));
    const entt::entity lone = makeEntity(registry, "Lone", glm::vec3(0.0f));

    std::vector<entt::entity> out;
    TransformSystem::CollectSubtree(registry, a, out);
    CHECK_EQ(out.size(), size_t{5});
    CHECK(!out.empty() && out.front() == a);
    for (const entt::entity member : {a, b, c, d, e}) CHECK(std::find(out.begin(), out.end(), member) != out.end());
    CHECK(std::find(out.begin(), out.end(), lone) == out.end());
    // Every entity comes after its parent: the order a file is written in, and the reverse of the order
    // it is taken apart in.
    for (size_t i = 0; i < out.size(); ++i) {
        if (const auto* hierarchy = registry.try_get<HierarchyComponent>(out[i]); hierarchy && out[i] != a) {
            const auto at = std::find(out.begin(), out.end(), hierarchy->parent);
            CHECK(at != out.end() && static_cast<size_t>(at - out.begin()) < i);
        }
    }

    // Two roots, in the order given: each root first, then its descendants. A root that is also a descendant
    // of an earlier one is listed again under it, and a caller that cares removes the repeat.
    const std::vector<entt::entity> roots = {b, lone, a};
    TransformSystem::CollectSubtrees(registry, roots, out);
    CHECK_EQ(out.size(), size_t{3 + 1 + 5});
    CHECK(out.size() > 4 && out[0] == b);
    CHECK(out.size() > 4 && out[3] == lone);
    CHECK(out.size() > 4 && out[4] == a);

    // A root that no longer exists is skipped, not listed.
    std::vector<entt::entity> withDead = {lone, b};
    const entt::entity gone = makeEntity(registry, "Gone", glm::vec3(0.0f));
    registry.destroy(gone);
    withDead.push_back(gone);
    TransformSystem::CollectSubtrees(registry, withDead, out);
    CHECK_EQ(out.size(), size_t{1 + 3});

    // The same world built twice lists the same positions in the same order: nothing here depends on an address
    // or on an unordered container's order.
    const auto positions = [](entt::registry& r, entt::entity root) {
        std::vector<entt::entity> list;
        TransformSystem::CollectSubtree(r, root, list);
        std::vector<uint32_t> indices;
        for (const entt::entity member : list) indices.push_back(static_cast<uint32_t>(entt::to_entity(member)));
        return indices;
    };
    entt::registry twin;
    const entt::entity ta = makeEntity(twin, "A", glm::vec3(0.0f));
    const entt::entity tb = makeChild(twin, ta, "B", glm::vec3(0.0f));
    makeChild(twin, ta, "C", glm::vec3(0.0f));
    makeChild(twin, tb, "D", glm::vec3(0.0f));
    makeChild(twin, tb, "E", glm::vec3(0.0f));
    CHECK(positions(registry, a) == positions(twin, ta));
}

static void testCollectSubtreesOrdersSiblingsByThePoolAndSurvivesAMalformedHierarchy() {
    // The children of a parent come in the order view<HierarchyComponent> yields them: registry state, so that the same world
    // gives the same list in every run, and so that "the entity indices a later spawn is given" is a property of the world.
    entt::registry registry;
    const entt::entity parent = makeEntity(registry, "Parent", glm::vec3(0.0f));
    for (int i = 0; i < 6; ++i) makeChild(registry, parent, "Kid", glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
    std::vector<entt::entity> poolOrder;
    for (const entt::entity entity : registry.view<HierarchyComponent>()) poolOrder.push_back(entity);
    std::vector<entt::entity> out;
    TransformSystem::CollectSubtree(registry, parent, out);
    CHECK_EQ(out.size(), size_t{7});
    CHECK(out.size() == 7 && std::equal(poolOrder.begin(), poolOrder.end(), out.begin() + 1));

    // A ring (a -> b -> c -> a), which no tool makes and a hand-edited scene can: the walk ends, each entity once.
    entt::registry ring;
    const entt::entity a = makeEntity(ring, "A", glm::vec3(0.0f));
    const entt::entity b = makeEntity(ring, "B", glm::vec3(0.0f));
    const entt::entity c = makeEntity(ring, "C", glm::vec3(0.0f));
    ring.emplace<HierarchyComponent>(a, c);
    ring.emplace<HierarchyComponent>(b, a);
    ring.emplace<HierarchyComponent>(c, b);
    TransformSystem::CollectSubtree(ring, a, out);
    CHECK_MSG(out.size() == 3, "a ring lists each of its three entities once, and ends");
    CHECK_EQ(TransformSystem::DestroySubtree(ring, a), size_t{3});
    CHECK(!ring.valid(a) && !ring.valid(b) && !ring.valid(c));

    // NO DEPTH BOUND on the collection. It had IsDescendantOf's 4096, and a chain of 5000 (which a tree prefab or a scene may
    // legally hold: ValidateTree limits the COUNT, not the depth) was listed to 4097 deep and no further, so DestroySubtree
    // destroyed the first 4097 and left 903 alive, one of them with a Parent that was now a destroyed handle (the review finding).
    // Termination does not need a depth: each entity is listed once, so a ring ends, and the walk is a loop, not a recursion.
    entt::registry deep;
    entt::entity top = makeEntity(deep, "Top", glm::vec3(0.0f));
    entt::entity tip = top;
    for (int i = 0; i < 5000; ++i) tip = makeChild(deep, tip, "Link", glm::vec3(0.0f));
    TransformSystem::CollectSubtree(deep, top, out);
    CHECK_MSG(out.size() == 5001, "the root and every one of the 5000 levels under it: " + std::to_string(out.size()));
    CHECK_MSG(out.front() == top && out.back() == tip, "parents before children, down to the tip");
    CHECK_EQ(TransformSystem::DestroySubtree(deep, top), size_t{5001});
    size_t survivors = 0;
    for (const entt::entity entity : deep.view<TagComponent>()) { (void)entity; ++survivors; }
    CHECK_MSG(survivors == 0, "nothing of the chain is left alive, with or without a Parent that names a destroyed handle: " + std::to_string(survivors));
}

static void testCollectSubtreesWithNoHierarchyWalksNothing() {
    entt::registry registry;
    std::vector<entt::entity> bullets;
    for (int i = 0; i < 50; ++i) bullets.push_back(makeEntity(registry, "Bullet", glm::vec3(static_cast<float>(i), 0.0f, 0.0f)));
    const auto* hierarchyPool = static_cast<const entt::registry&>(registry).storage<HierarchyComponent>();
    CHECK_MSG(hierarchyPool == nullptr || hierarchyPool->empty(), "the world has no hierarchy");

    std::vector<entt::entity> out;
    TransformSystem::CollectSubtrees(registry, bullets, out);
    CHECK_MSG(out == bullets, "with nothing parented the answer is the roots, in order");

    // A root that is gone, or null, is not a subtree: the fast path says so too, and keeps the rest in their order.
    const entt::entity gone = makeEntity(registry, "Gone", glm::vec3(0.0f));
    registry.destroy(gone);
    const std::vector<entt::entity> withDead = {bullets[0], gone, entt::null, bullets[1]};
    out.clear();
    TransformSystem::CollectSubtrees(registry, withDead, out);
    CHECK_MSG(out.size() == 2 && out[0] == bullets[0] && out[1] == bullets[1],
              "a destroyed or null root is dropped from the answer even when nothing is parented");

    CHECK_EQ(TransformSystem::DestroySubtrees(registry, bullets), size_t{50});
    CHECK_EQ(liveEntities(registry), size_t{0});
    // And again: every root is already gone, and that is not an error.
    CHECK_EQ(TransformSystem::DestroySubtrees(registry, bullets), size_t{0});
}

static void testDestroySubtreesRemovesEveryEntityOnce() {
    entt::registry registry;
    const entt::entity a = makeEntity(registry, "A", glm::vec3(0.0f));
    const entt::entity a1 = makeChild(registry, a, "A1", glm::vec3(0.0f));
    const entt::entity a2 = makeChild(registry, a1, "A2", glm::vec3(0.0f));
    const entt::entity b = makeEntity(registry, "B", glm::vec3(0.0f));
    const entt::entity b1 = makeChild(registry, b, "B1", glm::vec3(0.0f));
    const entt::entity keeper = makeEntity(registry, "Keeper", glm::vec3(0.0f));
    const entt::entity keeperChild = makeChild(registry, keeper, "KeeperChild", glm::vec3(0.0f));

    // Two roots and a descendant of one, queued BEFORE its own root, and a root twice: every entity goes
    // exactly once and nothing else does.
    const std::vector<entt::entity> roots = {a2, a, b, b};
    CHECK_EQ(TransformSystem::DestroySubtrees(registry, roots), size_t{5});
    for (const entt::entity gone : {a, a1, a2, b, b1}) CHECK(!registry.valid(gone));
    CHECK(registry.valid(keeper) && registry.valid(keeperChild));
    CHECK(registry.get<HierarchyComponent>(keeperChild).parent == keeper);

    CHECK_EQ(TransformSystem::DestroySubtree(registry, keeper), size_t{2});
    CHECK_EQ(liveEntities(registry), size_t{0});
}

static void testDestroyOrderIsAFunctionOfTheRegistryAndGivesTheSameIndices() {
    // The state hash is seeded by an entity's index when it has no stable id, and EnTT hands a freed index back to
    // the next entity made: so the ORDER a subtree is destroyed in decides which index the next spawn gets, and two
    // runs agree on the indices only if both agree on that order. It is the reverse of the collected order, so the
    // root is released last and is the first index handed out again.
    const auto run = [](std::vector<uint32_t>& made, uint32_t& rootIndex) {
        entt::registry registry;
        const entt::entity root = makeEntity(registry, "Root", glm::vec3(0.0f));
        const entt::entity left = makeChild(registry, root, "Left", glm::vec3(0.0f));
        const entt::entity right = makeChild(registry, root, "Right", glm::vec3(0.0f));
        makeChild(registry, left, "LeftLeaf", glm::vec3(0.0f));
        makeChild(registry, right, "RightLeaf", glm::vec3(0.0f));
        rootIndex = static_cast<uint32_t>(entt::to_entity(root));
        TransformSystem::DestroySubtree(registry, root);
        for (int i = 0; i < 6; ++i) {
            made.push_back(static_cast<uint32_t>(entt::to_entity(registry.create())));
        }
    };
    std::vector<uint32_t> first;
    std::vector<uint32_t> second;
    uint32_t firstRoot = 0;
    uint32_t secondRoot = 0;
    run(first, firstRoot);
    run(second, secondRoot);
    CHECK(first == second);
    CHECK_MSG(!first.empty() && first.front() == firstRoot, "the root was released last, so it is handed out first");
    CHECK(firstRoot == secondRoot);
}

static void testDecomposeWorldIsTheInverseOfAModelMatrix() {
    TransformComponent source;
    source.position = glm::vec3(3.0f, -2.0f, 5.0f);
    source.rotation = glm::vec3(0.2f, 0.4f, -0.3f);
    source.scale = glm::vec3(1.5f, 2.0f, 0.5f);

    TransformComponent out;
    TransformSystem::DecomposeWorld(source.getModelMatrix(), out);
    CHECK_NEAR(out.position.x, 3.0f);
    CHECK_NEAR(out.position.y, -2.0f);
    CHECK_NEAR(out.position.z, 5.0f);
    CHECK_NEAR(out.rotation.x, 0.2f);
    CHECK_NEAR(out.rotation.y, 0.4f);
    CHECK_NEAR(out.rotation.z, -0.3f);
    CHECK_NEAR(out.scale.x, 1.5f);
    CHECK_NEAR(out.scale.y, 2.0f);
    CHECK_NEAR(out.scale.z, 0.5f);

    // A matrix with no area is left as it was: rotation and scale are not touched, the position still is.
    TransformComponent flat;
    flat.rotation = glm::vec3(1.0f, 2.0f, 3.0f);
    flat.scale = glm::vec3(4.0f, 5.0f, 6.0f);
    glm::mat4 degenerate(0.0f);
    degenerate[3] = glm::vec4(7.0f, 8.0f, 9.0f, 1.0f);
    TransformSystem::DecomposeWorld(degenerate, flat);
    CHECK_NEAR(flat.position.x, 7.0f);
    CHECK_NEAR(flat.rotation.y, 2.0f);
    CHECK_NEAR(flat.scale.z, 6.0f);
}

// --- the codec itself ----------------------------------------------------------------------------------------

static void testWriteArrayThenReadArrayRebuildsTheLinks() {
    entt::registry source;
    const Chain chain = buildChain(source);
    const entt::entity partner = makeChild(source, chain.root, "Partner", glm::vec3(0.0f, 1.0f, 0.0f));
    source.emplace<JointComponent>(chain.grandchild).connectedBody = partner;

    const std::vector<entt::entity> ordered = {chain.root, chain.child, chain.grandchild, partner};
    std::ostringstream text;
    text << "{ \"Entities\": [\n";
    EntityListCodec::WriteArray(source, ordered, text, "  ");
    text << "] }\n";

    Json::Value document;
    std::string error;
    CHECK_MSG(Json::Parse(text.str(), document, error), error);
    const auto& array = document["Entities"].AsArray();
    CHECK_EQ(array.size(), size_t{4});
    CHECK(EntityListCodec::Validate(array, error));
    CHECK(EntityListCodec::ValidateTree(array, error));

    entt::registry world;
    const std::vector<entt::entity> created = EntityListCodec::ReadArray(world, array);
    CHECK_EQ(created.size(), size_t{4});
    if (created.size() == 4) {
        CHECK(world.get<HierarchyComponent>(created[1]).parent == created[0]);
        CHECK(world.get<HierarchyComponent>(created[2]).parent == created[1]);
        CHECK(world.get<HierarchyComponent>(created[3]).parent == created[0]);
        CHECK(world.get<JointComponent>(created[2]).connectedBody == created[3]);
        CHECK(world.get<TagComponent>(created[3]).tag == "Partner");
    }

    // The root's transform can be replaced in the text, and only the root's.
    TransformComponent replacement;
    replacement.position = glm::vec3(100.0f, 0.0f, 0.0f);
    std::ostringstream replaced;
    replaced << "{ \"Entities\": [\n";
    EntityListCodec::WriteArray(source, ordered, replaced, "  ", &replacement);
    replaced << "] }\n";
    Json::Value other;
    CHECK(Json::Parse(replaced.str(), other, error));
    const auto& replacedArray = other["Entities"].AsArray();
    CHECK_EQ(replacedArray.size(), size_t{4});
    if (replacedArray.size() == 4) {
        CHECK_NEAR(replacedArray[0]["Transform"]["Position"].AsArray()[0].AsFloat(), 100.0f);
        CHECK_NEAR(replacedArray[1]["Transform"]["Position"].AsArray()[0].AsFloat(), 2.0f);
    }

    // An empty list writes nothing at all.
    std::ostringstream none;
    EntityListCodec::WriteArray(source, {}, none, "  ");
    CHECK(none.str().empty());
}

static void testANonObjectElementIsSkippedByTheSceneStyleReaders() {
    // A hand-edited scene can hold a stray number or null among its entities; the scene loader has always stepped over it. The codec's
    // two walks do the same: Validate calls its check once per OBJECT, counting objects only, and ReadArray makes an entity per object
    // and resolves a Parent index against the objects.
    Json::Value document;
    std::string error;
    CHECK_MSG(Json::Parse("{ \"Entities\": [ {\"Tag\": \"A\"}, 5, null, {\"Tag\": \"B\", \"Parent\": 0}, \"x\", {\"Tag\": \"C\", \"Parent\": 1} ] }", document, error), error);
    const Json::Array& array = document["Entities"].AsArray();

    std::vector<size_t> seen;
    const bool ok = EntityListCodec::Validate(array, error, [&seen](const Json::Value&, size_t index, std::string&) {
        seen.push_back(index);
        return true;
    });
    CHECK_MSG(ok, error);
    CHECK_MSG(seen == (std::vector<size_t>{0, 1, 2}), "the check is called once per object, numbered among the objects");

    entt::registry registry;
    const std::vector<entt::entity> made = EntityListCodec::ReadArray(registry, array);
    CHECK_EQ(made.size(), size_t{3});
    CHECK_EQ(liveEntities(registry), size_t{3});
    if (made.size() != 3) return;
    CHECK_MSG(registry.get<TagComponent>(made[1]).tag == "B" && registry.get<TagComponent>(made[2]).tag == "C", "in the order of the file");
    const auto* b = registry.try_get<HierarchyComponent>(made[1]);
    const auto* c = registry.try_get<HierarchyComponent>(made[2]);
    CHECK_MSG(b != nullptr && b->parent == made[0], "a Parent index counts objects: 0 is the first");
    CHECK_MSG(c != nullptr && c->parent == made[1], "and 1 is the second object, not the stray element");
}

static void testValidateRefusesWhatTheSceneLoaderRefused() {
    const auto parse = [](const std::string& text) {
        Json::Value document;
        std::string error;
        Json::Parse(text, document, error);
        return document;
    };
    std::string error;
    CHECK(EntityListCodec::Validate(parse("{ \"Entities\": [ {}, {\"Parent\": 0} ] }")["Entities"].AsArray(), error));
    CHECK(!EntityListCodec::Validate(parse("{ \"Entities\": [ {\"Parent\": 1} ] }")["Entities"].AsArray(), error));
    CHECK_MSG(error.find("out-of-range Parent") != std::string::npos, error);
    CHECK(!EntityListCodec::Validate(parse("{ \"Entities\": [ {\"JointConnectedBody\": 3} ] }")["Entities"].AsArray(), error));
    CHECK_MSG(error.find("out-of-range JointConnectedBody") != std::string::npos, error);
    // A non-object element is skipped and does not count: index 1 is out of range in a list of one object.
    CHECK(!EntityListCodec::Validate(parse("{ \"Entities\": [ {}, 7, {\"Parent\": 2} ] }")["Entities"].AsArray(), error));
    CHECK(EntityListCodec::Validate(parse("{ \"Entities\": [ {}, 7, {\"Parent\": 1} ] }")["Entities"].AsArray(), error));
    // The caller's own check runs first, per object, in order.
    size_t calls = 0;
    CHECK(!EntityListCodec::Validate(parse("{ \"Entities\": [ {}, {} ] }")["Entities"].AsArray(), error,
                                     [&calls](const Json::Value&, size_t index, std::string& message) {
                                         ++calls;
                                         if (index == 1) {
                                             message = "refused by the caller";
                                             return false;
                                         }
                                         return true;
                                     }));
    CHECK_EQ(calls, size_t{2});
    CHECK(error == "refused by the caller");
}

// --- references inside a copy ----------------------------------------------------------------------------------------------------------------------------------------

// A menu: a panel with two buttons that name each other, one that names itself, one that names a button outside the panel, and a prop on a child that names the panel.
struct Menu {
    entt::entity panel{entt::null}, a{entt::null}, b{entt::null}, prop{entt::null};
};

static Menu buildMenu(entt::registry& registry, entt::entity outside) {
    Menu menu;
    menu.panel = makeEntity(registry, "Panel", glm::vec3(0.0f));
    menu.a = makeChild(registry, menu.panel, "A", glm::vec3(1.0f, 0.0f, 0.0f));
    menu.b = makeChild(registry, menu.panel, "B", glm::vec3(2.0f, 0.0f, 0.0f));
    menu.prop = makeChild(registry, menu.panel, "Prop", glm::vec3(3.0f, 0.0f, 0.0f));
    for (const entt::entity e : {menu.panel, menu.a, menu.b, menu.prop}) EntityIds::AssignIfInUse(registry, e);
    UINavigationNeighboursComponent& a = registry.emplace<UINavigationNeighboursComponent>(menu.a);
    a.down = EntityRef{EntityIds::Of(registry, menu.b)};
    a.left = EntityRef{EntityIds::Of(registry, menu.a)};
    a.right = EntityRef{EntityIds::Of(registry, outside)};
    registry.emplace<UINavigationNeighboursComponent>(menu.b).up = EntityRef{EntityIds::Of(registry, menu.a)};
    registry.emplace<BoneAttachComponent>(menu.prop).skinned = EntityRef{EntityIds::Of(registry, menu.panel)};
    return menu;
}

// The references of a copy name the copy's own entities; the one to a button outside the panel names what it did. The entities are found by their tags: the order of a subtree is the registry's.
static void checkTheCopysOwn(entt::registry& registry, const std::vector<entt::entity>& copy, EntityIds::Id outside, const std::string& what) {
    CHECK_EQ(copy.size(), size_t{4});
    const auto tagged = [&](const char* tag) {
        for (const entt::entity e : copy) {
            if (registry.get<TagComponent>(e).tag == tag) return e;
        }
        return entt::entity{entt::null};
    };
    const entt::entity panel = tagged("Panel"), buttonA = tagged("A"), buttonB = tagged("B"), attached = tagged("Prop");
    CHECK(panel != entt::null && buttonA != entt::null && buttonB != entt::null && attached != entt::null);
    if (buttonA == entt::null || buttonB == entt::null || attached == entt::null) return;
    const auto* a = registry.try_get<UINavigationNeighboursComponent>(buttonA);
    const auto* b = registry.try_get<UINavigationNeighboursComponent>(buttonB);
    const auto* prop = registry.try_get<BoneAttachComponent>(attached);
    CHECK(a != nullptr && b != nullptr && prop != nullptr);
    if (a == nullptr || b == nullptr || prop == nullptr) return;
    CHECK_MSG(a->down.Resolve(registry) == buttonB, what + ": A's down is the copy's B");
    CHECK_MSG(a->left.Resolve(registry) == buttonA, what + ": a button that names itself names its copy");
    CHECK_MSG(b->up.Resolve(registry) == buttonA, what + ": B's up is the copy's A");
    CHECK_MSG(prop->skinned.Resolve(registry) == panel, what + ": the prop's skinned is the copy's panel");
    CHECK_MSG(a->right.id == outside && a->up.id == EntityIds::kNone, what + ": what names nothing inside is as written");
}

static void testADuplicatedSubtreesReferencesFollowItsCopies() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity other = makeEntity(registry, "Other", glm::vec3(0.0f, 5.0f, 0.0f));
    EntityIds::AssignIfInUse(registry, other);
    const Menu menu = buildMenu(registry, other);
    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(registry, menu.panel);
    checkTheCopysOwn(registry, copies, EntityIds::Of(registry, other), "duplicate");
    // The original names its own, as before.
    CHECK(registry.get<UINavigationNeighboursComponent>(menu.a).down.Resolve(registry) == menu.b);
    CHECK(registry.get<BoneAttachComponent>(menu.prop).skinned.Resolve(registry) == menu.panel);
}

static void testAPrefabsReferencesFollowItsInstances() {
    TempFile file("test_prefabtree_refs.prefab");
    TempFile flat("test_prefabtree_refs_flat.prefab");
    EntityIds::Id outsideId = EntityIds::kNone;
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity other = makeEntity(registry, "Other", glm::vec3(0.0f, 5.0f, 0.0f));
        EntityIds::AssignIfInUse(registry, other);
        outsideId = EntityIds::Of(registry, other);
        const Menu menu = buildMenu(registry, other);
        CHECK(PrefabSerializer::SavePrefab(registry, menu.panel, file.path).ok);
        // A lone button that holds the focus where it is.
        const entt::entity lone = makeEntity(registry, "Lone", glm::vec3(0.0f));
        EntityIds::AssignIfInUse(registry, lone);
        registry.emplace<UINavigationNeighboursComponent>(lone).down = EntityRef{EntityIds::Of(registry, lone)};
        CHECK(PrefabSerializer::SavePrefab(registry, lone, flat.path).ok);
    }
    // Another scene, whose own entities hold the numbers the prefab's entities held where they were saved.
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> own;
    for (int i = 0; i < 8; ++i) {
        own.push_back(makeEntity(registry, "Own", glm::vec3(static_cast<float>(i), 0.0f, 0.0f)));
        EntityIds::AssignIfInUse(registry, own.back());
    }
    for (int turn = 0; turn < 2; ++turn) {   // twice: the second is cached, and must not see the first's rewrite
        std::vector<entt::entity> made;
        SerializationResult result;
        CHECK(PrefabSerializer::InstantiatePrefab(registry, file.path, &result, EntityIds::kNone, &made) != entt::null);
        checkTheCopysOwn(registry, made, outsideId, "instance");
    }
    const entt::entity lone = PrefabSerializer::InstantiatePrefab(registry, flat.path);
    CHECK(lone != entt::null);
    const auto* named = registry.try_get<UINavigationNeighboursComponent>(lone);
    CHECK_MSG(named != nullptr && named->down.Resolve(registry) == lone, "a lone button that named itself names itself");

    // A registry that is not in use gives no ids, and its files are read as they always were.
    entt::registry bare;
    std::vector<entt::entity> made;
    CHECK(PrefabSerializer::InstantiatePrefab(bare, file.path, nullptr, EntityIds::kNone, &made) != entt::null);
    CHECK_EQ(made.size(), size_t{4});
    CHECK(!EntityIds::InUse(bare));
}

static void testAPrefabWithNoReferenceInsideWritesNoId() {
    TempFile file("test_prefabtree_norefs.prefab");
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity other = makeEntity(registry, "Other", glm::vec3(0.0f));
    const entt::entity root = makeEntity(registry, "Root", glm::vec3(0.0f));
    const entt::entity child = makeChild(registry, root, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
    for (const entt::entity e : {other, root, child}) EntityIds::AssignIfInUse(registry, e);
    registry.emplace<UINavigationNeighboursComponent>(child).up = EntityRef{EntityIds::Of(registry, other)};
    CHECK(PrefabSerializer::SavePrefab(registry, root, file.path).ok);
    CHECK_MSG(slurp(file.path).find("PrefabId") == std::string::npos, "a prefab whose entities nothing inside names holds no id");
}

static void runTests() {
    testPrefabWithoutDescendantsKeepsTheFlatLayout();
    testPrefabTreeKeepsParentLinksInsideEachInstance();
    testATreeRootWithNoTagOrTransformGetsTheDefaultsAFlatPrefabGets();
    testPrefabTreeRemapsJointConnectedBody();
    testSavingAParentedEntityAsPrefabWritesWorldPlacement();
    testMalformedPrefabTreesAreRefusedBeforeAnythingIsCreated();
    testAnEntitiesKeyThatIsNotAnArrayIsRefusedAndNotReadAsOneBareEntity();
    testAssetVersionIsPerFileKind();
    testCloneSubtreeKeepsAnOutsideJointPartnerAndRemapsAnInsideOne();
    testCloneSubtreeOfARingParentsTheCopyOnce();
    testASubtreeLargerThanATreePrefabMayBeIsNeitherSavedNorCloned();
    testARootThatHangsFromItsOwnSubtreeIsNotSavedAsAPrefabNoOneCouldInstantiate();
    testCollectSubtreesListsEachRootBeforeItsDescendants();
    testCollectSubtreesOrdersSiblingsByThePoolAndSurvivesAMalformedHierarchy();
    testCollectSubtreesWithNoHierarchyWalksNothing();
    testDestroySubtreesRemovesEveryEntityOnce();
    testDestroyOrderIsAFunctionOfTheRegistryAndGivesTheSameIndices();
    testDecomposeWorldIsTheInverseOfAModelMatrix();
    testWriteArrayThenReadArrayRebuildsTheLinks();
    testANonObjectElementIsSkippedByTheSceneStyleReaders();
    testValidateRefusesWhatTheSceneLoaderRefused();
    testADuplicatedSubtreesReferencesFollowItsCopies();
    testAPrefabsReferencesFollowItsInstances();
    testAPrefabWithNoReferenceInsideWritesNoId();
}

TEST_MAIN("test_prefabtree", 260)
