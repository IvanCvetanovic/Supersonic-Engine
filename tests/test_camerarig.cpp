// The 2D camera rig's authoring (S16, step 5): the scene's words for it (core/CameraRigCodec.hpp), what the editor draws over the
// viewport for it (core/CameraRigOverlay.hpp, editor/CameraRigGizmo.hpp) and the inspector's two sections
// (editor/CameraRigInspector.hpp).
//
// What the follow does on a tick is tests/test_camera2d.cpp's. This suite holds the other way into a rig: a file. A scene may say
// anything, so most of it is hostile values, each of which must load as that field's default and never as a camera that divides
// by zero, and the one claim the editor's history rests on, that every authored field survives text to the bit while the runtime
// half is never written.

#include "TestHarness.hpp"

#include "core/CameraFollow.hpp"
#include "core/CameraRigCodec.hpp"
#include "core/CameraRigOverlay.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Json.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ViewportInfo.hpp"
#include "editor/CameraRigGizmo.hpp"
#include "editor/CameraRigInspector.hpp"

#include "imgui.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
using Model = CameraFollowComponent::Model;
using LookAheadSource = CameraFollowComponent::LookAhead;
using Fit = CameraFollowComponent::Fit;

namespace {

const float kNaN = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }
bool sameBits(const glm::vec2& a, const glm::vec2& b) { return sameBits(a.x, b.x) && sameBits(a.y, b.y); }

// Every authored field, bit for bit. (The runtime half has its own check.)
bool sameAuthored(const CameraFollowComponent& a, const CameraFollowComponent& b) {
    return a.target == b.target && sameBits(a.offset, b.offset) && a.model == b.model && sameBits(a.smoothTime, b.smoothTime) &&
           sameBits(a.deadZone, b.deadZone) && a.lookAheadSource == b.lookAheadSource &&
           sameBits(a.lookAheadDistance, b.lookAheadDistance) && sameBits(a.lookAheadTime, b.lookAheadTime) &&
           sameBits(a.lookAheadHalfLife, b.lookAheadHalfLife) && sameBits(a.zoomTarget, b.zoomTarget) &&
           sameBits(a.zoomSmoothTime, b.zoomSmoothTime) && sameBits(a.minOrthoHeight, b.minOrthoHeight) &&
           sameBits(a.maxOrthoHeight, b.maxOrthoHeight) && a.useBounds == b.useBounds && sameBits(a.boundsMin, b.boundsMin) &&
           sameBits(a.boundsMax, b.boundsMax) && sameBits(a.shakeMaxOffset, b.shakeMaxOffset) &&
           sameBits(a.traumaDecay, b.traumaDecay) && sameBits(a.shakeFrequency, b.shakeFrequency) && a.shakeSeed == b.shakeSeed &&
           a.shakeAffectsPicking == b.shakeAffectsPicking && a.fit == b.fit && sameBits(a.designSize, b.designSize) &&
           sameBits(a.pixelsPerUnit, b.pixelsPerUnit) && a.pixelSnap == b.pixelSnap;
}

bool runtimeIsClear(const CameraFollowComponent& c) {
    return !c.initialised && !c.zoomInitialised && !c.hasLastTarget && sameBits(c.position, glm::vec2(0.0f)) &&
           sameBits(c.velocity, glm::vec2(0.0f)) && sameBits(c.lookAheadValue, glm::vec2(0.0f)) &&
           sameBits(c.lastTarget, glm::vec2(0.0f)) && sameBits(c.zoom, 0.0f) && sameBits(c.zoomVelocity, 0.0f) &&
           sameBits(c.trauma, 0.0f);
}

// A rig with no field at its default, and with numbers a short decimal cannot name (0.1, one third), so that a writer that loses
// digits is a different float.
CameraFollowComponent authoredRig() {
    CameraFollowComponent c;
    c.target.id = 41;
    c.offset = glm::vec2(0.1f, -1.0f / 3.0f);
    c.model = Model::Lag;
    c.smoothTime = 0.7f;
    c.deadZone = glm::vec2(1.1f, 0.3f);
    c.lookAheadSource = LookAheadSource::Facing;
    c.lookAheadDistance = 3.3f;
    c.lookAheadTime = 0.9f;
    c.lookAheadHalfLife = 0.15f;
    c.zoomTarget = 7.7f;
    c.zoomSmoothTime = 0.45f;
    c.minOrthoHeight = 3.1f;
    c.maxOrthoHeight = 19.9f;
    c.useBounds = true;
    c.boundsMin = glm::vec2(-12.3f, -4.5f);
    c.boundsMax = glm::vec2(60.7f, 22.2f);
    c.shakeMaxOffset = 0.8f;
    c.traumaDecay = 2.2f;
    c.shakeFrequency = 17.5f;
    c.shakeSeed = 4000000007u;
    c.shakeAffectsPicking = true;
    c.fit = Fit::Integer;
    c.designSize = glm::vec2(480.0f, 270.0f);
    c.pixelsPerUnit = 32.0f;
    c.pixelSnap = true;
    return c;
}

// The text the codec writes for `entity`, at the precision a snapshot uses.
std::string writeRig(const entt::registry& registry, entt::entity entity, std::streamsize precision = 9) {
    std::ostringstream out;
    out.precision(precision);
    CameraRigCodec::Write(registry, entity, out, "  ");
    return out.str();
}

// The members as an object a reader can take, closed the way a caller closes the codec's last member.
void parseMembers(const std::string& members, Json::Value& root) {
    const std::string text = "{\n" + members + "  \"End\": 0\n}";
    std::string error;
    CHECK_MSG(Json::Parse(text, root, error), error + "\n" + text);
}

// A fresh entity that has read `members` (the text of an object member list).
struct Loaded {
    entt::registry registry;
    entt::entity entity{entt::null};
    explicit Loaded(const std::string& members) {
        entity = registry.create();
        Json::Value root;
        parseMembers(members, root);
        CameraRigCodec::Read(registry, entity, root);
    }
    const CameraFollowComponent* follow() const { return registry.try_get<CameraFollowComponent>(entity); }
    const ParallaxComponent* parallax() const { return registry.try_get<ParallaxComponent>(entity); }
};

bool contains(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

} // namespace

// ---- The codec ------------------------------------------------------------------------------------------------------------

static void testAnEntityWithNoRigWritesNothing() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    CHECK(writeRig(registry, entity).empty());
    registry.emplace<CameraComponent>(entity);
    registry.emplace<TransformComponent>(entity);
    CHECK_MSG(writeRig(registry, entity).empty(), "a camera that has no rig has no rig member: the text it always was");

    // And reading a node that mentions neither adds neither.
    Json::Value root;
    parseMembers("  \"Transform\": { \"Position\": [0, 0, 0] },\n", root);
    CameraRigCodec::Read(registry, entity, root);
    CHECK(registry.try_get<CameraFollowComponent>(entity) == nullptr);
    CHECK(registry.try_get<ParallaxComponent>(entity) == nullptr);
}

static void testEveryAuthoredFieldSurvivesTheTextToTheBit() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    const CameraFollowComponent written = authoredRig();
    registry.emplace<CameraFollowComponent>(entity) = written;

    const std::string text = writeRig(registry, entity);
    CHECK(contains(text, "\"CameraFollow\""));
    Loaded loaded(text);
    const CameraFollowComponent* read = loaded.follow();
    CHECK(read != nullptr);
    if (read == nullptr) return;
    CHECK_MSG(sameAuthored(*read, written), "every authored field comes back as the same bits\n" + text);
    CHECK(loaded.parallax() == nullptr);

    // Each field is in the text by its own name, not only by position: a reader and a writer that swapped two floats would round trip.
    for (const char* key : {"Target", "Offset", "Model", "SmoothTime", "DeadZone", "LookAhead", "LookAheadDistance", "LookAheadTime",
                            "LookAheadHalfLife", "ZoomTarget", "ZoomSmoothTime", "MinOrthoHeight", "MaxOrthoHeight", "UseBounds",
                            "BoundsMin", "BoundsMax", "ShakeMaxOffset", "TraumaDecay", "ShakeFrequency", "ShakeSeed",
                            "ShakeAffectsPicking", "Fit", "DesignSize", "PixelsPerUnit", "PixelSnap"}) {
        CHECK_MSG(contains(text, std::string("\"") + key + "\""), std::string("the key ") + key);
    }

    // Written again from what was read, it is the same text: the editor's history compares text, and a round trip that changed a
    // byte would make a step of its own.
    registry.get<CameraFollowComponent>(entity) = *read;
    CHECK_MSG(writeRig(registry, entity) == text, "write, read, write is a fixed point");
}

static void testTheRuntimeHalfIsNeverWritten() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& rig = registry.emplace<CameraFollowComponent>(entity);
    rig = authoredRig();
    const std::string before = writeRig(registry, entity);

    rig.initialised = true;
    rig.zoomInitialised = true;
    rig.hasLastTarget = true;
    rig.position = glm::vec2(11.0f, 12.0f);
    rig.velocity = glm::vec2(1.5f, 2.5f);
    rig.lookAheadValue = glm::vec2(0.5f, 0.0f);
    rig.lastTarget = glm::vec2(9.0f, 8.0f);
    rig.zoom = 6.0f;
    rig.zoomVelocity = 0.25f;
    rig.trauma = 0.75f;
    CHECK_MSG(writeRig(registry, entity) == before, "what a tick left behind is not in the file");

    Loaded loaded(writeRig(registry, entity));
    CHECK(loaded.follow() != nullptr);
    if (loaded.follow() != nullptr) CHECK_MSG(runtimeIsClear(*loaded.follow()), "a load starts the rig from nothing");
}

static void testTheEnumsAreWordsAndAnUnknownWordIsTheDefault() {
    for (Model model : {Model::Instant, Model::Lag, Model::Damped}) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<CameraFollowComponent>(entity).model = model;
        Loaded loaded(writeRig(registry, entity));
        CHECK(loaded.follow() != nullptr && loaded.follow()->model == model);
    }
    for (LookAheadSource source : {LookAheadSource::None, LookAheadSource::Velocity, LookAheadSource::Facing}) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<CameraFollowComponent>(entity).lookAheadSource = source;
        Loaded loaded(writeRig(registry, entity));
        CHECK(loaded.follow() != nullptr && loaded.follow()->lookAheadSource == source);
    }
    for (Fit fit : {Fit::None, Fit::Integer, Fit::Contain}) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<CameraFollowComponent>(entity).fit = fit;
        Loaded loaded(writeRig(registry, entity));
        CHECK(loaded.follow() != nullptr && loaded.follow()->fit == fit);
    }

    // The words a person reads in a scene.
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& rig = registry.emplace<CameraFollowComponent>(entity);
    rig.model = Model::Instant;
    rig.lookAheadSource = LookAheadSource::Velocity;
    rig.fit = Fit::Contain;
    const std::string text = writeRig(registry, entity);
    CHECK(contains(text, "\"Model\": \"instant\""));
    CHECK(contains(text, "\"LookAhead\": \"velocity\""));
    CHECK(contains(text, "\"Fit\": \"contain\""));

    // A word this build does not know, and a number where a word goes, are the default of that enum (the behaviour before the key).
    Loaded odd("  \"CameraFollow\": { \"Model\": \"bouncy\", \"LookAhead\": 1, \"Fit\": \"\" },\n");
    CHECK(odd.follow() != nullptr);
    if (odd.follow() != nullptr) {
        CHECK(odd.follow()->model == Model::Damped);
        CHECK(odd.follow()->lookAheadSource == LookAheadSource::None);
        CHECK(odd.follow()->fit == Fit::None);
    }

    // A hand-written minimal block is a rig with everything else at its default.
    Loaded minimal("  \"CameraFollow\": { \"Model\": \"lag\" },\n");
    CHECK(minimal.follow() != nullptr);
    if (minimal.follow() != nullptr) {
        CameraFollowComponent expected;
        expected.model = Model::Lag;
        CHECK(sameAuthored(*minimal.follow(), expected));
    }
}

static void testAHostileFileLoadsEveryBadFieldAsItsDefault() {
    const CameraFollowComponent defaults;
    // 1e300 is a finite double and an infinite float: the cast in the JSON reader makes it one, and a camera must not get it.
    Loaded hostile(
        "  \"CameraFollow\": {\n"
        "    \"Target\": 1.5,\n"
        "    \"Offset\": [1e300, 2],\n"
        "    \"SmoothTime\": -1,\n"
        "    \"DeadZone\": [-3, 1e300],\n"
        "    \"LookAheadDistance\": -2,\n"
        "    \"LookAheadTime\": 1e300,\n"
        "    \"LookAheadHalfLife\": \"slow\",\n"
        "    \"ZoomTarget\": -5,\n"
        "    \"ZoomSmoothTime\": -0.5,\n"
        "    \"MinOrthoHeight\": -1,\n"
        "    \"MaxOrthoHeight\": 1e300,\n"
        "    \"UseBounds\": \"yes\",\n"
        "    \"BoundsMin\": [1e300, 0],\n"
        "    \"BoundsMax\": [1, 2, 3],\n"
        "    \"ShakeMaxOffset\": -4,\n"
        "    \"TraumaDecay\": -1,\n"
        "    \"ShakeFrequency\": 0,\n"
        "    \"DesignSize\": [0, 180],\n"
        "    \"PixelsPerUnit\": \"x\",\n"
        "    \"PixelSnap\": 1\n"
        "  },\n");
    const CameraFollowComponent* read = hostile.follow();
    CHECK(read != nullptr);
    if (read == nullptr) return;
    CHECK_MSG(read->target.id == EntityIds::kNone, "a target that is not a whole number is no target");
    CHECK_MSG(sameBits(read->offset, glm::vec2(defaults.offset.x, 2.0f)), "an axis that is not finite is that axis's default, the other stays");
    CHECK(sameBits(read->smoothTime, defaults.smoothTime));
    CHECK_MSG(sameBits(read->deadZone, glm::vec2(0.0f, 0.0f)), "a dead zone half extent below zero or not finite is none");
    CHECK(sameBits(read->lookAheadDistance, defaults.lookAheadDistance));
    CHECK(sameBits(read->lookAheadTime, defaults.lookAheadTime));
    CHECK(sameBits(read->lookAheadHalfLife, defaults.lookAheadHalfLife));
    CHECK(sameBits(read->zoomTarget, 0.0f));
    CHECK(sameBits(read->zoomSmoothTime, defaults.zoomSmoothTime));
    CHECK(sameBits(read->minOrthoHeight, 0.0f));
    CHECK(sameBits(read->maxOrthoHeight, 0.0f));
    CHECK(read->useBounds == defaults.useBounds);
    CHECK(sameBits(read->boundsMin, glm::vec2(defaults.boundsMin.x, 0.0f)));
    CHECK_MSG(sameBits(read->boundsMax, defaults.boundsMax), "a vector of three numbers is not a vector of two");
    CHECK(sameBits(read->shakeMaxOffset, defaults.shakeMaxOffset));
    CHECK(sameBits(read->traumaDecay, defaults.traumaDecay));
    CHECK_MSG(sameBits(read->shakeFrequency, defaults.shakeFrequency), "a frequency of zero would divide by it");
    CHECK_MSG(sameBits(read->designSize, glm::vec2(defaults.designSize.x, 180.0f)), "a design size of nothing on an axis is the default there");
    CHECK(sameBits(read->pixelsPerUnit, defaults.pixelsPerUnit));
    CHECK(read->pixelSnap == defaults.pixelSnap);
    CHECK(runtimeIsClear(*read));

    // A target that names an id is kept as the id (it need not resolve: the prefab or the scene may not have made it yet),
    // and the ids a file cannot spell are none.
    for (const char* spelling : {"0", "-3", "9007199254740992", "1e300", "\"7\"", "null", "true"}) {
        Loaded none(std::string("  \"CameraFollow\": { \"Target\": ") + spelling + " },\n");
        CHECK_MSG(none.follow() != nullptr && none.follow()->target.id == EntityIds::kNone, std::string("target ") + spelling);
    }
    Loaded some("  \"CameraFollow\": { \"Target\": 7 },\n");
    CHECK(some.follow() != nullptr && some.follow()->target.id == 7u);
    Loaded last("  \"CameraFollow\": { \"Target\": 9007199254740991 },\n");
    CHECK(last.follow() != nullptr && last.follow()->target.id == 9007199254740991ull);

    // The member itself of the wrong shape is a rig of defaults, and one more load over it replaces it, never adds a second.
    Loaded wrongShape("  \"CameraFollow\": 5,\n");
    CHECK(wrongShape.follow() != nullptr);
    if (wrongShape.follow() != nullptr) CHECK(sameAuthored(*wrongShape.follow(), defaults));

    // A seed is any 32 bits, written as a number: -1 is every bit set, as a layer mask's is.
    Loaded seed("  \"CameraFollow\": { \"ShakeSeed\": -1 },\n");
    CHECK(seed.follow() != nullptr && seed.follow()->shakeSeed == 0xFFFFFFFFu);
}

static void testAComponentThatIsNotFiniteIsWrittenAsItsDefault() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& rig = registry.emplace<CameraFollowComponent>(entity);
    rig.smoothTime = kNaN;
    rig.boundsMin = glm::vec2(kInf, -kInf);
    rig.offset = glm::vec2(kNaN, 4.0f);
    rig.shakeFrequency = kInf;
    rig.designSize = glm::vec2(kNaN, kNaN);
    const std::string text = writeRig(registry, entity);
    CHECK_MSG(!contains(text, "nan") && !contains(text, "inf"), "a file that could not be read back is not written\n" + text);
    Loaded loaded(text);
    const CameraFollowComponent defaults;
    CHECK(loaded.follow() != nullptr);
    if (loaded.follow() == nullptr) return;
    CHECK(sameBits(loaded.follow()->smoothTime, defaults.smoothTime));
    CHECK(sameBits(loaded.follow()->boundsMin, defaults.boundsMin));
    CHECK(sameBits(loaded.follow()->offset, glm::vec2(0.0f, 4.0f)));
    CHECK(sameBits(loaded.follow()->shakeFrequency, defaults.shakeFrequency));
    CHECK(sameBits(loaded.follow()->designSize, defaults.designSize));
}

// WHAT IS WRITTEN IS WHAT THE READER WOULD MAKE OF IT (the review of S16). The reader takes a time or an extent below zero, and a frequency, a design size or a pixels-per-unit at
// or below zero, as the field's default; the writer wrote a zero (or a negative number) a live component can hold by code or by a script plugin (the inspector clamps them)
// as it stood, so a write and a read changed the field (0 became the default) and Stop, undo and a save did not give back what Play had. A value the reader refuses is
// written as the default, as a value that is not finite always was; a value it accepts (zero for a time) is written as it is.
static void testAValueTheReaderRefusesIsWrittenAsItsDefault() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& rig = registry.emplace<CameraFollowComponent>(entity);
    rig.shakeFrequency = 0.0f;                    // positive: a frequency of nothing
    rig.pixelsPerUnit = 0.0f;
    rig.designSize = glm::vec2(0.0f, -90.0f);     // positive on each axis
    rig.smoothTime = -1.0f;                       // not negative
    rig.deadZone = glm::vec2(-2.0f, 3.0f);
    rig.lookAheadDistance = -1.0f;
    rig.lookAheadTime = -0.5f;
    rig.lookAheadHalfLife = -0.1f;
    rig.zoomTarget = -4.0f;
    rig.zoomSmoothTime = -1.0f;
    rig.minOrthoHeight = -3.0f;
    rig.maxOrthoHeight = -9.0f;
    rig.shakeMaxOffset = -1.0f;
    rig.traumaDecay = -2.0f;
    const std::string text = writeRig(registry, entity);
    // The text itself names the defaults (the reader's answer is the same whatever the writer wrote, so only the text can show the writer).
    CHECK_MSG(contains(text, "\"ShakeFrequency\": 12,") && contains(text, "\"PixelsPerUnit\": 16,") && contains(text, "\"DesignSize\": [320, 180],"), "a value the reader refuses is written as the default\n" + text);
    CHECK_MSG(contains(text, "\"SmoothTime\": 0.25,") && contains(text, "\"DeadZone\": [0, 3],") && contains(text, "\"MaxOrthoHeight\": 0,"), "and so is a time or an extent below zero\n" + text);
    Loaded loaded(text);
    const CameraFollowComponent d;
    CHECK(loaded.follow() != nullptr);
    if (loaded.follow() == nullptr) return;
    const CameraFollowComponent& r = *loaded.follow();
    CHECK(sameBits(r.shakeFrequency, d.shakeFrequency));
    CHECK(sameBits(r.pixelsPerUnit, d.pixelsPerUnit));
    CHECK(sameBits(r.designSize, glm::vec2(d.designSize.x, d.designSize.y)));
    CHECK(sameBits(r.smoothTime, d.smoothTime));
    CHECK(sameBits(r.deadZone, glm::vec2(d.deadZone.x, 3.0f)));   // an axis on its own
    CHECK(sameBits(r.lookAheadDistance, d.lookAheadDistance) && sameBits(r.lookAheadTime, d.lookAheadTime) && sameBits(r.lookAheadHalfLife, d.lookAheadHalfLife));
    CHECK(sameBits(r.zoomTarget, d.zoomTarget) && sameBits(r.zoomSmoothTime, d.zoomSmoothTime));
    CHECK(sameBits(r.minOrthoHeight, d.minOrthoHeight) && sameBits(r.maxOrthoHeight, d.maxOrthoHeight));
    CHECK(sameBits(r.shakeMaxOffset, d.shakeMaxOffset) && sameBits(r.traumaDecay, d.traumaDecay));
    // The file says what the reader makes of it, so a second write of what was read is the same text.
    registry.emplace_or_replace<CameraFollowComponent>(entity, r);
    CHECK_MSG(writeRig(registry, entity) == text, "write, read, write is a fixed point\n" + text);

    // A value the reader accepts is written as it stands: zero is a time of nothing, an extent of nothing and a zoom that lets go.
    entt::registry second;
    const entt::entity zeros = second.create();
    auto& z = second.emplace<CameraFollowComponent>(zeros);
    z.smoothTime = 0.0f;
    z.deadZone = glm::vec2(0.0f, 0.5f);
    z.lookAheadDistance = 0.0f;
    z.zoomTarget = 0.0f;
    z.zoomSmoothTime = 0.0f;
    z.shakeMaxOffset = 0.0f;
    z.traumaDecay = 0.0f;
    z.shakeFrequency = 0.001f;
    z.designSize = glm::vec2(1.0f, 1.0f);
    Loaded zeroed(writeRig(second, zeros));
    CHECK(zeroed.follow() != nullptr && sameAuthored(*zeroed.follow(), z));

    // The same for the layer: its factor and anchor are any finite number, and a number that is not is the default (as before).
    entt::registry third;
    const entt::entity layer = third.create();
    auto& parallax = third.emplace<ParallaxComponent>(layer);
    parallax.factor = glm::vec2(0.0f, -2.0f);
    parallax.anchor = glm::vec2(0.0f, 0.0f);
    Loaded layerLoaded(writeRig(third, layer));
    CHECK(layerLoaded.parallax() != nullptr && sameBits(layerLoaded.parallax()->factor, parallax.factor));

    // An infinity above zero passes a bare comparison (inf >= 0, inf > 0) and a stream names it "inf", which no reader takes: the finiteness test is part of each rule, held for
    // each of the two rules on its own (the statement sweep of the review pass: removing it from either survived every case above).
    entt::registry fourth;
    const entt::entity infinite = fourth.create();
    auto& unbounded = fourth.emplace<CameraFollowComponent>(infinite);
    unbounded.smoothTime = kInf;                       // not negative
    unbounded.deadZone = glm::vec2(kInf, 1.0f);
    unbounded.shakeFrequency = kInf;                   // positive
    unbounded.pixelsPerUnit = kInf;
    unbounded.designSize = glm::vec2(kInf, 90.0f);
    const std::string infiniteText = writeRig(fourth, infinite);
    CHECK_MSG(!contains(infiniteText, "inf") && !contains(infiniteText, "nan"), "an infinity is never written\n" + infiniteText);
    CHECK_MSG(contains(infiniteText, "\"SmoothTime\": 0.25,") && contains(infiniteText, "\"DeadZone\": [0, 1],"), "the not-negative rule writes the default for an infinity\n" + infiniteText);
    CHECK_MSG(contains(infiniteText, "\"ShakeFrequency\": 12,") && contains(infiniteText, "\"PixelsPerUnit\": 16,") && contains(infiniteText, "\"DesignSize\": [320, 90],"),
              "and so does the positive rule\n" + infiniteText);
    Loaded infiniteLoaded(infiniteText);
    CHECK(infiniteLoaded.follow() != nullptr);
}

static void testParallaxRoundTripsAndReadsHostileValuesAsItsDefaults() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& layer = registry.emplace<ParallaxComponent>(entity);
    layer.factor = glm::vec2(0.1f, 1.5f);   // a foreground layer moves MORE than the camera: above 1 is allowed
    layer.anchor = glm::vec2(-3.3f, 7.7f);
    const std::string text = writeRig(registry, entity);
    CHECK(contains(text, "\"Parallax\""));
    CHECK(!contains(text, "\"CameraFollow\""));
    Loaded loaded(text);
    CHECK(loaded.parallax() != nullptr);
    if (loaded.parallax() != nullptr) {
        CHECK(sameBits(loaded.parallax()->factor, layer.factor));
        CHECK(sameBits(loaded.parallax()->anchor, layer.anchor));
    }
    CHECK(loaded.follow() == nullptr);

    const ParallaxComponent defaults;
    Loaded hostile("  \"Parallax\": { \"Factor\": [1e300, -0.25], \"Anchor\": [\"a\", 1e300] },\n");
    CHECK(hostile.parallax() != nullptr);
    if (hostile.parallax() != nullptr) {
        CHECK_MSG(sameBits(hostile.parallax()->factor, glm::vec2(defaults.factor.x, -0.25f)), "a factor below zero is a layer that moves against the camera");
        CHECK(sameBits(hostile.parallax()->anchor, defaults.anchor));
    }

    // Both on one entity, as a camera that is also a layer (a skybox that follows) would have.
    registry.emplace<CameraFollowComponent>(entity) = authoredRig();
    Loaded both(writeRig(registry, entity));
    CHECK(both.follow() != nullptr && both.parallax() != nullptr);

    // A load over an entity that has the component replaces it.
    Json::Value root;
    parseMembers("  \"Parallax\": { \"Factor\": [0.25, 0.75] },\n", root);
    CameraRigCodec::Read(registry, entity, root);
    CHECK(sameBits(registry.get<ParallaxComponent>(entity).factor, glm::vec2(0.25f, 0.75f)));
    CHECK_MSG(sameBits(registry.get<ParallaxComponent>(entity).anchor, defaults.anchor), "an anchor the node does not name is the default, not the old one");
}

static void testTheComponentCodecCarriesTheRigAndAPlainEntityIsUnchanged() {
    entt::registry registry;
    const entt::entity camera = registry.create();
    registry.emplace<TransformComponent>(camera).position = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<CameraComponent>(camera);
    registry.emplace<CameraFollowComponent>(camera) = authoredRig();
    registry.emplace<ParallaxComponent>(camera).factor = glm::vec2(0.3f, 0.6f);

    std::ostringstream out;
    out.precision(9);
    ComponentCodec::Write(registry, camera, out, "    ");
    const std::string text = out.str();
    CHECK(contains(text, "\"CameraFollow\""));
    CHECK(contains(text, "\"Parallax\""));

    // The writer's last member keeps its no-trailing-comma contract: the whole of it parses once closed.
    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse("{\n" + text + "}", root, error), error + "\n" + text);

    entt::registry other;
    const entt::entity copy = other.create();
    ComponentCodec::Read(other, copy, root);
    CHECK(other.try_get<CameraFollowComponent>(copy) != nullptr);
    if (other.try_get<CameraFollowComponent>(copy) != nullptr) CHECK(sameAuthored(other.get<CameraFollowComponent>(copy), authoredRig()));
    CHECK(other.try_get<ParallaxComponent>(copy) != nullptr);

    // An entity with no rig writes neither key through the codec either.
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    registry.emplace<CameraComponent>(plain);
    std::ostringstream plainOut;
    ComponentCodec::Write(registry, plain, plainOut, "    ");
    CHECK(!contains(plainOut.str(), "CameraFollow"));
    CHECK(!contains(plainOut.str(), "Parallax"));
}

static void testASceneKeepsTheTargetAndTheRigStartsFromNothing() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity target = registry.create();
    registry.emplace<TransformComponent>(target).position = glm::vec3(5.0f, 3.0f, 0.0f);
    EntityIds::Assign(registry, target);
    const entt::entity camera = registry.create();
    registry.emplace<TransformComponent>(camera);
    registry.emplace<CameraComponent>(camera);
    auto& rig = registry.emplace<CameraFollowComponent>(camera) = authoredRig();
    rig.target.id = EntityIds::Of(registry, target);
    EntityIds::Assign(registry, camera);
    rig.initialised = true;
    rig.position = glm::vec2(9.0f, 9.0f);
    rig.trauma = 1.0f;
    const CameraFollowComponent written = rig;

    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, snapshot);
    CHECK_MSG(result.ok, result.message);

    int rigs = 0;
    for (const entt::entity entity : loaded.view<CameraFollowComponent>()) {
        ++rigs;
        const auto& read = loaded.get<CameraFollowComponent>(entity);
        CHECK(sameAuthored(read, written));
        CHECK(runtimeIsClear(read));
        const entt::entity resolved = read.target.Resolve(loaded);
        CHECK_MSG(resolved != entt::null, "the target's id names the same entity after a save and a load");
        if (resolved != entt::null) {
            CHECK(loaded.get<TransformComponent>(resolved).position == glm::vec3(5.0f, 3.0f, 0.0f));
        }
    }
    CHECK_EQ(rigs, 1);
    CHECK(SceneSerializer::SerializeSnapshot(loaded) == snapshot);   // the whole scene is a fixed point of save and load
}

// ---- The overlay's rectangles -------------------------------------------------------------------------------------------------

static void testTheDeadZoneIsABoxAboutTheCamera() {
    const CameraRigOverlay::Rect box = CameraRigOverlay::DeadZoneRect(glm::vec2(3.0f, 4.0f), glm::vec2(2.0f, 1.0f));
    CHECK(box.min == glm::vec2(1.0f, 3.0f));
    CHECK(box.max == glm::vec2(5.0f, 5.0f));
    // Below zero or not finite is no extent on that axis, so the box is a line or a point at the camera.
    const CameraRigOverlay::Rect odd = CameraRigOverlay::DeadZoneRect(glm::vec2(3.0f, 4.0f), glm::vec2(-1.0f, kNaN));
    CHECK(odd.min == glm::vec2(3.0f, 4.0f));
    CHECK(odd.max == glm::vec2(3.0f, 4.0f));
    const CameraRigOverlay::Rect inf = CameraRigOverlay::DeadZoneRect(glm::vec2(0.0f), glm::vec2(kInf, 2.0f));
    CHECK(inf.min == glm::vec2(0.0f, -2.0f));
    CHECK(inf.max == glm::vec2(0.0f, 2.0f));
}

// The box is about the camera LESS its look-ahead (the review of S16). By hand: a camera at (0.5, 1) that looks (2, -3) ahead keeps its dead zone about (-1.5, 4); a look-ahead
// that is not a number is none on that axis. And against the system itself: a target standing still, faced +x, under a look-ahead of 3 and a dead zone of 2, ends with the camera
// 3 - 2 = 1 ahead of it, and the box the overlay draws has the target on its right edge.
static void testTheDeadZoneCentreIsTheCameraLessItsLookAhead() {
    CHECK(CameraRigOverlay::DeadZoneCentre(glm::vec2(0.5f, 1.0f), glm::vec2(2.0f, -3.0f)) == glm::vec2(-1.5f, 4.0f));
    CHECK(CameraRigOverlay::DeadZoneCentre(glm::vec2(0.5f, 1.0f), glm::vec2(0.0f)) == glm::vec2(0.5f, 1.0f));
    CHECK(CameraRigOverlay::DeadZoneCentre(glm::vec2(0.5f, 1.0f), glm::vec2(kNaN, kInf)) == glm::vec2(0.5f, 1.0f));

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity target = registry.create();
    registry.emplace<TransformComponent>(target);   // at the origin, scale 1: facing +x
    EntityIds::Assign(registry, target);
    const entt::entity camera = registry.create();
    auto& view = registry.emplace<CameraComponent>(camera);
    view.projection = CameraComponent::Projection::Orthographic;
    view.orthoHeight = 10.0f;
    auto& rig = registry.emplace<CameraFollowComponent>(camera);
    rig.target.id = EntityIds::Of(registry, target);
    rig.model = Model::Instant;
    rig.deadZone = glm::vec2(2.0f, 2.0f);
    rig.lookAheadSource = LookAheadSource::Facing;
    rig.lookAheadDistance = 3.0f;
    rig.lookAheadHalfLife = 0.1f;
    for (int tick = 0; tick < 150; ++tick) CameraFollowSystem::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(std::fabs(view.position.x - 1.0f) < 1e-3f && std::fabs(rig.lookAheadValue.x - 3.0f) < 1e-3f, "the premise: the camera settles 1 ahead of the target, looking 3 ahead");
    const CameraRigOverlay::Rect box = CameraRigOverlay::DeadZoneRect(CameraRigOverlay::DeadZoneCentre(glm::vec2(view.position.x, view.position.y), rig.lookAheadValue), rig.deadZone);
    CHECK_MSG(std::fabs(box.max.x - 0.0f) < 1e-3f && std::fabs(box.min.x + 4.0f) < 1e-3f, "the box is -4 to 0: the target stands on its right edge");
    const CameraRigOverlay::Rect aboutThePosition = CameraRigOverlay::DeadZoneRect(glm::vec2(view.position.x, view.position.y), rig.deadZone);
    CHECK_MSG(aboutThePosition.max.x > 2.5f, "(control) a box about the position itself would reach 3, past the target by the look-ahead less the box");
}

static void testTheBoundsAreNormalisedAndARefusedOneLeavesTheRectAlone() {
    CameraRigOverlay::Rect rect{glm::vec2(7.0f), glm::vec2(8.0f)};
    CHECK(CameraRigOverlay::BoundsRect(glm::vec2(10.0f, 5.0f), glm::vec2(-2.0f, 7.0f), rect));
    CHECK(rect.min == glm::vec2(-2.0f, 5.0f));
    CHECK(rect.max == glm::vec2(10.0f, 7.0f));
    CHECK(CameraRigOverlay::BoundsRect(glm::vec2(-2.0f, 5.0f), glm::vec2(10.0f, 7.0f), rect));
    CHECK(rect.min == glm::vec2(-2.0f, 5.0f));
    CHECK(rect.max == glm::vec2(10.0f, 7.0f));

    rect = CameraRigOverlay::Rect{glm::vec2(7.0f), glm::vec2(8.0f)};
    CHECK(!CameraRigOverlay::BoundsRect(glm::vec2(kNaN, 0.0f), glm::vec2(1.0f), rect));
    CHECK(!CameraRigOverlay::BoundsRect(glm::vec2(0.0f), glm::vec2(1.0f, kInf), rect));
    CHECK(!CameraRigOverlay::BoundsRect(glm::vec2(0.0f, -kInf), glm::vec2(1.0f), rect));
    CHECK(!CameraRigOverlay::BoundsRect(glm::vec2(0.0f), glm::vec2(kNaN), rect));
    CHECK(rect.min == glm::vec2(7.0f) && rect.max == glm::vec2(8.0f));
}

static void testTheViewRectIsWhatTheRigReadsAsTheViewsExtent() {
    // 10 high at 2:1 is 20 wide: half extents (10, 5), the numbers CameraFollow::ViewHalfExtent gives the bounds clamp.
    const CameraRigOverlay::Rect view = CameraRigOverlay::ViewRect(glm::vec2(3.0f, -1.0f), 10.0f, 2.0f);
    CHECK(view.min == glm::vec2(-7.0f, -6.0f));
    CHECK(view.max == glm::vec2(13.0f, 4.0f));
    const glm::vec2 half = CameraFollow::ViewHalfExtent(10.0f, 2.0f);
    CHECK(view.max - view.min == half * 2.0f);

    // A height that cannot be measured is no view at all: a point at the camera.
    const std::vector<float> badHeights = {0.0f, -5.0f, kNaN, kInf, -kInf};
    for (const float height : badHeights) {
        const CameraRigOverlay::Rect none = CameraRigOverlay::ViewRect(glm::vec2(3.0f, -1.0f), height, 2.0f);
        CHECK_MSG(none.min == glm::vec2(3.0f, -1.0f) && none.max == glm::vec2(3.0f, -1.0f), "a view whose height cannot be measured is a point at the camera");
    }
    // An aspect that cannot be measured leaves the height and no width: the rig's own half extent says the same.
    const std::vector<float> badAspects = {0.0f, -1.0f, kNaN, kInf};
    for (const float aspect : badAspects) {
        const CameraRigOverlay::Rect line = CameraRigOverlay::ViewRect(glm::vec2(3.0f, -1.0f), 10.0f, aspect);
        CHECK_MSG(line.min == glm::vec2(3.0f, -6.0f) && line.max == glm::vec2(3.0f, 4.0f), "a view whose aspect cannot be measured has no width");
    }
}

static void testContainsCountsTheEdgesAndNotAnythingPast() {
    const CameraRigOverlay::Rect outer{glm::vec2(0.0f), glm::vec2(10.0f, 6.0f)};
    CHECK(CameraRigOverlay::Contains(outer, outer));
    CHECK(CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(1.0f), glm::vec2(9.0f, 5.0f)}));
    CHECK(!CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(-0.01f, 1.0f), glm::vec2(9.0f, 5.0f)}));
    CHECK(!CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(1.0f), glm::vec2(10.01f, 5.0f)}));
    CHECK(!CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(1.0f, -0.01f), glm::vec2(9.0f, 5.0f)}));
    CHECK(!CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(1.0f), glm::vec2(9.0f, 6.01f)}));
    // A rect with a number that is not finite is inside nothing.
    CHECK(!CameraRigOverlay::Contains(outer, CameraRigOverlay::Rect{glm::vec2(kNaN, 1.0f), glm::vec2(9.0f, 5.0f)}));
}

// ---- The editor's two layers, through a headless ImGui ----------------------------------------------------------------------------

namespace {

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

const ImVec2 kViewPos(100.0f, 50.0f);
const ImVec2 kViewSize(800.0f, 450.0f);

// The editor's camera over a 2D scene: orthographic, looking down the Z axis at the plane, as wide as the viewport.
CameraComponent editorCamera() {
    CameraComponent camera;
    camera.projection = CameraComponent::Projection::Orthographic;
    camera.orthoHeight = 20.0f;
    camera.aspect = kViewSize.x / kViewSize.y;
    camera.position = glm::vec3(0.0f, 0.0f, 20.0f);
    return camera;
}

struct DrawnLines {
    size_t vertices{0};
    bool allInside{true};
    bool allFinite{true};
    std::vector<ImVec2> points;   // every vertex, in the order they were drawn
};

// One frame in which `draw` runs inside a window that covers the viewport, and what it put in the window's draw list.
template <class F>
DrawnLines frame(F&& draw) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(kViewPos);
    ImGui::SetNextWindowSize(kViewSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground);
    const int clipsBefore = ImGui::GetWindowDrawList()->_ClipRectStack.Size;
    const int verticesBefore = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    draw();
    CHECK_MSG(ImGui::GetWindowDrawList()->_ClipRectStack.Size == clipsBefore, "the draw leaves the clip rectangles as it found them");
    DrawnLines result;
    const ImDrawList* list = ImGui::GetWindowDrawList();
    result.vertices = static_cast<size_t>(list->VtxBuffer.Size - verticesBefore);
    for (int i = verticesBefore; i < list->VtxBuffer.Size; ++i) {
        const ImVec2 p = list->VtxBuffer[i].pos;
        result.points.push_back(p);
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) result.allFinite = false;
        // Lines have a thickness and a half pixel of antialiasing fringe: a pixel of slack.
        if (p.x < kViewPos.x - 1.5f || p.y < kViewPos.y - 1.5f || p.x > kViewPos.x + kViewSize.x + 1.5f || p.y > kViewPos.y + kViewSize.y + 1.5f) {
            result.allInside = false;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::Render();
    return result;
}

} // namespace

static void testTheGizmoDrawsOnlyForASelectedRigCamera() {
    HeadlessImGui imgui;
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity target = registry.create();
    registry.emplace<TransformComponent>(target).position = glm::vec3(4.0f, 2.0f, 0.0f);
    EntityIds::Assign(registry, target);
    const entt::entity camera = registry.create();
    registry.emplace<TransformComponent>(camera);
    auto& view = registry.emplace<CameraComponent>(camera);
    view.projection = CameraComponent::Projection::Orthographic;
    view.orthoHeight = 10.0f;
    auto& rig = registry.emplace<CameraFollowComponent>(camera);
    rig.target.id = EntityIds::Of(registry, target);
    rig.deadZone = glm::vec2(2.0f, 1.0f);
    rig.useBounds = true;
    rig.boundsMin = glm::vec2(-15.0f, -8.0f);
    rig.boundsMax = glm::vec2(15.0f, 8.0f);
    const CameraComponent editor = editorCamera();
    const CameraFollowComponent before = rig;

    const DrawnLines drawn = frame([&] { CameraRigGizmo::Draw(registry, camera, editor, kViewPos, kViewSize); });
    CHECK_MSG(drawn.vertices > 0, "a selected rig camera is drawn over the viewport");
    CHECK(drawn.allFinite);
    CHECK_MSG(drawn.allInside, "nothing is drawn outside the viewport rectangle");
    CHECK_MSG(std::memcmp(&before, &registry.get<CameraFollowComponent>(camera), sizeof(CameraFollowComponent)) == 0, "the overlay writes nothing");

    // More to draw with the bounds than without: the bounds are a rectangle of their own.
    rig.useBounds = false;
    const DrawnLines withoutBounds = frame([&] { CameraRigGizmo::Draw(registry, camera, editor, kViewPos, kViewSize); });
    CHECK_MSG(withoutBounds.vertices < drawn.vertices, "switching the bounds off takes their rectangle away");
    rig.useBounds = true;

    // Not selected: nothing. Something that is not a rig camera: nothing. Nothing selected: nothing.
    CHECK_EQ(frame([&] { CameraRigGizmo::Draw(registry, target, editor, kViewPos, kViewSize); }).vertices, size_t(0));
    CHECK_EQ(frame([&] { CameraRigGizmo::Draw(registry, entt::null, editor, kViewPos, kViewSize); }).vertices, size_t(0));
    registry.remove<CameraFollowComponent>(camera);
    CHECK_EQ(frame([&] { CameraRigGizmo::Draw(registry, camera, editor, kViewPos, kViewSize); }).vertices, size_t(0));
    registry.emplace<CameraFollowComponent>(camera) = before;

    // A rig whose numbers are hostile (the editor must stay up while a person types): finite vertices, or none.
    auto& hostile = registry.get<CameraFollowComponent>(camera);
    hostile.deadZone = glm::vec2(kNaN, kInf);
    hostile.boundsMin = glm::vec2(kNaN, 0.0f);
    registry.get<CameraComponent>(camera).orthoHeight = kNaN;
    const DrawnLines odd = frame([&] { CameraRigGizmo::Draw(registry, camera, editor, kViewPos, kViewSize); });
    CHECK(odd.allFinite);
    CHECK(odd.allInside);
}

// The dead zone is drawn about the camera WITHOUT its look-ahead, where the system keeps it (the review of S16: the overlay took the box about the camera's position with the
// look-ahead in it, so in Play with a look-ahead it sat that far off the box the system uses, and the target stood outside the rectangle meant to be its own rest edge).
// A camera at 0.5 whose look-ahead is 2 keeps its box about -1.5; one standing at -1.5 with no look-ahead keeps the same, so the two draw the same picture.
static void testTheDeadZoneIsDrawnWhereTheSystemKeepsIt() {
    HeadlessImGui imgui;
    const CameraComponent editor = editorCamera();
    const auto drawn = [&](const glm::vec2& position, const glm::vec2& lookAhead) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity camera = registry.create();
        auto& view = registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.orthoHeight = kNaN;   // no view rectangle: the dead zone is all there is to draw
        view.position = glm::vec3(position.x, position.y, 20.0f);
        auto& rig = registry.emplace<CameraFollowComponent>(camera);
        rig.deadZone = glm::vec2(1.5f, 0.75f);
        rig.lookAheadValue = lookAhead;
        return frame([&] { CameraRigGizmo::Draw(registry, camera, editor, kViewPos, kViewSize); });
    };
    const DrawnLines withLookAhead = drawn(glm::vec2(0.5f, 0.0f), glm::vec2(2.0f, 0.0f));
    const DrawnLines without = drawn(glm::vec2(-1.5f, 0.0f), glm::vec2(0.0f));
    CHECK_MSG(withLookAhead.vertices > 0 && withLookAhead.vertices == without.vertices, "the dead zone is drawn in both");
    bool same = withLookAhead.points.size() == without.points.size();
    for (size_t i = 0; same && i < withLookAhead.points.size(); ++i) same = withLookAhead.points[i].x == without.points[i].x && withLookAhead.points[i].y == without.points[i].y;
    CHECK_MSG(same, "a camera at 0.5 with 2 of look-ahead keeps its dead zone about -1.5, so it is drawn where a camera standing at -1.5 draws it");
    // The control: the same camera with no look-ahead keeps its box about 0.5 and so draws it somewhere else.
    const DrawnLines about = drawn(glm::vec2(0.5f, 0.0f), glm::vec2(0.0f));
    bool moved = about.points.size() != without.points.size();
    for (size_t i = 0; !moved && i < about.points.size(); ++i) moved = about.points[i].x != without.points[i].x || about.points[i].y != without.points[i].y;
    CHECK_MSG(moved, "(control) the box follows the camera's own position, so it is not the same picture from another one");
}

static void testTheInspectorsBodiesChangeNothingWhenNothingIsTouched() {
    HeadlessImGui imgui;
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity camera = registry.create();
    registry.emplace<CameraComponent>(camera);
    registry.emplace<CameraFollowComponent>(camera) = authoredRig();
    registry.emplace<ParallaxComponent>(camera).factor = glm::vec2(0.1f, 1.5f);
    const CameraFollowComponent followBefore = authoredRig();
    const ParallaxComponent parallaxBefore = registry.get<ParallaxComponent>(camera);

    bool followEdited = true;
    bool parallaxEdited = true;
    ImGui::NewFrame();
    ImGui::Begin("Inspector");
    followEdited = CameraRigInspector::DrawFollow(registry, camera);
    parallaxEdited = CameraRigInspector::DrawParallax(registry, camera);
    ImGui::End();
    ImGui::Render();
    CHECK_MSG(!followEdited, "a frame in which nothing is touched is not an edit");
    CHECK(!parallaxEdited);
    CHECK_MSG(sameAuthored(registry.get<CameraFollowComponent>(camera), followBefore), "and writes no bit of the component (no clamp, no normalising)");
    CHECK(sameBits(registry.get<ParallaxComponent>(camera).factor, parallaxBefore.factor));
    CHECK(sameBits(registry.get<ParallaxComponent>(camera).anchor, parallaxBefore.anchor));

    // An entity that lacks the component is not an edit and not a crash.
    const entt::entity plain = registry.create();
    ImGui::NewFrame();
    ImGui::Begin("Inspector");
    CHECK(!CameraRigInspector::DrawFollow(registry, plain));
    CHECK(!CameraRigInspector::DrawParallax(registry, plain));
    ImGui::End();
    ImGui::Render();
    CHECK(registry.try_get<CameraFollowComponent>(plain) == nullptr);
    CHECK(registry.try_get<ParallaxComponent>(plain) == nullptr);
}

static void testAddingARigGivesACameraOnlyWhereThereIsNone() {
    entt::registry registry;
    EntityIds::Attach(registry);

    // A bare entity: the rig and an orthographic camera, which is the primary one because there was none.
    const entt::entity bare = registry.create();
    CHECK(CameraRigInspector::AddFollow(registry, bare));
    const auto* bareRig = registry.try_get<CameraFollowComponent>(bare);
    const auto* given = registry.try_get<CameraComponent>(bare);
    CHECK(bareRig != nullptr);
    CHECK(given != nullptr);
    if (bareRig == nullptr || given == nullptr) return;
    CHECK(given->projection == CameraComponent::Projection::Orthographic);
    CHECK(given->isPrimary);
    CHECK_MSG(sameAuthored(*bareRig, CameraFollowComponent{}), "the rig starts at its defaults");
    CHECK_MSG(runtimeIsClear(*bareRig), "and not started");

    // A second one does not take the primary flag from the first.
    const entt::entity second = registry.create();
    CHECK(CameraRigInspector::AddFollow(registry, second));
    const auto* secondCamera = registry.try_get<CameraComponent>(second);
    CHECK(secondCamera != nullptr);
    if (secondCamera == nullptr) return;
    CHECK(secondCamera->projection == CameraComponent::Projection::Orthographic);
    CHECK(!secondCamera->isPrimary);
    CHECK(registry.get<CameraComponent>(bare).isPrimary);

    // An entity that has a camera keeps it as it is, a perspective one included.
    const entt::entity mine = registry.create();
    auto& perspective = registry.emplace<CameraComponent>(mine);
    perspective.projection = CameraComponent::Projection::Perspective;
    perspective.fov = 33.0f;
    perspective.isPrimary = false;
    const CameraComponent before = perspective;
    CHECK(CameraRigInspector::AddFollow(registry, mine));
    CHECK(std::memcmp(&before, &registry.get<CameraComponent>(mine), sizeof(CameraComponent)) == 0);
    auto* mineRig = registry.try_get<CameraFollowComponent>(mine);
    CHECK(mineRig != nullptr);
    if (mineRig == nullptr) return;

    // One that has a rig already, and one that is not an entity, change nothing.
    mineRig->smoothTime = 9.0f;
    CHECK(!CameraRigInspector::AddFollow(registry, mine));
    CHECK(registry.get<CameraFollowComponent>(mine).smoothTime == 9.0f);
    CHECK(!CameraRigInspector::AddFollow(registry, entt::null));
}

static void runTests() {
    testAnEntityWithNoRigWritesNothing();
    testEveryAuthoredFieldSurvivesTheTextToTheBit();
    testTheRuntimeHalfIsNeverWritten();
    testTheEnumsAreWordsAndAnUnknownWordIsTheDefault();
    testAHostileFileLoadsEveryBadFieldAsItsDefault();
    testAComponentThatIsNotFiniteIsWrittenAsItsDefault();
    testAValueTheReaderRefusesIsWrittenAsItsDefault();
    testParallaxRoundTripsAndReadsHostileValuesAsItsDefaults();
    testTheComponentCodecCarriesTheRigAndAPlainEntityIsUnchanged();
    testASceneKeepsTheTargetAndTheRigStartsFromNothing();
    testTheDeadZoneIsABoxAboutTheCamera();
    testTheDeadZoneCentreIsTheCameraLessItsLookAhead();
    testTheBoundsAreNormalisedAndARefusedOneLeavesTheRectAlone();
    testTheViewRectIsWhatTheRigReadsAsTheViewsExtent();
    testContainsCountsTheEdgesAndNotAnythingPast();
    testTheGizmoDrawsOnlyForASelectedRigCamera();
    testTheDeadZoneIsDrawnWhereTheSystemKeepsIt();
    testTheInspectorsBodiesChangeNothingWhenNothingIsTouched();
    testAddingARigGivesACameraOnlyWhereThereIsNone();
}

TEST_MAIN("test_camerarig", 268)
