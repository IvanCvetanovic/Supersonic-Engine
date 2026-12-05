// S1's cases of test_physics, kept in a file of their own and included by it once, after the helpers it shares (makeBox, makeStaticBox, stepFor, ...) and before runTests.
// They are test_physics's cases and count in its floor: a header and not a suite because the plan's suite counts (README, AGENTS, CONTRIBUTING, tools/check.sh docs) do not
// move, and a header of their own because the file they extend is the one every card of the wave edits.
//
// What they hold, in the order of the card's steps: where a pair is admitted by the broadphase and what it reports, what a contact carries, the list of pairs
// that are about to touch, per-pair exceptions. Each one says which line of the old behaviour it would have caught.

#pragma once

#include "core/ContactTracker.hpp"
#include "core/SimCounts.hpp"

namespace s1 {

constexpr float kStep = 1.0f / 60.0f;

// The first contact of a list between two entities, in either order, or null.
inline const PhysicsSystem::Contact* findContact(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity x, entt::entity y) {
    for (const auto& contact : contacts) {
        if ((contact.a == x && contact.b == y) || (contact.a == y && contact.b == x)) return &contact;
    }
    return nullptr;
}

// Every body that has a rigid body, as the bits of everything the solver writes: position, rotation, velocity, spin and the sleep flag. The bench's checksum, field by
// field, so a test can say WHICH body differs.
struct BodyBits {
    glm::vec3 position, rotation, velocity, angularVelocity;
    bool asleep;
    bool operator==(const BodyBits& other) const {
        return std::memcmp(this, &other, sizeof(glm::vec3) * 4) == 0 && asleep == other.asleep;
    }
};

inline std::vector<BodyBits> bodiesOf(entt::registry& registry) {
    std::vector<BodyBits> bits;
    for (auto [entity, transform, body] : registry.view<TransformComponent, RigidBodyComponent>().each()) {
        (void)entity;
        bits.push_back({transform.position, transform.rotation, body.velocity, body.angularVelocity, body.isSleeping});
    }
    return bits;
}

// A world that exercises the broadphase and the solver at once: boxes dropped in two stacks onto a floor, a static trigger zone they fall through, and a kinematic platform
// that slides across the zone (position and velocity written before every step, as a game that owns a mover does). `kinematicThroughZone` makes the platform cross the zone.
inline void buildPlayground(entt::registry& registry, bool withTrigger) {
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < 4; ++k) makeBox(registry, glm::vec3(static_cast<float>(i) * 1.3f, 0.6f + static_cast<float>(k) * 1.1f, 0.0f));
    }
    const auto platform = makeBox(registry, glm::vec3(-3.0f, 6.0f, 0.0f), 1.0f, glm::vec3(1.5f, 0.4f, 1.5f));
    registry.get<RigidBodyComponent>(platform).isKinematic = true;
    if (withTrigger) {
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(3.0f, 2.0f, 3.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto high = makeStaticBox(registry, glm::vec3(0.6f, 3.0f, 0.0f), glm::vec3(2.0f));
        registry.get<BoxColliderComponent>(high).isTrigger = true;
    }
}

inline void movePlatform(entt::registry& registry, int tick) {
    for (auto [entity, transform, body] : registry.view<TransformComponent, RigidBodyComponent>().each()) {
        (void)entity;
        if (!body.isKinematic) continue;
        const int phase = tick % 240;
        const bool forward = phase < 120;
        transform.position.x = -3.0f + static_cast<float>(forward ? phase : 240 - phase) * 0.05f;
        body.velocity = glm::vec3(forward ? 3.0f : -3.0f, 0.0f, 0.0f);
    }
}

// The exceptions a registry holds, or an empty list for one that has none: `get` of a context variable that is not there is undefined behaviour (a crash in Release with no
// FAIL line at all), and a test of a missing feature must fail by name instead.
inline const std::vector<uint64_t>& storedPairs(entt::registry& registry) {
    static const std::vector<uint64_t> none;
    const auto* found = registry.ctx().find<CollisionExceptions>();
    return found != nullptr ? found->pairs : none;
}

} // namespace s1

// ---- step 2: a contact says where it touched and how hard ----------------------------------------------------------------------------------------------------------

static void testAContactCarriesWhereItTouchedAndHowHard() {
    // A 2 kg box resting on a floor whose top face is at y = 1.5 (a floor at y = 0 would let a point that was never filled in, which is the origin, pass the check by
    // chance). Sleep is off, so the contact is a live one every step.
    entt::registry registry;
    const auto floor = makeStaticBox(registry, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const auto box = makeBox(registry, glm::vec3(0.0f, 2.0f, 0.0f), 2.0f);
    registry.get<RigidBodyComponent>(box).allowSleep = false;

    std::vector<PhysicsSystem::Contact> contacts;
    for (int i = 0; i < 90; ++i) PhysicsSystem::Update(registry, s1::kStep, &contacts);

    float impulseSum = 0.0f;
    float approachSum = 0.0f;
    int seen = 0;
    for (int i = 0; i < 10; ++i) {
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, box, floor);
        CHECK_MSG(contact != nullptr, "a settled box reports its contact every step");
        if (contact == nullptr) continue;
        ++seen;
        CHECK_MSG(std::fabs(contact->point.y - 1.5f) < 0.02f, "the point is on the floor's top face (y = 1.5): " + std::to_string(contact->point.y));
        CHECK_MSG(std::fabs(contact->point.x) < 0.6f && std::fabs(contact->point.z) < 0.6f, "and under the box, not somewhere else in the world");
        CHECK_MSG(!contact->isTrigger && contact->penetration >= 0.0f, "a solid, real contact");
        impulseSum += contact->impulse;
        approachSum += contact->approachSpeed;
    }
    CHECK_EQ(seen, 10);
    if (seen == 0) return;

    // What holds a box up for one step is mass x gravity x dt, the gravity this step added to it before the contact was solved.
    const float expected = 2.0f * 9.81f * s1::kStep;
    const float meanImpulse = impulseSum / static_cast<float>(seen);
    CHECK_MSG(std::fabs(meanImpulse - expected) < 0.05f * expected, "the mean impulse is m g dt within 5 percent: " + std::to_string(meanImpulse) + " against " + std::to_string(expected));

    // And it was closing at the speed that gravity gave it in the step, about g x dt (0.1635 m/s), which is what the contact says on every resting step and is NOT a
    // physical impact speed (the card says so; this documents it).
    const float meanApproach = approachSum / static_cast<float>(seen);
    CHECK_MSG(std::fabs(meanApproach - 9.81f * s1::kStep) < 0.02f, "a resting contact reads about g x dt: " + std::to_string(meanApproach));
}

static void testATriggerAndASleeperReportNoImpulse() {
    // A trigger is reported and never resolved: nothing is applied, so no impulse. A body that is ASLEEP on a floor is still reported (sleeping removes the response, not the
    // report: ARCHITECTURE 7j) and the solver skips its constraint, so the contact has no impulse either, and still has its point.
    {
        entt::registry registry;
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(4.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto body = makeBox(registry, glm::vec3(0.0f, 0.0f, 0.0f));
        registry.get<RigidBodyComponent>(body).useGravity = false;
        registry.get<RigidBodyComponent>(body).velocity = glm::vec3(1.0f, 0.0f, 0.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, body, zone);
        CHECK_MSG(contact != nullptr && contact->isTrigger, "the overlap is reported as a trigger");
        if (contact != nullptr) {
            CHECK_MSG(contact->impulse == 0.0f, "a trigger applies nothing, so it has no impulse");
            CHECK_MSG(contact->approachSpeed >= 0.0f, "a closing speed is never negative");
        }
    }
    {
        entt::registry registry;
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        const auto box = makeBox(registry, glm::vec3(0.0f, 2.0f, 0.0f), 2.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        for (int i = 0; i < 240 && !registry.get<RigidBodyComponent>(box).isSleeping; ++i) PhysicsSystem::Update(registry, s1::kStep, &contacts);
        CHECK_MSG(registry.get<RigidBodyComponent>(box).isSleeping, "the box settled and went to sleep");
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, box, floor);
        CHECK_MSG(contact != nullptr, "a sleeper still reports its contact");
        if (contact != nullptr) {
            CHECK_MSG(contact->impulse == 0.0f, "but nothing was applied to it, so its impulse is 0");
            CHECK_MSG(std::fabs(contact->point.y - 1.5f) < 0.02f, "and the point is still where it touches");
        }
    }
}


// ---- steps 1 and 3: the pairs the solver saw coming, and the trigger pairs nobody asked about ------------------------------------------------------------------------

static void testTheApproachingListHoldsThePairsAboutToTouchAndOnlyThose() {
    // A restitution-0 ball dropped on a restitution-0 floor. In the steps before it touches, the pair is SPECULATIVE (apart, and inside the step's reach): outContacts does not
    // have it (an overlap list is for overlaps, as it always was) and outApproaching does, with a negative penetration and the closing speed the solver is about to brake.
    entt::registry registry;
    const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    registry.emplace<PhysicsMaterialComponent>(floor).restitution = 0.0f;
    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 3.5f, 0.0f);
    auto& body = registry.emplace<RigidBodyComponent>(ball);
    body.mass = 1.0f;
    body.restitution = 0.0f;
    body.allowSleep = false;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;

    std::vector<PhysicsSystem::Contact> contacts;
    std::vector<PhysicsSystem::Contact> approaching;
    int approachingSteps = 0;
    float peakApproach = 0.0f;
    int firstOverlap = -1;
    for (int i = 0; i < 120 && firstOverlap < 0; ++i) {
        PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
        for (const auto& contact : approaching) {
            CHECK_MSG(contact.penetration < 0.0f, "an approaching record is a gap: its penetration is negative");
            CHECK_MSG(contact.approachSpeed >= 0.0f && !contact.isTrigger, "a solid pair, with a closing speed that is never negative");
            CHECK_MSG(s1::findContact(contacts, ball, floor) == nullptr, "a pair is on one list or the other in a step, never both");
        }
        if (s1::findContact(approaching, ball, floor) != nullptr) {
            ++approachingSteps;
            // The brake takes the speed down step by step (the pair is still speculative on the step after the big one, with a gap of nearly nothing), so the
            // pre-brake speed is the MAX over the records, which is what the tracker keeps.
            peakApproach = std::max(peakApproach, s1::findContact(approaching, ball, floor)->approachSpeed);
        }
        if (s1::findContact(contacts, ball, floor) != nullptr) firstOverlap = i;
    }
    CHECK_MSG(firstOverlap > 0, "the ball landed");
    CHECK_MSG(approachingSteps >= 1, "the pair was on the approaching list before it was an overlap");
    const float truth = std::sqrt(2.0f * 9.81f * 3.0f);
    CHECK_MSG(std::fabs(peakApproach - truth) < 0.05f * truth, "the largest record carries the speed before the brake: " + std::to_string(peakApproach) + " against " + std::to_string(truth));

    // The list is cleared by every call, whatever the call finds, and a call with no list for it is not an error.
    PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
    for (int i = 0; i < 20; ++i) PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
    CHECK_MSG(approaching.empty(), "a resting ball is not about to touch anything: the list is empty again");
    approaching.push_back(PhysicsSystem::Contact{});
    PhysicsSystem::Update(registry, 0.0f, &contacts, &approaching);
    CHECK_MSG(approaching.empty() && contacts.empty(), "a step of no time still clears both lists, as outContacts always was");
}

static void testATriggersApproachIsOnTheApproachingListToo() {
    // The record is pushed before a trigger leaves the pair loop, so a volume that something is about to enter has it, flagged, and the overlap list does not.
    entt::registry registry;
    const auto zone = makeStaticBox(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    registry.get<BoxColliderComponent>(zone).isTrigger = true;
    const auto mover = makeBox(registry, glm::vec3(-4.0f, 0.0f, 0.0f));
    auto& body = registry.get<RigidBodyComponent>(mover);
    body.useGravity = false;
    body.velocity = glm::vec3(30.0f, 0.0f, 0.0f);   // half a metre a step: it is inside the margin a step or two before it touches
    body.allowSleep = false;

    std::vector<PhysicsSystem::Contact> contacts;
    std::vector<PhysicsSystem::Contact> approaching;
    bool sawApproach = false;
    bool sawOverlap = false;
    for (int i = 0; i < 20 && !sawOverlap; ++i) {
        PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
        if (const auto* record = s1::findContact(approaching, mover, zone)) {
            sawApproach = true;
            CHECK_MSG(record->isTrigger, "the record says it is a trigger");
            CHECK_MSG(record->approachSpeed > 25.0f, "and how fast: " + std::to_string(record->approachSpeed));
            CHECK_MSG(s1::findContact(contacts, mover, zone) == nullptr, "and the overlap list does not have it yet");
        }
        sawOverlap = s1::findContact(contacts, mover, zone) != nullptr;
    }
    CHECK_MSG(sawApproach, "the trigger's approach was reported");
    CHECK_MSG(sawOverlap, "and then its overlap");
}

static void testAskingForTheApproachingListMovesNothing() {
    // The list is an output. A world stepped with both lists, with the overlap list alone and with neither is the same world to the bit after 240 steps (the playground has
    // a stack settling, a trigger zone and a kinematic platform that crosses it).
    std::vector<std::vector<s1::BodyBits>> results;
    for (int variant = 0; variant < 3; ++variant) {
        entt::registry registry;
        s1::buildPlayground(registry, true);
        std::vector<PhysicsSystem::Contact> contacts;
        std::vector<PhysicsSystem::Contact> approaching;
        for (int tick = 0; tick < 240; ++tick) {
            s1::movePlatform(registry, tick);
            PhysicsSystem::Update(registry, s1::kStep, variant >= 1 ? &contacts : nullptr, variant == 2 ? &approaching : nullptr);
        }
        results.push_back(s1::bodiesOf(registry));
    }
    CHECK_MSG(!results[0].empty(), "the playground has bodies");
    CHECK_MSG(results[0] == results[1], "an overlap list changes nothing the solver wrote");
    CHECK_MSG(results[0] == results[2], "and neither does an approaching list");
}

static void testATriggerPairNobodyAskedAboutIsSkippedAndCountsTheSame() {
    // The early skip: with no list and no SimCounts a trigger pair is not worked out at all. It must be unobservable: the bodies are the same to the bit, and where a
    // SimCounts IS in the context (so the step must count) the number of trigger overlaps it counts is the number of trigger contacts a list holds.
    std::vector<s1::BodyBits> withList;
    std::vector<s1::BodyBits> withoutList;
    size_t triggerContacts = 0;
    {
        entt::registry registry;
        s1::buildPlayground(registry, true);
        std::vector<PhysicsSystem::Contact> contacts;
        for (int tick = 0; tick < 240; ++tick) {
            s1::movePlatform(registry, tick);
            PhysicsSystem::Update(registry, s1::kStep, &contacts);
            for (const auto& contact : contacts) triggerContacts += contact.isTrigger ? 1u : 0u;
        }
        withList = s1::bodiesOf(registry);
    }
    {
        entt::registry registry;
        s1::buildPlayground(registry, true);
        for (int tick = 0; tick < 240; ++tick) {
            s1::movePlatform(registry, tick);
            PhysicsSystem::Update(registry, s1::kStep);
        }
        withoutList = s1::bodiesOf(registry);
    }
    CHECK_MSG(!withList.empty() && withList == withoutList, "skipping the trigger pairs nobody asked about writes nothing the solver would have written");
    CHECK_MSG(triggerContacts > 0, "the playground does have trigger overlaps (a dynamic box falls through the zone at y = 3)");

    // With a SimCounts and no list the pairs are NOT skipped, so the count is complete.
    entt::registry registry;
    s1::buildPlayground(registry, true);
    registry.ctx().emplace<SimCounts>();
    uint64_t counted = 0;
    for (int tick = 0; tick < 240; ++tick) {
        s1::movePlatform(registry, tick);
        registry.ctx().get<SimCounts>() = SimCounts{};
        PhysicsSystem::Update(registry, s1::kStep);
        counted += registry.ctx().get<SimCounts>().triggerOverlaps;
    }
    CHECK_EQ(counted, static_cast<uint64_t>(triggerContacts));
}


static void testApproachSpeedSurvivesTheBrakingStep() {
    // THE SWEEP THE CARD ASKED FOR, which decides whether the approach memory exists. A sphere dropped on a floor from twelve heights spaced across one step's travel
    // (around 3 m, so the phase of the landing against the step varies), stepped through PhysicsSystem::Update with both lists feeding a ContactTracker, as the tick does.
    //  * restitution 0 (the floor given a material of its own: a bare one would use the engine's default 0.3 and brake nothing): the solver stops the ball short of the
    //    floor in the step before it touches, so the plain Contact::approachSpeed of its first overlap is 2 to 17 percent of the real speed (measured below); the Enter the
    //    tracker reports must be within 5 percent of sqrt(2 g h) at EVERY height;
    //  * restitution 0.5 (a control): that pair is not braked, so the plain speed is already within 5 percent and the Enter agrees.
    // The first design's memory (one tick past the last record) failed this sweep at the heights where the stopped ball creeps in unseen for several ticks, which is why
    // ContactTracker::kApproachMemoryTicks is what it is.
    int plainBelowAQuarter = 0;
    int plainWithinFivePercent = 0;
    for (const float restitution : {0.0f, 0.5f}) {
        for (int k = 0; k < 12; ++k) {
            entt::registry registry;
            const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
            registry.emplace<PhysicsMaterialComponent>(floor).restitution = restitution;
            const float height = 3.0f + (static_cast<float>(k) / 12.0f) * (7.7f * s1::kStep);
            const auto ball = registry.create();
            registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 0.5f + height, 0.0f);
            auto& body = registry.emplace<RigidBodyComponent>(ball);
            body.mass = 1.0f;
            body.restitution = restitution;
            body.allowSleep = false;
            registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;

            ContactTracker tracker;
            std::vector<PhysicsSystem::Contact> contacts;
            std::vector<PhysicsSystem::Contact> approaching;
            float plain = -1.0f;
            float entered = -1.0f;
            for (int i = 0; i < 120 && entered < 0.0f; ++i) {
                PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
                tracker.Update(contacts, approaching);
                if (plain < 0.0f) {
                    if (const auto* contact = s1::findContact(contacts, ball, floor)) plain = contact->approachSpeed;
                }
                if (const auto* events = tracker.For(ball)) {
                    for (const auto& event : *events) {
                        if (event.phase == ContactTracker::Phase::Enter && event.other == floor) entered = event.approachSpeed;
                    }
                }
            }
            const float truth = std::sqrt(2.0f * 9.81f * height);
            const std::string at = " (restitution " + std::to_string(restitution) + ", height " + std::to_string(height) + ")";
            CHECK_MSG(entered > 0.0f, "the ball landed" + at);
            CHECK_MSG(std::fabs(entered - truth) < 0.05f * truth, "the Enter's approach speed is the real one within 5 percent: " + std::to_string(entered) + " against " + std::to_string(truth) + at);
            if (restitution == 0.0f && plain < 0.25f * truth) ++plainBelowAQuarter;
            if (restitution > 0.0f && std::fabs(plain - truth) < 0.05f * truth) ++plainWithinFivePercent;
        }
    }
    CHECK_MSG(plainBelowAQuarter >= 1, "for a restitution-0 pair the plain speed of the first overlap is below a quarter of the truth at some height (it is, at all of them): " + std::to_string(plainBelowAQuarter) + " of 12");
    CHECK_MSG(plainWithinFivePercent == 12, "for a pair with restitution the plain speed was already within 5 percent at every height: " + std::to_string(plainWithinFivePercent) + " of 12");
}


// ---- step 6: named layers and per-pair exceptions -------------------------------------------------------------------------------------------------------------------

static void testLayerNamesResolveToMasks() {
    PhysicsSettings settings;
    CHECK_MSG(settings.LayerMask("Player") == 0 && settings.LayerName(0).empty(), "a scene with no names has none: every lookup is the mask that matches nothing");
    settings.layerNames = {"Default", "Player", "", "Enemy", "Player"};
    CHECK_EQ(settings.LayerMask("Default"), 1u);
    CHECK_EQ(settings.LayerMask("Player"), 2u);
    CHECK_MSG(settings.LayerMask("Enemy") == 8u, "layer 3 is mask 8");
    CHECK_MSG(settings.LayerMask("player") == 0 && settings.LayerMask(" Player") == 0, "the comparison is exact: case and spaces count");
    CHECK_MSG(settings.LayerMask("") == 0, "an empty name is no layer, though layer 2 has one: it must not match the unnamed");
    CHECK_MSG(settings.LayerMask("Nobody") == 0, "an unknown name is 0");
    CHECK_MSG(settings.LayerName(1) == "Player" && settings.LayerName(2).empty() && settings.LayerName(3) == "Enemy", "and a layer is named by its bit");
    CHECK_MSG(settings.LayerName(-1).empty() && settings.LayerName(5).empty() && settings.LayerName(32).empty() && settings.LayerName(1000).empty(), "outside the names there are none");
    // Only the first 32 are layers: a longer vector's later names are not.
    settings.layerNames.assign(40, std::string());
    settings.layerNames[31] = "Last";
    settings.layerNames[35] = "Beyond";
    CHECK_MSG(settings.LayerMask("Last") == 0x80000000u, "layer 31 is the top bit");
    CHECK_MSG(settings.LayerMask("Beyond") == 0 && settings.LayerName(35).empty(), "and a name past 32 names nothing");
}

static void testIgnoreCollisionLetsTwoBodiesPassAndOnlyThose() {
    const auto overlapping = [](entt::registry& registry, bool third) {
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f);
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        std::vector<entt::entity> made;
        made.push_back(makeBox(registry, glm::vec3(0.0f, 0.0f, 0.0f)));
        made.push_back(makeBox(registry, glm::vec3(0.5f, 0.0f, 0.0f)));
        if (third) made.push_back(makeBox(registry, glm::vec3(0.25f, 0.0f, 0.9f)));
        for (const auto entity : made) registry.get<RigidBodyComponent>(entity).allowSleep = false;
        return made;
    };
    const auto spread = [](entt::registry& registry, entt::entity a, entt::entity b) {
        return std::fabs(registry.get<TransformComponent>(a).position.x - registry.get<TransformComponent>(b).position.x);
    };

    // The control: two overlapping boxes are pushed apart.
    {
        entt::registry registry;
        const auto made = overlapping(registry, false);
        for (int i = 0; i < 60; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(spread(registry, made[0], made[1]) > 0.95f, "overlapping boxes are pushed apart: " + std::to_string(spread(registry, made[0], made[1])));
    }
    // Ignored, in either argument order, they stay where they were put.
    for (int order = 0; order < 2; ++order) {
        entt::registry registry;
        const auto made = overlapping(registry, false);
        CHECK_MSG(!PhysicsSystem::IsCollisionIgnored(registry, made[0], made[1]), "nothing is ignored to begin with");
        CHECK(PhysicsSystem::IgnoreCollision(registry, order == 0 ? made[0] : made[1], order == 0 ? made[1] : made[0]));
        CHECK_MSG(PhysicsSystem::IsCollisionIgnored(registry, made[0], made[1]) && PhysicsSystem::IsCollisionIgnored(registry, made[1], made[0]), "and then it is, whichever way round you ask");
        std::vector<PhysicsSystem::Contact> contacts;
        for (int i = 0; i < 60; ++i) PhysicsSystem::Update(registry, s1::kStep, &contacts);
        CHECK_MSG(spread(registry, made[0], made[1]) == 0.5f, "two ignored bodies pass through each other (argument order " + std::to_string(order) + ")");
        CHECK_MSG(contacts.empty(), "and the pair is in no contact list");
        // ignore = false restores it.
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[1], false));
        CHECK_MSG(!PhysicsSystem::IsCollisionIgnored(registry, made[0], made[1]), "ignore = false lifts it");
        for (int i = 0; i < 60; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(spread(registry, made[0], made[1]) > 0.95f, "and they collide again");
    }
    // A third box still collides with both, and the exception is for ONE pair.
    {
        entt::registry registry;
        const auto made = overlapping(registry, true);
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[1]));
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        CHECK_MSG(s1::findContact(contacts, made[0], made[1]) == nullptr, "the ignored pair is not reported");
        CHECK_MSG(s1::findContact(contacts, made[2], made[0]) != nullptr && s1::findContact(contacts, made[2], made[1]) != nullptr, "and the third body still meets each of them");
        // Idempotent: ignoring twice is one exception, and lifting it twice is not an error.
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[1], made[0]));
        CHECK_MSG(s1::storedPairs(registry).size() == 1, "ignoring a pair twice is one exception");
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[1], false));
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[1], false));
        CHECK_MSG(s1::storedPairs(registry).empty(), "and lifting it empties the list");
    }
    // A trigger pair is dropped too: neither list has it, however fast the body comes.
    {
        entt::registry registry;
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f);
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto mover = makeBox(registry, glm::vec3(-4.0f, 0.0f, 0.0f));
        registry.get<RigidBodyComponent>(mover).velocity = glm::vec3(30.0f, 0.0f, 0.0f);
        registry.get<RigidBodyComponent>(mover).allowSleep = false;
        CHECK(PhysicsSystem::IgnoreCollision(registry, zone, mover));
        std::vector<PhysicsSystem::Contact> contacts;
        std::vector<PhysicsSystem::Contact> approaching;
        size_t reported = 0;
        for (int i = 0; i < 30; ++i) {
            PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
            reported += contacts.size() + approaching.size();
        }
        CHECK_MSG(registry.get<TransformComponent>(mover).position.x > 5.0f, "the mover went right through the volume");
        CHECK_MSG(reported == 0, "an ignored trigger pair is in neither list");
    }
    // Refusals: the same entity, and a handle that names nothing, change nothing.
    {
        entt::registry registry;
        const auto made = overlapping(registry, false);
        const auto gone = registry.create();
        registry.destroy(gone);
        CHECK_MSG(!PhysicsSystem::IgnoreCollision(registry, made[0], made[0]), "an entity cannot ignore itself");
        CHECK_MSG(!PhysicsSystem::IgnoreCollision(registry, made[0], gone) && !PhysicsSystem::IgnoreCollision(registry, gone, made[1]), "nor a destroyed one");
        CHECK_MSG(!PhysicsSystem::IgnoreCollision(registry, made[0], entt::null), "nor the null entity");
        CHECK_MSG(!PhysicsSystem::IsCollisionIgnored(registry, made[0], made[0]) && !PhysicsSystem::IsCollisionIgnored(registry, made[0], gone), "and none of them is reported as ignored");
        const auto* exceptions = registry.ctx().find<CollisionExceptions>();
        CHECK_MSG(exceptions == nullptr || exceptions->pairs.empty(), "a refused call changes nothing");
    }
    // A destroyed entity's exception is gone with it, and the entity that takes its slot is not the one that was ignored.
    {
        entt::registry registry;
        auto made = overlapping(registry, false);
        CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[1]));
        registry.destroy(made[1]);
        const auto recycled = makeBox(registry, glm::vec3(0.5f, 0.0f, 0.0f));
        registry.get<RigidBodyComponent>(recycled).allowSleep = false;
        CHECK_MSG(entt::to_entity(recycled) == entt::to_entity(made[1]) && recycled != made[1], "the premise: the new box took the old one's slot with another version");
        CHECK_MSG(!PhysicsSystem::IsCollisionIgnored(registry, made[0], recycled), "the exception does not carry onto it");
        for (int i = 0; i < 60; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(spread(registry, made[0], recycled) > 0.95f, "and it collides with the box it overlaps");
        CHECK_MSG(s1::storedPairs(registry).empty(), "the stale pair was pruned by the step");
    }
}

static void runS1PhysicsCases() {
    testAContactCarriesWhereItTouchedAndHowHard();
    testATriggerAndASleeperReportNoImpulse();
    testTheApproachingListHoldsThePairsAboutToTouchAndOnlyThose();
    testATriggersApproachIsOnTheApproachingListToo();
    testAskingForTheApproachingListMovesNothing();
    testATriggerPairNobodyAskedAboutIsSkippedAndCountsTheSame();
    testApproachSpeedSurvivesTheBrakingStep();
    testLayerNamesResolveToMasks();
    testIgnoreCollisionLetsTwoBodiesPassAndOnlyThose();
}
