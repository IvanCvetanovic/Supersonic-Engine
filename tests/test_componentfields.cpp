// A game's own component, described once, saved and edited from one list of fields.
//
// What is checked is everything that does not need a window: the component goes
// through the scene file and comes back, a field the file does not mention keeps its
// default (which is what makes adding a field later safe), a bad value degrades one
// field and not the whole component, and what the inspector is offered - the fields,
// in order, with their types, editing the live component - is what the visitor sees.
// The ImGui widgets themselves are a window's business.

#include "TestHarness.hpp"

#include "core/AssetDatabase.hpp"
#include "core/ComponentCodec.hpp"
#include "core/ComponentFields.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

struct Boss {
    int hitPoints{100};
    float rage{0.25f};
    bool enraged{false};
    std::string title{"the Unnamed"};
    glm::vec2 patrol{1.0f, 2.0f};
    glm::vec3 lair{0.0f, 1.0f, 0.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
};

// A component that points at a project file, by the file's identity.
struct Badge {
    AssetLink icon;
    int rank{1};
};

// A component that points at another entity, by its stable id.
struct Turret {
    EntityRef target;
    int shots{0};
};

void registerBoss() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
    const bool ok = RegisterDescribedComponent<Boss>(
        "Boss",
        ComponentFields::Field("hitPoints", &Boss::hitPoints),
        ComponentFields::Field("rage", &Boss::rage),
        ComponentFields::Field("enraged", &Boss::enraged),
        ComponentFields::Field("title", &Boss::title),
        ComponentFields::Field("patrol", &Boss::patrol),
        ComponentFields::Field("lair", &Boss::lair),
        ComponentFields::Field("tint", &Boss::tint));
    CHECK_MSG(ok, "the component registers");
}

void unregister() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
}

// Records what the inspector would be shown, and can edit through it.
struct Recorder final : FieldVisitor {
    std::vector<std::string> seen;   // "name:Type" in the order visited
    void Bool(const char* n, bool& v) override { seen.push_back(std::string(n) + ":Bool"); if (editBool) v = !v; }
    void Int(const char* n, int& v) override { seen.push_back(std::string(n) + ":Int"); if (editInt) v += 7; }
    void Float(const char* n, float&) override { seen.push_back(std::string(n) + ":Float"); }
    void String(const char* n, std::string& v) override { seen.push_back(std::string(n) + ":String"); if (editString) v += "!"; }
    void Vec2(const char* n, glm::vec2&) override { seen.push_back(std::string(n) + ":Vec2"); }
    void Vec3(const char* n, glm::vec3&) override { seen.push_back(std::string(n) + ":Vec3"); }
    void Vec4(const char* n, glm::vec4&) override { seen.push_back(std::string(n) + ":Vec4"); }
    void Entity(const char* n, EntityRef& v) override { seen.push_back(std::string(n) + ":Entity"); if (editEntity) v.id += 100; }
    void Asset(const char* n, AssetLink& v) override { seen.push_back(std::string(n) + ":Asset"); if (editAsset) v.path += "!"; }
    bool editAsset{false};
    bool editEntity{false};
    bool editBool{false};
    bool editInt{false};
    bool editString{false};
};

} // namespace

static void testADescribedComponentSurvivesASceneRoundTrip() {
    registerBoss();

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Warden");
    registry.emplace<TransformComponent>(entity);
    auto& boss = registry.emplace<Boss>(entity);
    boss.hitPoints = 640;
    boss.rage = 0.875f;
    boss.enraged = true;
    boss.title = "Warden of the \"Deep\" \\ gate\n\t\x01";   // a quote, a backslash and control characters would break a hand-built string
    boss.patrol = glm::vec2(-3.5f, 8.25f);
    boss.lair = glm::vec3(10.0f, -2.5f, 0.125f);
    boss.tint = glm::vec4(0.5f, 0.25f, 0.75f, 1.0f);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"Game\"") != std::string::npos && text.find("\"Boss\"") != std::string::npos,
              "the component is written under the scene's Game member");

    entt::registry loaded;
    const auto result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);

    const Boss* back = nullptr;
    for (auto e : loaded.view<Boss>()) back = &loaded.get<Boss>(e);
    CHECK_MSG(back != nullptr, "and read back onto the entity");
    if (back == nullptr) { unregister(); return; }

    CHECK_EQ(back->hitPoints, 640);
    CHECK_NEAR(back->rage, 0.875f);
    CHECK(back->enraged);
    CHECK_MSG(back->title == boss.title, "a string with quotes survives: " + back->title);
    CHECK_NEAR(back->patrol.x, -3.5f);
    CHECK_NEAR(back->patrol.y, 8.25f);
    CHECK(back->lair == boss.lair);
    CHECK(back->tint == boss.tint);

    unregister();
}

static void testAFieldTheFileDoesNotMentionKeepsItsDefault() {
    // Adding a field to a component must not break a scene saved before it existed:
    // the reader starts from a default-constructed component, so an absent key reads
    // as what the type says - not as zero, and not as whatever the last load left.
    registerBoss();

    const std::string older = R"({
      "Version": 2, "Entities": [ { "Tag": "Old", "Game": { "Boss": { "hitPoints": 5 } } } ] })";
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, older).ok);

    const Boss* boss = nullptr;
    for (auto e : loaded.view<Boss>()) boss = &loaded.get<Boss>(e);
    CHECK_MSG(boss != nullptr, "the component loads from a file that names one of its fields");
    if (boss != nullptr) {
        CHECK_EQ(boss->hitPoints, 5);
        CHECK_NEAR(boss->rage, 0.25f);
        CHECK_MSG(boss->title == "the Unnamed", "an absent string is the default, not empty");
        CHECK(boss->lair == glm::vec3(0.0f, 1.0f, 0.0f));
        CHECK(!boss->enraged);
    }
    unregister();
}

static void testABadValueDegradesOneFieldAndNotTheComponent() {
    registerBoss();
    const std::string hand_edited = R"({
      "Version": 2, "Entities": [ { "Tag": "Edited", "Game": { "Boss": {
        "hitPoints": "lots", "rage": 0.5, "lair": [4], "patrol": "north", "enraged": 1 } } } ] })";
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, hand_edited).ok);

    const Boss* boss = nullptr;
    for (auto e : loaded.view<Boss>()) boss = &loaded.get<Boss>(e);
    CHECK(boss != nullptr);
    if (boss != nullptr) {
        CHECK_NEAR(boss->rage, 0.5f);
        CHECK_MSG(boss->hitPoints == 100, "a string where a number belongs leaves the default");
        CHECK_MSG(!boss->enraged, "and so does a number where a bool belongs");
        CHECK_NEAR(boss->lair.x, 4.0f);
        CHECK_MSG(boss->lair.y == 1.0f && boss->lair.z == 0.0f, "a short array changes only the entries it has");
        CHECK_MSG(boss->patrol == glm::vec2(1.0f, 2.0f), "an array field given a string keeps its default");
    }
    unregister();
}

static void testANonFiniteFloatIsWrittenAsANumber() {
    // The scene writer holds the finite-number guard for the whole write, so a
    // described component's floats go through it like every engine component's: a
    // NaN does not make the file unreadable.
    registerBoss();
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<Boss>(entity).rage = std::numeric_limits<float>::quiet_NaN();

    const std::string text = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    const auto nanResult = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(nanResult.ok, "the scene still loads: " + nanResult.message);

    // And the component is there, with the guard's substitute: not dropped, not NaN.
    const Boss* boss = nullptr;
    for (auto e : loaded.view<Boss>()) boss = &loaded.get<Boss>(e);
    CHECK_MSG(boss != nullptr, "the component was written");
    if (boss != nullptr) CHECK_MSG(boss->rage == 0.0f, "a NaN is written as 0, the scene writer's rule everywhere");
    unregister();
}

static void testTheInspectorIsOfferedEveryFieldInOrderAndEditsTheLiveComponent() {
    registerBoss();
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<Boss>(entity);

    const auto& all = ComponentFields::All();
    CHECK_EQ(all.size(), size_t{1});
    if (all.size() != 1) { unregister(); return; }
    const auto& boss = all[0];
    CHECK_MSG(boss.key == "Boss", "it is listed under its key");
    CHECK(boss.has(registry, entity));

    Recorder recorder;
    recorder.editBool = recorder.editInt = recorder.editString = true;
    boss.visit(registry, entity, recorder);

    const std::vector<std::string> expected = {"hitPoints:Int", "rage:Float", "enraged:Bool", "title:String",
                                               "patrol:Vec2", "lair:Vec3", "tint:Vec4"};
    CHECK_MSG(recorder.seen == expected, "every field, in the order declared, with its type");

    const Boss& live = registry.get<Boss>(entity);
    CHECK_MSG(live.hitPoints == 107 && live.enraged && live.title == "the Unnamed!",
              "a change made through the visitor is a change to the component itself");
    unregister();
}

static void testAddAndRemoveWorkThroughTheEntries() {
    registerBoss();
    entt::registry registry;
    const auto entity = registry.create();

    const auto& boss = ComponentFields::All()[0];
    CHECK(!boss.has(registry, entity));
    boss.add(registry, entity);
    CHECK_MSG(boss.has(registry, entity), "Add Component attaches a default one");
    CHECK_EQ(registry.get<Boss>(entity).hitPoints, 100);

    registry.get<Boss>(entity).hitPoints = 3;
    boss.add(registry, entity);
    CHECK_MSG(registry.get<Boss>(entity).hitPoints == 3, "adding to an entity that has one changes nothing");

    boss.remove(registry, entity);
    CHECK_MSG(!boss.has(registry, entity), "Remove Component takes it off");

    // And with none on the entity, visiting is a no-op rather than a null access.
    Recorder recorder;
    boss.visit(registry, entity, recorder);
    CHECK(recorder.seen.empty());
    unregister();
}

static void testAKeyTakenIsRefusedAndNothingIsHalfRegistered() {
    registerBoss();
    const bool again = RegisterDescribedComponent<Boss>("Boss", ComponentFields::Field("hitPoints", &Boss::hitPoints));
    CHECK_MSG(!again, "the same key twice is refused");
    CHECK_EQ(ComponentFields::All().size(), size_t{1});
    CHECK_EQ(ComponentCodec::RegisteredComponentCount(), size_t{1});

    // A key the codec already holds (registered by hand) refuses the described one,
    // and leaves the inspector's list as it was.
    ComponentFields::Clear();
    const bool taken = RegisterDescribedComponent<Boss>("Boss", ComponentFields::Field("hitPoints", &Boss::hitPoints));
    CHECK_MSG(!taken, "a key the codec holds is refused");
    CHECK_MSG(ComponentFields::All().empty(), "and nothing is added to the inspector's list");
    unregister();
}

static void testASnapshotKeepsEveryBitOfADescribedFloat() {
    // Undo and Play/Stop go through SerializeSnapshot's nine digits; a described
    // component must come back from it exactly, not rounded to the file's six.
    registerBoss();
    const float awkward = 1234.56775f;
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& boss = registry.emplace<Boss>(entity);
    boss.rage = awkward;
    boss.lair = glm::vec3(awkward, -awkward, 0.1f);

    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    const Boss* back = nullptr;
    for (auto e : restored.view<Boss>()) back = &restored.get<Boss>(e);
    CHECK(back != nullptr);
    if (back != nullptr) {
        CHECK_MSG(back->rage == awkward, "a float returns bit for bit");
        CHECK_MSG(back->lair == glm::vec3(awkward, -awkward, 0.1f), "and so does every component of a vector");
    }
    unregister();
}

static void testRegisteringAgainAfterTheCodecWasClearedWorks() {
    // ClearRegisteredComponents is the documented call for a game tearing down. It
    // used to leave this module's inspector list populated, so the next registration
    // was refused as a duplicate and returned false before it reached the codec:
    // nothing saved or loaded, and the inspector still offered the component.
    registerBoss();
    ComponentCodec::ClearRegisteredComponents();
    CHECK_EQ(ComponentCodec::RegisteredComponentCount(), size_t{0});

    const bool again = RegisterDescribedComponent<Boss>(
        "Boss", ComponentFields::Field("hitPoints", &Boss::hitPoints));
    CHECK_MSG(again, "registering again after the codec was cleared succeeds");
    CHECK_MSG(ComponentCodec::IsRegisteredComponent("Boss"), "the codec holds it again");
    CHECK_EQ(ComponentFields::All().size(), size_t{1});

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<Boss>(entity).hitPoints = 77;
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"hitPoints\": 77") != std::string::npos, "and a scene carries it: " + text);
    unregister();
}

static void testFieldNamesAreHeldToWhatTheyAre() {
    // A field name is a key in the file.
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();

    CHECK_MSG(!RegisterDescribedComponent<Boss>("Dup", ComponentFields::Field("x", &Boss::hitPoints),
                                                 ComponentFields::Field("x", &Boss::rage)),
              "two fields of one name are refused: the file would hold the key twice");
    CHECK_MSG(!RegisterDescribedComponent<Boss>("Empty", ComponentFields::Field("", &Boss::hitPoints)),
              "an empty name is refused");
    CHECK_MSG(ComponentFields::All().empty() && ComponentCodec::RegisteredComponentCount() == 0,
              "and a refusal registers nothing, in either place");

    // A name with a quote and a backslash is escaped, so the scene stays parseable;
    // and a name built at run time outlives the string it was built from.
    {
        const std::string temporary = std::string("odd\"na\\me");
        CHECK(RegisterDescribedComponent<Boss>("Odd", ComponentFields::Field(temporary.c_str(), &Boss::hitPoints)));
    }   // `temporary` is gone; the field must not still point into it
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<Boss>(entity).hitPoints = 41;
    const std::string text = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(loaded, text).ok, "a scene with an odd field name still parses");
    const Boss* back = nullptr;
    for (auto e : loaded.view<Boss>()) back = &loaded.get<Boss>(e);
    CHECK_MSG(back != nullptr && back->hitPoints == 41, "and the field reads back under it");
    unregister();
}

static void testAnEntityRefFieldRoundTripsAndTheVisitorSeesIt() {
    // A reference to another entity is the one thing a described component could not hold:
    // a handle means nothing in a file. EntityRef holds the stable id instead, which does,
    // and Resolve turns it back into a live entity (or into nothing, for an id nobody holds).
    unregister();
    CHECK_MSG(RegisterDescribedComponent<Turret>("Turret",
                                                 ComponentFields::Field("target", &Turret::target),
                                                 ComponentFields::Field("shots", &Turret::shots)),
              "a component with an EntityRef field registers");

    entt::registry registry;
    EntityIds::Attach(registry);
    const auto lamp = registry.create();
    registry.emplace<TagComponent>(lamp, "Lamp");
    registry.emplace<TransformComponent>(lamp);
    EntityIds::Assign(registry, lamp);
    const auto gun = registry.create();
    registry.emplace<TagComponent>(gun, "Gun");
    registry.emplace<TransformComponent>(gun);
    EntityIds::Assign(registry, gun);
    auto& turret = registry.emplace<Turret>(gun);
    turret.target.id = EntityIds::Of(registry, lamp);
    turret.shots = 3;
    CHECK_EQ(turret.target.id, EntityIds::Id{1});
    CHECK_MSG(turret.target.Resolve(registry) == lamp, "a live id resolves to its entity");

    // Written as a number, read back as the same id.
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(text.find("\"target\": 1") != std::string::npos, "the reference is written as the id");
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    entt::entity loadedGun = entt::null;
    entt::entity loadedLamp = entt::null;
    for (auto e : loaded.view<TagComponent>()) {
        if (loaded.get<TagComponent>(e).tag == "Gun") loadedGun = e;
        if (loaded.get<TagComponent>(e).tag == "Lamp") loadedLamp = e;
    }
    CHECK(loadedGun != entt::null && loaded.all_of<Turret>(loadedGun));
    if (loadedGun != entt::null && loaded.all_of<Turret>(loadedGun)) {
        const Turret& back = loaded.get<Turret>(loadedGun);
        CHECK_EQ(back.target.id, EntityIds::Id{1});
        CHECK_EQ(back.shots, 3);
        CHECK_MSG(back.target.Resolve(loaded) == loadedLamp,
                  "and in the loaded world it names the entity it named in the saved one");
    }

    // The visitor is offered it, in order, as its own kind of field, and an edit lands.
    Recorder recorder;
    recorder.editEntity = true;
    for (const auto& described : ComponentFields::All()) {
        if (described.key == "Turret") described.visit(registry, gun, recorder);
    }
    CHECK_MSG(recorder.seen.size() == 2 && recorder.seen[0] == "target:Entity" && recorder.seen[1] == "shots:Int",
              "the visitor saw an Entity field and then the int");
    CHECK_EQ(registry.get<Turret>(gun).target.id, EntityIds::Id{101});
    CHECK_MSG(registry.get<Turret>(gun).target.Resolve(registry) == entt::null,
              "an id nobody holds resolves to nothing");

    // A destroyed target reads as nothing too, not as whoever took its slot.
    registry.get<Turret>(gun).target.id = EntityIds::Of(registry, lamp);
    registry.destroy(lamp);
    const auto newcomer = registry.create();
    registry.emplace<TagComponent>(newcomer, "Newcomer");
    EntityIds::Assign(registry, newcomer);
    CHECK_MSG(registry.get<Turret>(gun).target.Resolve(registry) == entt::null,
              "after its target is destroyed the reference resolves to nothing, whatever reuses the slot");
    CHECK_MSG(EntityRef{}.Resolve(registry) == entt::null, "a default EntityRef refers to nothing");

    // A value that is not an id degrades the one field: none, and the rest of the component loads.
    for (const char* bad : {"-3", "1.5", "0", "9007199254740992", "\"x\""}) {
        std::string edited = text;
        const auto at = edited.find("\"target\": 1");
        CHECK(at != std::string::npos);
        edited.replace(at, std::string("\"target\": 1").size(), std::string("\"target\": ") + bad);
        entt::registry other;
        CHECK_MSG(SceneSerializer::DeserializeFromString(other, edited).ok,
                  std::string("a target of ") + bad + " does not stop the scene loading");
        // Exactly one Turret, asserted before the loop: a bad target that made the whole component
        // vanish would run the loop zero times and every check inside it would pass.
        CHECK_MSG(other.view<Turret>().size() == 1,
                  std::string("a target of ") + bad + " leaves the component itself in place");
        for (auto e : other.view<Turret>()) {
            CHECK_MSG(other.get<Turret>(e).target.id == EntityIds::kNone,
                      std::string("a target of ") + bad + " reads as no reference");
            CHECK_EQ(other.get<Turret>(e).shots, 3);
        }
    }
    unregister();
}

static void testAnAssetLinkFieldIsSavedByIdentityAndOfferedToTheInspector() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
    CHECK(RegisterDescribedComponent<Badge>("Badge", ComponentFields::Field("icon", &Badge::icon), ComponentFields::Field("rank", &Badge::rank)));

    // A folder of real files with identities, so that a moved one can be found again.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "supersonic_componentfields_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "assets", ec);
    const std::string picture = (root / "assets" / "badge.png").generic_string();
    std::ofstream(picture, std::ios::binary) << "not really a picture";
    AssetDatabase::Instance().Import((root / "assets").generic_string());
    const std::string guid = AssetDatabase::Instance().GuidForPath(picture);
    CHECK(!guid.empty());

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<Badge>(entity, Badge{AssetLink{"", picture}, 3});
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find(guid) != std::string::npos, "a reference written from a path alone is saved with its file's identity");

    auto loadBadge = [](const std::string& scene) {
        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, scene).ok);
        Badge out;
        bool found = false;
        for (auto e : loaded.view<Badge>()) {
            out = loaded.get<Badge>(e);
            found = true;
        }
        CHECK_MSG(found, "the component loads");
        return out;
    };
    const Badge back = loadBadge(text);
    CHECK(back.icon == (AssetLink{guid, picture}) && back.rank == 3);

    auto sceneWith = [](const std::string& icon) {
        return "{\"Version\": 2, \"Entities\": [ { \"Tag\": \"B\", \"Game\": { \"Badge\": { \"icon\": " + icon + " } } } ] }";
    };
    const std::string moved = (root / "assets" / "old_name.png").generic_string();
    CHECK_MSG(loadBadge(sceneWith("{\"guid\": \"" + guid + "\", \"path\": \"" + moved + "\"}")).icon.path == picture,
              "the identity wins over the path the file says");
    CHECK(loadBadge(sceneWith("\"assets/written/by/hand.png\"")).icon == (AssetLink{"", "assets/written/by/hand.png"}));
    CHECK_MSG(loadBadge(sceneWith("7")).icon.IsEmpty(), "a value that is not a reference leaves the default");

    const auto& described = ComponentFields::All().front();
    Recorder recorder;
    recorder.editAsset = true;
    registry.emplace_or_replace<Badge>(entity, Badge{AssetLink{"", "a"}, 0});
    described.visit(registry, entity, recorder);
    CHECK(recorder.seen == std::vector<std::string>({"icon:Asset", "rank:Int"}));
    CHECK_MSG(registry.get<Badge>(entity).icon.path == "a!", "and the visitor edits the live component");
    AssetDatabase::Instance().Clear();
    unregister();
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("componentfields");
    testASnapshotKeepsEveryBitOfADescribedFloat();
    testRegisteringAgainAfterTheCodecWasClearedWorks();
    testFieldNamesAreHeldToWhatTheyAre();
    testADescribedComponentSurvivesASceneRoundTrip();
    testAFieldTheFileDoesNotMentionKeepsItsDefault();
    testABadValueDegradesOneFieldAndNotTheComponent();
    testANonFiniteFloatIsWrittenAsANumber();
    testTheInspectorIsOfferedEveryFieldInOrderAndEditsTheLiveComponent();
    testAddAndRemoveWorkThroughTheEntries();
    testAKeyTakenIsRefusedAndNothingIsHalfRegistered();
    testAnEntityRefFieldRoundTripsAndTheVisitorSeesIt();
    testAnAssetLinkFieldIsSavedByIdentityAndOfferedToTheInspector();
}

TEST_MAIN("test_componentfields", 40)
