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


// A restitution-0 ball launched at (or dropped on) a restitution-0 floor, fed to a ContactTracker the way the tick feeds it (one Update per tick, both lists), the tracker
// told the tick's length. Returns what the Enter said, what the speed really was when it landed and the LONGEST run of ticks the ball was in neither list (and not
// touching) after it had first been on the approaching one: the silence the tracker's memory has to bridge, which is what its own count of silent ticks counts.
struct BrakedDrop {
    float entered;
    float truth;
    int silence;
};

inline BrakedDrop dropBrakedBall(int hz, float height, float launchSpeed) {
    entt::registry registry;
    const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(80.0f, 1.0f, 80.0f));
    registry.emplace<PhysicsMaterialComponent>(floor).restitution = 0.0f;
    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 0.5f + height, 0.0f);
    auto& body = registry.emplace<RigidBodyComponent>(ball);
    body.mass = 1.0f;
    body.restitution = 0.0f;
    body.allowSleep = false;
    body.velocity = glm::vec3(0.0f, -launchSpeed, 0.0f);
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;

    const float step = 1.0f / static_cast<float>(hz);
    ContactTracker tracker;
    tracker.SetTickSeconds(step);
    std::vector<PhysicsSystem::Contact> contacts;
    std::vector<PhysicsSystem::Contact> approaching;
    BrakedDrop result{-1.0f, std::sqrt(launchSpeed * launchSpeed + 2.0f * 9.81f * height), 0};
    bool seen = false;
    int run = 0;
    for (int tick = 0; tick < 4 * hz && result.entered < 0.0f; ++tick) {
        PhysicsSystem::Update(registry, step, &contacts, &approaching);
        tracker.Update(contacts, approaching);
        if (contacts.empty()) {
            if (!approaching.empty()) {
                seen = true;
                run = 0;
            } else if (seen) {
                result.silence = std::max(result.silence, ++run);
            }
        }
        if (const auto* events = tracker.For(ball)) {
            for (const auto& event : *events) {
                if (event.phase == ContactTracker::Phase::Enter && event.other == floor) result.entered = event.approachSpeed;
            }
        }
    }
    return result;
}

static void testTheApproachMemoryIsATimeAndNotACountOfTicks() {
    // THE REVIEW'S FINDING, held. The memory was 32 TICKS, measured at 60 Hz, but the silence it has to bridge is not a number of ticks: a restitution-0 ball is stopped
    // short of the surface and creeps in under gravity for about sqrt(2 v / (g dt)) ticks, which grows as the tick shrinks (a 20 m drop: 21 ticks at 60 Hz, 44 at 480).
    // At 240 Hz and above scenes (TickRate is held to 1..480) the Enter read the braked speed again: 4 of 119 drops at 240 Hz and 43 of 119 at 480 (probe). The window is
    // now half a second as well, whichever is more, so it stays what it was at 60 Hz and below and grows as the tick shortens.
    ContactTracker tracker;
    CHECK_MSG(tracker.ApproachMemoryTicks() == ContactTracker::kApproachMemoryTicks, "a tracker nobody told the tick's length has the 32 ticks it always had");
    for (const auto& [seconds, ticks] : std::vector<std::pair<float, int>>{{1.0f / 15.0f, 32}, {1.0f / 20.0f, 32}, {1.0f / 60.0f, 32}, {1.0f / 64.0f, 32}, {1.0f / 90.0f, 45},
                                                                          {1.0f / 120.0f, 60}, {1.0f / 240.0f, 120}, {1.0f / 480.0f, 240}}) {
        tracker.SetTickSeconds(seconds);
        CHECK_MSG(tracker.ApproachMemoryTicks() == ticks, "a tick of " + std::to_string(seconds) + " s keeps the memory " + std::to_string(ticks) + " ticks, not " + std::to_string(tracker.ApproachMemoryTicks()));
    }
    for (const float nonsense : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        tracker.SetTickSeconds(nonsense);
        CHECK_MSG(tracker.ApproachMemoryTicks() == ContactTracker::kApproachMemoryTicks, "a tick that is not a length is the default window: " + std::to_string(nonsense));
    }
    tracker.SetTickSeconds(1.0e-9f);
    CHECK_MSG(tracker.ApproachMemoryTicks() == ContactTracker::kMaxApproachMemoryTicks, "and a tick of a nanosecond is held to the cap, not an int that overflows");

    // The sweep: restitution-0 drops from heights across 1 to 45 m (speeds to 30 m/s), at 60, 120, 240 and 480 Hz. At every one the Enter is the speed it landed at.
    int worstSilence = 0;
    for (const int hz : {60, 120, 240, 480}) {
        int checked = 0;
        for (float height = 1.0f; height <= 45.0f; height += 0.9f) {
            const BrakedDrop drop = dropBrakedBall(hz, height, 0.0f);
            ++checked;
            CHECK_MSG(drop.entered > 0.0f && std::fabs(drop.entered - drop.truth) < 0.05f * drop.truth,
                      "at " + std::to_string(hz) + " Hz, from " + std::to_string(height) + " m, the Enter reads " + std::to_string(drop.entered) + " against " + std::to_string(drop.truth));
            if (hz == 480) worstSilence = std::max(worstSilence, drop.silence);
        }
        CHECK_MSG(checked > 20, "the sweep ran");
    }
    CHECK_MSG(worstSilence > ContactTracker::kApproachMemoryTicks, "the premise: at 480 Hz some ball was out of both lists for more ticks than the 60 Hz window (" + std::to_string(worstSilence) + ")");

    // At 60 Hz the window is the 32 ticks, and what holds that number is a ball that is FAST: the silence follows sqrt(2 v / (g dt)), 31 ticks at 80 m/s, so a ball shot
    // down at 70 m/s and stopped at the surface sits out 20 ticks and more. The sweep is the launch speed against the phase of the landing; a window shortened to 16, or to
    // 8, fails it, and the guard says the sweep really contains a silence that long, so that a shorter window cannot hide behind a sweep that never gets there.
    int fastestSilence = 0;
    int fast = 0;
    for (float height = 3.0f; height < 4.2f; height += 0.03f) {
        const BrakedDrop drop = dropBrakedBall(60, height, 70.0f);
        ++fast;
        fastestSilence = std::max(fastestSilence, drop.silence);
        CHECK_MSG(drop.entered > 0.0f && std::fabs(drop.entered - drop.truth) < 0.05f * drop.truth,
                  "at 60 Hz and 70 m/s, from " + std::to_string(height) + " m, the Enter reads " + std::to_string(drop.entered) + " against " + std::to_string(drop.truth) +
                      " (silent for " + std::to_string(drop.silence) + " ticks)");
    }
    CHECK_MSG(fast > 30 && fastestSilence >= 20, "the premise: a fast ball is out of both lists for 20 ticks or more at some phase: " + std::to_string(fastestSilence));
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


// A review pass found that IgnoreCollision changed what the next step reads and woke nobody: a body asleep on (or inside) its ignored partner stayed asleep, because a
// sleeper is woken by pair processing and an ignored pair is dropped before the pair loop, so it hung in the air for ever (probe: y 0.4948, asleep 1, after 300 more steps).
static void testIgnoringAPairWakesTheSleepersOfIt() {
    const auto settle = [](entt::registry& registry, entt::entity watched) {
        for (int i = 0; i < 240; ++i) PhysicsSystem::Update(registry, s1::kStep);
        return registry.get<RigidBodyComponent>(watched).isSleeping;
    };
    // A box asleep on a static floor, whose floor is then ignored: it wakes at the call and falls through.
    {
        entt::registry registry;
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        const auto box = makeBox(registry, glm::vec3(0.0f, 1.0f, 0.0f));
        CHECK_MSG(settle(registry, box), "the premise: the box came to rest and went to sleep");
        const float restingY = registry.get<TransformComponent>(box).position.y;
        CHECK(PhysicsSystem::IgnoreCollision(registry, box, floor));
        CHECK_MSG(!registry.get<RigidBodyComponent>(box).isSleeping, "ignoring the support of a sleeper wakes it, at the call");
        for (int i = 0; i < 120; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(registry.get<TransformComponent>(box).position.y < restingY - 5.0f, "and it falls through the floor it no longer collides with: " + std::to_string(registry.get<TransformComponent>(box).position.y));
    }
    // Two sleepers, one on the other, and the lower one's support ignored: the lower falls, and the upper (asleep on it) is woken by the pair that is still there and drops to the floor.
    {
        entt::registry registry;
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        const auto lower = makeBox(registry, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto upper = makeBox(registry, glm::vec3(0.0f, 2.2f, 0.0f));
        CHECK_MSG(settle(registry, upper) && registry.get<RigidBodyComponent>(lower).isSleeping, "the premise: both boxes are asleep");
        CHECK(PhysicsSystem::IgnoreCollision(registry, lower, floor));
        for (int i = 0; i < 180; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(registry.get<TransformComponent>(lower).position.y < -5.0f, "the lower box falls through the floor it ignores: " + std::to_string(registry.get<TransformComponent>(lower).position.y));
        // The upper box was asleep on the lower one and is NOT in the exception: it follows the lower one down until the floor (which it still collides with) takes it.
        CHECK_MSG(std::fabs(registry.get<TransformComponent>(upper).position.y - 0.5f) < 0.03f,
                  "the box that rested on it was woken and lands on the floor, 1 m lower than it slept: " + std::to_string(registry.get<TransformComponent>(upper).position.y));
    }
    // LIFTING an exception between two sleepers that overlap wakes them too: two asleep bodies inside each other are not pushed apart by anyone.
    {
        entt::registry registry;
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f);
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        const auto first = makeBox(registry, glm::vec3(0.0f, 0.0f, 0.0f));
        const auto second = makeBox(registry, glm::vec3(0.5f, 0.0f, 0.0f));
        CHECK(PhysicsSystem::IgnoreCollision(registry, first, second));
        CHECK_MSG(settle(registry, first) && registry.get<RigidBodyComponent>(second).isSleeping, "the premise: two ignored, overlapping boxes went to sleep");
        CHECK(PhysicsSystem::IgnoreCollision(registry, first, second, false));
        CHECK_MSG(!registry.get<RigidBodyComponent>(first).isSleeping && !registry.get<RigidBodyComponent>(second).isSleeping, "lifting the exception wakes both");
        for (int i = 0; i < 60; ++i) PhysicsSystem::Update(registry, s1::kStep);
        CHECK_MSG(std::fabs(registry.get<TransformComponent>(first).position.x - registry.get<TransformComponent>(second).position.x) > 0.95f, "and they are pushed apart");
    }
    // A call that CHANGES NOTHING wakes nobody: a script that asks every tick ("ignore while I duck") must not hold a body awake for ever.
    {
        entt::registry registry;
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        const auto box = makeBox(registry, glm::vec3(0.0f, 1.0f, 0.0f));
        const auto other = makeBox(registry, glm::vec3(10.0f, 1.0f, 0.0f));
        CHECK(PhysicsSystem::IgnoreCollision(registry, box, other));
        CHECK_MSG(settle(registry, box), "the premise: the box is asleep with an exception to a far body in force");
        CHECK(PhysicsSystem::IgnoreCollision(registry, other, box));
        CHECK_MSG(registry.get<RigidBodyComponent>(box).isSleeping, "ignoring a pair that is already ignored changes nothing, and wakes nothing");
        CHECK(PhysicsSystem::IgnoreCollision(registry, box, floor, false));
        CHECK_MSG(registry.get<RigidBodyComponent>(box).isSleeping, "and neither does lifting an exception that was never there");
    }
    // An entity with no rigid body (a static collider) has nothing to wake, and a refused call wakes nothing.
    {
        entt::registry registry;
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        const auto box = makeBox(registry, glm::vec3(0.0f, 1.0f, 0.0f));
        CHECK_MSG(settle(registry, box), "the premise: asleep");
        CHECK_MSG(!PhysicsSystem::IgnoreCollision(registry, box, box) && registry.get<RigidBodyComponent>(box).isSleeping, "a refused call (an entity with itself) leaves the sleeper asleep");
        const auto gone = registry.create();
        registry.destroy(gone);
        CHECK_MSG(!PhysicsSystem::IgnoreCollision(registry, box, gone) && registry.get<RigidBodyComponent>(box).isSleeping, "so does a destroyed partner");
        CHECK(PhysicsSystem::IgnoreCollision(registry, floor, box));
        CHECK_MSG(!registry.get<RigidBodyComponent>(box).isSleeping, "and the argument order does not matter");
    }
}

// ---- step 1: a trigger is reported for a body that is moved by code ------------------------------------------------------------------------------------------------

static void testAStaticTriggerReportsAKinematicBody() {
    // A static trigger box (no rigid body) overlapped by a kinematic box. Both have an inverse mass of 0, which the broadphase used to read as "two immovable things" and
    // drop: a kinematic body never entered a static trigger, which is what a platform, a lift or a player moved by code does all the time.
    entt::registry registry;
    const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(3.0f));
    registry.get<BoxColliderComponent>(zone).isTrigger = true;
    const auto mover = makeBox(registry, glm::vec3(0.5f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(mover).isKinematic = true;
    const glm::vec3 start = registry.get<TransformComponent>(mover).position;

    std::vector<PhysicsSystem::Contact> contacts;
    for (int step = 0; step < 3; ++step) {
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, zone, mover);
        CHECK_MSG(contact != nullptr, "the kinematic body is reported on step " + std::to_string(step));
        if (contact != nullptr) {
            CHECK_MSG(contact->isTrigger, "as a trigger overlap");
            CHECK_MSG(contact->impulse == 0.0f, "which pushes nothing");
        }
    }
    CHECK_MSG(registry.get<TransformComponent>(mover).position == start, "and the kinematic body is where it was put: a trigger moves nothing");
}

static void testAKinematicTriggerReportsAgainstAStaticWall() {
    // The other way round: a kinematic body whose own collider is the trigger (a moving sensor), overlapping a static SOLID box. Nothing here is resolved.
    entt::registry registry;
    const auto wall = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(3.0f));
    const auto sensor = makeBox(registry, glm::vec3(1.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(sensor).isKinematic = true;
    registry.get<BoxColliderComponent>(sensor).isTrigger = true;
    const glm::vec3 wallAt = registry.get<TransformComponent>(wall).position;

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, s1::kStep, &contacts);
    CHECK_MSG(contacts.size() == 1 && contacts[0].isTrigger, "one trigger contact: " + std::to_string(contacts.size()));
    CHECK_MSG(s1::findContact(contacts, wall, sensor) != nullptr, "between the two");
    CHECK_MSG(registry.get<TransformComponent>(wall).position == wallAt, "and the wall does not move");
}

static void testTwoStaticsAndASolidKinematicPairStayUnreported() {
    // THE CONTROLS of the new rule (decision Q1: only triggers). A pair is admitted only when it has a trigger AND a body. testSweepAndPruneIgnoresTwoStatics stays as it was.
    entt::registry registry;
    // Two statics, one a trigger: neither has a body.
    const auto staticTrigger = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(3.0f));
    registry.get<BoxColliderComponent>(staticTrigger).isTrigger = true;
    makeStaticBox(registry, glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(3.0f));
    // A kinematic body against a static SOLID box.
    const auto solid = makeStaticBox(registry, glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(3.0f));
    const auto mover = makeBox(registry, glm::vec3(20.5f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(mover).isKinematic = true;
    // Two kinematic bodies, neither a trigger.
    const auto kinematicA = makeBox(registry, glm::vec3(40.0f, 0.0f, 0.0f));
    const auto kinematicB = makeBox(registry, glm::vec3(40.5f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(kinematicA).isKinematic = true;
    registry.get<RigidBodyComponent>(kinematicB).isKinematic = true;
    // A static trigger against a heightfield: the terrain is never a body, whatever is on its entity.
    const auto terrainTrigger = makeStaticBox(registry, glm::vec3(60.0f, 0.0f, 0.0f), glm::vec3(3.0f));
    registry.get<BoxColliderComponent>(terrainTrigger).isTrigger = true;
    const auto terrain = registry.create();
    registry.emplace<TransformComponent>(terrain).position = glm::vec3(60.0f, 0.0f, 0.0f);
    registry.emplace<HeightfieldColliderComponent>(terrain);   // the procedural 64 x 64 field, hills up to about a metre either side of the origin
    registry.emplace<RigidBodyComponent>(terrain).isKinematic = true;   // on the entity, and still not a body for the pair rule

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, s1::kStep, &contacts);
    CHECK_MSG(contacts.empty(), "none of the four pairs is reported (two statics with a trigger, a kinematic body on a solid, two kinematic solids, a static trigger on terrain): " + std::to_string(contacts.size()));
    (void)solid;

    // And the broadphase on its own: the same rule on proxies built by hand. A trigger with a body is admitted, and the pair's absence of either is not.
    const auto admitted = [](bool aTrigger, bool aBody, bool bTrigger, bool bBody) {
        std::vector<PhysicsSystem::Proxy> proxies;
        proxies.push_back(makeProxy(1, 0, glm::vec3(0.0f), glm::vec3(1.0f), 0.0f));
        proxies.push_back(makeProxy(2, 1, glm::vec3(0.5f), glm::vec3(1.5f), 0.0f));
        proxies[0].isTrigger = aTrigger;
        proxies[0].hasBody = aBody;
        proxies[1].isTrigger = bTrigger;
        proxies[1].hasBody = bBody;
        std::vector<std::pair<size_t, size_t>> pairs;
        PhysicsSystem::SweepAndPrune(proxies, pairs);
        return pairs.size() == 1;
    };
    CHECK_MSG(admitted(true, false, false, true), "a static trigger and a body: admitted");
    CHECK_MSG(admitted(false, true, true, false), "the other way round: admitted");
    CHECK_MSG(admitted(true, true, false, false), "a trigger that is a body, against a static: admitted");
    CHECK_MSG(admitted(true, true, false, true), "a trigger body and a body: admitted");
    CHECK_MSG(!admitted(true, false, false, false), "a trigger and a static: not");
    CHECK_MSG(!admitted(false, true, false, true), "two bodies of mass 0 with no trigger: not");
    CHECK_MSG(!admitted(false, false, false, false), "two statics: not");
    CHECK_MSG(!admitted(true, false, true, false), "two static triggers: not");
}

static void testTheNewTriggerPairsLeaveTheSolveBitIdentical() {
    // THE CLAIM THE RULE RESTS ON. The pairs it admits are trigger pairs, which leave the pair loop before anything is written, so every body is where it would have been
    // without them. The playground has a stack settling, a kinematic platform that crosses a static trigger (a NEW pair) and a second trigger that a falling box crosses
    // (an old one); run with and without the triggers, with a contact list and without (the early skip), with both lists: every dynamic body matches to the bit.
    std::vector<std::vector<s1::BodyBits>> results;
    std::vector<size_t> triggerContacts;
    for (const bool withTrigger : {false, true}) {
        for (int lists = 0; lists < 3; ++lists) {
            entt::registry registry;
            s1::buildPlayground(registry, withTrigger);
            std::vector<PhysicsSystem::Contact> contacts;
            std::vector<PhysicsSystem::Contact> approaching;
            size_t reported = 0;
            for (int tick = 0; tick < 240; ++tick) {
                s1::movePlatform(registry, tick);
                PhysicsSystem::Update(registry, s1::kStep, lists >= 1 ? &contacts : nullptr, lists == 2 ? &approaching : nullptr);
                for (const auto& contact : contacts) reported += (lists >= 1 && contact.isTrigger) ? 1u : 0u;
            }
            results.push_back(s1::bodiesOf(registry));
            triggerContacts.push_back(reported);
        }
    }
    CHECK_MSG(!results[0].empty(), "the playground has bodies");
    for (size_t i = 1; i < results.size(); ++i) {
        CHECK_MSG(results[i] == results[0], "variant " + std::to_string(i) + " (triggers " + (i >= 3 ? "on" : "off") + ", lists " + std::to_string(i % 3) + ") is bit for bit the world without triggers");
    }
    // The premise that the new pairs are in play: the platform crosses the zone, so with a list the triggers report many more overlaps than the falling box alone gives.
    CHECK_MSG(triggerContacts[3] == 0 && triggerContacts[4] > 0 && triggerContacts[5] > 0, "triggers report with a list and not without one: " + std::to_string(triggerContacts[4]));
    CHECK_MSG(triggerContacts[4] == triggerContacts[5], "and a second list changes the count of the first by nothing");
    // The platform's own crossing accounts for contacts the old rule could not have reported: with the platform held far away the count is smaller.
    entt::registry apart;
    s1::buildPlayground(apart, true);
    std::vector<PhysicsSystem::Contact> contacts;
    size_t withoutPlatform = 0;
    for (int tick = 0; tick < 240; ++tick) {
        PhysicsSystem::Update(apart, s1::kStep, &contacts);   // the platform never moves: it stays at x = -3, out of the zone
        for (const auto& contact : contacts) withoutPlatform += contact.isTrigger ? 1u : 0u;
    }
    CHECK_MSG(triggerContacts[4] > withoutPlatform, "the kinematic platform crossing the static zone adds trigger contacts: " + std::to_string(triggerContacts[4]) + " against " + std::to_string(withoutPlatform));
}


static void testAHullAndATriggerFollowTheSamePairRule() {
    // A hull collider has its own proxy in the gather, and its hasBody is set there: a kinematic hull is reported by a static trigger, and a static hull is not (nobody moves it).
    entt::registry registry;
    const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(4.0f));
    registry.get<BoxColliderComponent>(zone).isTrigger = true;
    const auto kinematicHull = makeHullBody(registry, glm::vec3(0.5f, 0.0f, 0.0f), "Cube", 1.0f);
    registry.get<RigidBodyComponent>(kinematicHull).isKinematic = true;
    const auto staticHull = makeHullBody(registry, glm::vec3(30.0f, 0.0f, 0.0f), "Cube", 0.0f);
    const auto zoneForStatic = makeStaticBox(registry, glm::vec3(30.0f, 0.0f, 0.0f), glm::vec3(4.0f));
    registry.get<BoxColliderComponent>(zoneForStatic).isTrigger = true;

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, s1::kStep, &contacts);
    CHECK_MSG(s1::findContact(contacts, zone, kinematicHull) != nullptr, "a static trigger reports a kinematic HULL");
    CHECK_MSG(s1::findContact(contacts, zoneForStatic, staticHull) == nullptr, "and does not report a static one: neither has a body");
}

static void testATriggersApproachNeedsOnlyTheApproachingList() {
    // The same approach as above, asked for with the approaching list alone (no contact list, no SimCounts): the early skip must not drop a trigger pair that somebody asked
    // the approach of.
    entt::registry registry;
    const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
    registry.get<BoxColliderComponent>(zone).isTrigger = true;
    const auto mover = makeBox(registry, glm::vec3(-4.0f, 0.0f, 0.0f));
    auto& body = registry.get<RigidBodyComponent>(mover);
    body.useGravity = false;
    body.velocity = glm::vec3(30.0f, 0.0f, 0.0f);
    body.allowSleep = false;

    std::vector<PhysicsSystem::Contact> approaching;
    bool sawApproach = false;
    for (int i = 0; i < 20 && !sawApproach; ++i) {
        PhysicsSystem::Update(registry, s1::kStep, nullptr, &approaching);
        sawApproach = s1::findContact(approaching, mover, zone) != nullptr;
    }
    CHECK_MSG(sawApproach, "a trigger's approach is reported to a caller that asked for the approaching list alone");

    // And the contact list alone reports the overlap, for the same reason.
    entt::registry second;
    const auto zone2 = makeStaticBox(second, glm::vec3(0.0f), glm::vec3(2.0f));
    second.get<BoxColliderComponent>(zone2).isTrigger = true;
    const auto overlapping = makeBox(second, glm::vec3(0.5f, 0.0f, 0.0f));
    second.get<RigidBodyComponent>(overlapping).isKinematic = true;
    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(second, s1::kStep, &contacts, nullptr);
    CHECK_MSG(s1::findContact(contacts, zone2, overlapping) != nullptr, "and the contact list alone reports the overlap");
}


static void testAClosingSpeedReadsAKinematicBodysVelocityAndASpinningBodysPoint() {
    // The closing speed is -(vB - vA) . n with each body's velocity AT THE CONTACT POINT, and a kinematic body's own velocity is part of it (its owner writes it, and
    // the solver reads it without ever pushing the body).
    {
        entt::registry registry;
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(4.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto platform = makeBox(registry, glm::vec3(0.0f, 2.1f, 0.0f));   // its bottom is 0.1 inside the zone's top face
        auto& body = registry.get<RigidBodyComponent>(platform);
        body.isKinematic = true;
        body.velocity = glm::vec3(0.0f, -3.0f, 0.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, zone, platform);
        CHECK_MSG(contact != nullptr, "the platform overlaps the zone");
        CHECK_MSG(contact != nullptr && std::fabs(contact->approachSpeed - 3.0f) < 0.01f,
                  "a kinematic platform going down at 3 m/s closes on the zone at 3 m/s: " + std::to_string(contact != nullptr ? contact->approachSpeed : -1.0f));
    }
    {
        // A long box spinning about z with nothing else moving: the end that overlaps the trigger under it is going down at omega x 1.6 = 4.8 m/s, which only the
        // spin says (the body's centre is not moving at all, and gravity is off).
        entt::registry registry;
        const auto zone = makeStaticBox(registry, glm::vec3(1.7f, -0.3f, 0.0f), glm::vec3(1.0f, 0.5f, 2.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto bar = makeBox(registry, glm::vec3(0.0f), 1.0f, glm::vec3(4.0f, 0.4f, 1.0f));
        auto& body = registry.get<RigidBodyComponent>(bar);
        body.useGravity = false;
        body.allowSleep = false;
        body.angularVelocity = glm::vec3(0.0f, 0.0f, -3.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, zone, bar);
        CHECK_MSG(contact != nullptr, "the bar's end overlaps the zone");
        CHECK_MSG(contact != nullptr && contact->approachSpeed > 4.0f && contact->approachSpeed < 5.6f,
                  "the end of a bar turning at 3 rad/s closes on what is under it at about 4.8 m/s: " + std::to_string(contact != nullptr ? contact->approachSpeed : -1.0f));
        CHECK_MSG(contact != nullptr && contact->point.x > 1.2f && contact->point.x < 2.1f, "and the point is at that end, not at the bar's middle");
    }
    {
        // Never negative: two bodies moving APART read 0, not minus their speed.
        entt::registry registry;
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(4.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto leaving = makeBox(registry, glm::vec3(0.0f, 2.1f, 0.0f));
        auto& body = registry.get<RigidBodyComponent>(leaving);
        body.isKinematic = true;
        body.velocity = glm::vec3(0.0f, 3.0f, 0.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, zone, leaving);
        CHECK_MSG(contact != nullptr && contact->approachSpeed == 0.0f, "a body leaving the zone closes at 0, not at minus its speed");
    }
    {
        // THE LIMIT, stated in the ABI header and ARCHITECTURE 7k since the review found it unsaid: a kinematic body's closing speed is its RigidBodyComponent velocity
        // and nothing else. A mover that is only put somewhere new each tick (a script's position, a layer's) and never writes its velocity closes at 0, whatever it moved.
        entt::registry registry;
        const auto zone = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(4.0f));
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto mover = makeBox(registry, glm::vec3(0.0f, 2.35f, 0.0f));   // 0.15 above the overlap it is about to make
        registry.get<RigidBodyComponent>(mover).isKinematic = true;
        std::vector<PhysicsSystem::Contact> contacts;
        float closing = -1.0f;
        for (int tick = 0; tick < 4 && closing < 0.0f; ++tick) {
            registry.get<TransformComponent>(mover).position.y -= 0.1f;   // 6 m/s of travel, written as a position and never as a velocity
            PhysicsSystem::Update(registry, s1::kStep, &contacts);
            if (const auto* contact = s1::findContact(contacts, zone, mover)) closing = contact->approachSpeed;
        }
        CHECK_MSG(closing == 0.0f, "a mover that is placed and not given a velocity enters at a closing speed of 0 (it must write its velocity): " + std::to_string(closing));
    }
}

// What an ignored pair does to the tracker, which the ABI header used to say was "no event ever" and is not: the pair leaves the contact list, so a pair that was
// touching reports ONE Exit on the next tick (a door must see its Exit), nothing while it stays ignored, and a pair that still overlaps when the exception is lifted
// reports a new Enter.
static void testAnIgnoredPairReportsOneExitAndALiftedOneANewEnter() {
    entt::registry registry;
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const auto first = makeBox(registry, glm::vec3(0.0f));
    const auto second = makeBox(registry, glm::vec3(0.9f, 0.0f, 0.0f));   // 0.1 inside the first
    for (const auto entity : {first, second}) registry.get<RigidBodyComponent>(entity).allowSleep = false;

    ContactTracker tracker;
    std::vector<PhysicsSystem::Contact> contacts;
    const auto phaseOf = [&](entt::entity self, entt::entity other) {
        if (const auto* events = tracker.For(self)) {
            for (const auto& event : *events) {
                if (event.other == other) return static_cast<int>(event.phase);
            }
        }
        return -1;
    };
    const auto tick = [&] {
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        tracker.Update(contacts);
    };
    tick();
    CHECK_MSG(phaseOf(first, second) == static_cast<int>(ContactTracker::Phase::Enter) && phaseOf(second, first) == static_cast<int>(ContactTracker::Phase::Enter), "the premise: the overlapping boxes Enter");

    // Ignored while touching: one Exit, to both, on the next tick; then nothing at all, however many ticks they stay overlapped.
    CHECK(PhysicsSystem::IgnoreCollision(registry, first, second));
    tick();
    CHECK_MSG(phaseOf(first, second) == static_cast<int>(ContactTracker::Phase::Exit) && phaseOf(second, first) == static_cast<int>(ContactTracker::Phase::Exit),
              "a pair that was touching when it was ignored reports one Exit, to both halves, on the next tick");
    for (int i = 0; i < 5; ++i) {
        tick();
        CHECK_MSG(phaseOf(first, second) == -1 && phaseOf(second, first) == -1 && tracker.CountFor(first) == 0, "and then no event for the pair while it is ignored (tick " + std::to_string(i) + ")");
    }

    // Lifted while they still overlap: the solver sees the pair again, so it is a NEW Enter.
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(first).position.x - registry.get<TransformComponent>(second).position.x) < 1.0f, "the premise: they still overlap");
    CHECK(PhysicsSystem::IgnoreCollision(registry, first, second, false));
    tick();
    CHECK_MSG(phaseOf(first, second) == static_cast<int>(ContactTracker::Phase::Enter), "lifting the exception while they overlap reports a new Enter");
}

// The world's ground plane is no entity and has no layer, so no mask selects it: IsGrounded (and the ABI's isGroundedEx) is true on it under EVERY mask, 0 included. The
// ABI header said 0 matches nothing and so never grounds; that is true of colliders and was not of the plane (the review's probe). Held here as what it is.
static void testTheWorldGroundPlaneIsGroundWhateverTheMask() {
    const glm::vec3 feet(0.0f, 0.1f, 0.0f);
    {
        entt::registry registry;
        PhysicsSettings settings;
        settings.hasGroundPlane = true;
        settings.groundPlaneY = 0.0f;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        CHECK_MSG(PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, 0xFFFFFFFFu), "feet 0.1 above the plane are grounded under every layer");
        CHECK_MSG(PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, 4u), "and under a mask of one layer, which the plane has none of");
        CHECK_MSG(PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, 0u), "and under a mask of 0, which matches no collider (the plane is the world's, not a collider's)");
        CHECK_MSG(!PhysicsSystem::IsGrounded(registry, glm::vec3(0.0f, 5.0f, 0.0f), 0.3f, entt::null, 0xFFFFFFFFu), "but not from 5 m above it");
    }
    {
        entt::registry registry;
        registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        const auto floor = makeStaticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));
        registry.get<BoxColliderComponent>(floor).layer = 2u;
        CHECK_MSG(PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, 2u) && !PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, 0u) &&
                      !PhysicsSystem::IsGrounded(registry, feet, 0.3f, entt::null, ~2u),
                  "with no plane, only a collider the mask names is ground: 0 and the other layers are not");
    }
}


static void testTheExceptionsListIsSortedUniqueAndSurvivesHandWrittenState() {
    entt::registry registry;
    std::vector<entt::entity> made;
    for (int i = 0; i < 6; ++i) {
        made.push_back(makeBox(registry, glm::vec3(static_cast<float>(i) * 10.0f, 0.0f, 0.0f)));
        registry.get<RigidBodyComponent>(made.back()).useGravity = false;
    }
    // Added in a scrambled order, one of them twice the other way round: the stored keys are sorted and unique.
    CHECK(PhysicsSystem::IgnoreCollision(registry, made[4], made[1]));
    CHECK(PhysicsSystem::IgnoreCollision(registry, made[0], made[5]));
    CHECK(PhysicsSystem::IgnoreCollision(registry, made[3], made[2]));
    CHECK(PhysicsSystem::IgnoreCollision(registry, made[1], made[4]));
    CHECK(PhysicsSystem::IgnoreCollision(registry, made[2], made[0]));
    const auto& stored = s1::storedPairs(registry);
    CHECK_MSG(stored.size() == 4 && std::is_sorted(stored.begin(), stored.end()) && std::adjacent_find(stored.begin(), stored.end()) == stored.end(), "four pairs, sorted, none twice");

    // IsCollisionIgnored asks about live entities only: a destroyed one is not ignored, whatever the vector still says.
    CHECK(PhysicsSystem::IsCollisionIgnored(registry, made[3], made[2]));
    const entt::entity doomed = made[3];
    registry.destroy(doomed);
    CHECK_MSG(!PhysicsSystem::IsCollisionIgnored(registry, doomed, made[2]) && !PhysicsSystem::IsCollisionIgnored(registry, made[2], doomed),
              "a destroyed entity is not ignored, before any Update has pruned its pair (the vector still holds it)");
    CHECK_MSG(stored.size() == 4, "the premise: nothing pruned yet");

    // A game that wrote the vector by hand, UNSORTED and with a pair twice, still gets every pair skipped: Update sorts what it is handed, which is what makes the
    // binary search it does over the skipped pairs sound. Two bodies overlapping each, two pairs, listed high to low.
    entt::registry written;
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    written.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    std::vector<entt::entity> bodies;
    for (int pair = 0; pair < 2; ++pair) {
        for (int side = 0; side < 2; ++side) {
            bodies.push_back(makeBox(written, glm::vec3(static_cast<float>(pair) * 20.0f + static_cast<float>(side) * 0.5f, 0.0f, 0.0f)));
            written.get<RigidBodyComponent>(bodies.back()).allowSleep = false;
        }
    }
    auto& held = written.ctx().emplace<CollisionExceptions>();
    // (and one entity paired with ITSELF, which IgnoreCollision refuses and a hand-written vector can hold: it is no exception and is dropped, not kept as junk state)
    held.pairs = {CollisionExceptions::KeyFor(bodies[2], bodies[3]), CollisionExceptions::KeyFor(bodies[0], bodies[1]), CollisionExceptions::KeyFor(bodies[2], bodies[3]),
                  CollisionExceptions::KeyFor(bodies[1], bodies[1])};
    CHECK_MSG(!std::is_sorted(held.pairs.begin(), held.pairs.end()) || held.pairs.size() == 3, "the premise: a vector that is not what IgnoreCollision keeps");
    std::vector<PhysicsSystem::Contact> contacts;
    for (int i = 0; i < 30; ++i) PhysicsSystem::Update(written, s1::kStep, &contacts);
    CHECK_MSG(contacts.empty(), "every pair of a hand-written vector is skipped, whatever order it was written in");
    CHECK_MSG(std::fabs(written.get<TransformComponent>(bodies[0]).position.x - written.get<TransformComponent>(bodies[1]).position.x) == 0.5f &&
                  std::fabs(written.get<TransformComponent>(bodies[2]).position.x - written.get<TransformComponent>(bodies[3]).position.x) == 0.5f,
              "and the bodies passed through each other");
    const auto& cleaned = written.ctx().get<CollisionExceptions>().pairs;
    CHECK_MSG(cleaned.size() == 2 && std::is_sorted(cleaned.begin(), cleaned.end()), "and the vector was left sorted and unique");
}


static void testAContactAndAnApproachSayWhichWayAndHowDeep() {
    // Against a vertical wall the normal is along x (every other test of this file has its normal along y, which is also the field's default, so a record that forgot to
    // copy it would pass them). The reported contact says how far in (the penetration) and where; the approaching record, a sphere still 0.05 short of the wall and closing
    // at 6 m/s, says how far short (a negative penetration), which way and where.
    const auto wallAndSphere = [](float sphereX, float speed, entt::registry& registry) {
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f);
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        const auto wall = makeStaticBox(registry, glm::vec3(0.0f), glm::vec3(1.0f, 10.0f, 10.0f));   // its right face is at x = 0.5
        const auto ball = registry.create();
        registry.emplace<TransformComponent>(ball).position = glm::vec3(sphereX, 0.0f, 0.0f);
        auto& body = registry.emplace<RigidBodyComponent>(ball);
        body.allowSleep = false;
        body.velocity = glm::vec3(-speed, 0.0f, 0.0f);
        registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        return std::make_pair(wall, ball);
    };
    {
        entt::registry registry;
        const auto [wall, ball] = wallAndSphere(0.95f, 0.0f, registry);   // 0.05 inside the wall's face
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, s1::kStep, &contacts);
        const auto* contact = s1::findContact(contacts, wall, ball);
        CHECK_MSG(contact != nullptr, "the sphere overlaps the wall");
        if (contact != nullptr) {
            CHECK_MSG(std::fabs(std::fabs(contact->normal.x) - 1.0f) < 1e-4f && std::fabs(contact->normal.y) < 1e-4f, "the normal is along x");
            CHECK_MSG(std::fabs(contact->penetration - 0.05f) < 0.01f, "the sphere is 0.05 into the wall: " + std::to_string(contact->penetration));
            CHECK_MSG(std::fabs(contact->point.x - 0.5f) < 0.06f, "and the point is at the wall's face: " + std::to_string(contact->point.x));
        }
    }
    {
        entt::registry registry;
        const auto [wall, ball] = wallAndSphere(1.15f, 6.0f, registry);   // closing at 0.1 m a step: the step moves it to 1.05, which is 0.05 short of the wall's face
        std::vector<PhysicsSystem::Contact> contacts;
        std::vector<PhysicsSystem::Contact> approaching;
        PhysicsSystem::Update(registry, s1::kStep, &contacts, &approaching);
        CHECK_MSG(s1::findContact(contacts, wall, ball) == nullptr, "the sphere has not touched yet");
        const auto* record = s1::findContact(approaching, wall, ball);
        CHECK_MSG(record != nullptr, "but it is on the approaching list");
        if (record != nullptr) {
            CHECK_MSG(std::fabs(std::fabs(record->normal.x) - 1.0f) < 1e-4f && std::fabs(record->normal.y) < 1e-4f, "with the wall's normal");
            CHECK_MSG(record->penetration < -0.01f && record->penetration > -0.1f, "a negative penetration, the gap: " + std::to_string(record->penetration));
            CHECK_MSG(std::fabs(record->point.x - 0.5f) < 0.06f, "a point at the face: " + std::to_string(record->point.x));
            CHECK_MSG(std::fabs(record->approachSpeed - 6.0f) < 0.01f, "and the speed it was closing at: " + std::to_string(record->approachSpeed));
        }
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
    testTheApproachMemoryIsATimeAndNotACountOfTicks();
    testLayerNamesResolveToMasks();
    testIgnoreCollisionLetsTwoBodiesPassAndOnlyThose();
    testIgnoringAPairWakesTheSleepersOfIt();
    testAStaticTriggerReportsAKinematicBody();
    testAKinematicTriggerReportsAgainstAStaticWall();
    testTwoStaticsAndASolidKinematicPairStayUnreported();
    testTheNewTriggerPairsLeaveTheSolveBitIdentical();
    testAHullAndATriggerFollowTheSamePairRule();
    testATriggersApproachNeedsOnlyTheApproachingList();
    testAClosingSpeedReadsAKinematicBodysVelocityAndASpinningBodysPoint();
    testAnIgnoredPairReportsOneExitAndALiftedOneANewEnter();
    testTheWorldGroundPlaneIsGroundWhateverTheMask();
    testTheExceptionsListIsSortedUniqueAndSurvivesHandWrittenState();
    testAContactAndAnApproachSayWhichWayAndHowDeep();
}
