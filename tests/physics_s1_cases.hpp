// S1's cases of test_physics, kept in a file of their own and included by it once, after the helpers it shares (makeBox, makeStaticBox, stepFor, ...) and before runTests.
// They are test_physics's cases and count in its floor: a header and not a suite because the plan's suite counts (README, AGENTS, CONTRIBUTING, tools/check.sh docs) do not
// move, and a header of their own because the file they extend is the one every card of the wave edits.
//
// What they hold, in the order of the card's steps: where a pair is admitted by the broadphase and what it reports, what a contact carries, the list of pairs
// that are about to touch, per-pair exceptions. Each one says which line of the old behaviour it would have caught.

#pragma once

namespace s1 {

constexpr float kStep = 1.0f / 60.0f;

// The first contact of a list between two entities, in either order, or null.
inline const PhysicsSystem::Contact* findContact(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity x, entt::entity y) {
    for (const auto& contact : contacts) {
        if ((contact.a == x && contact.b == y) || (contact.a == y && contact.b == x)) return &contact;
    }
    return nullptr;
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

static void runS1PhysicsCases() {
    testAContactCarriesWhereItTouchedAndHowHard();
    testATriggerAndASleeperReportNoImpulse();
}
