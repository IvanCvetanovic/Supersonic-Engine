// Tests for turning a contact list into something gameplay can act on.
//
// PhysicsSystem has always produced contacts. SupersonicApp accumulated them
// and handed them to the editor, which showed a COUNT - and nothing else read
// them. A trigger volume therefore could not fire: the engine knew the player
// had entered it, computed the overlap, and threw the fact away. Non-resolving
// trigger volumes were a feature with no consumer.
//
// The property that needs testing is not "did it see a contact" but the diff.
// A list of what is currently overlapping cannot express "started touching" or
// "stopped touching": a door opening on Enter would re-open every frame, and
// one closing on Exit would never close, because a finished contact is simply
// absent rather than reported as gone.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/ContactSurface.hpp"
#include "core/ContactTracker.hpp"
#include "core/DetMath.hpp"

#include <algorithm>
#include <unordered_set>
#include <vector>

using namespace Supersonic;

namespace {

PhysicsSystem::Contact makeContact(entt::entity a, entt::entity b,
                                   const glm::vec3& normal = glm::vec3(0.0f, 1.0f, 0.0f),
                                   bool isTrigger = false) {
    PhysicsSystem::Contact contact;
    contact.a = a;
    contact.b = b;
    contact.normal = normal;
    contact.isTrigger = isTrigger;
    return contact;
}

// A contact with the three fields S1 appends. `approach` is a closing speed, `impulse` a normal impulse; `point` where it touched.
PhysicsSystem::Contact makeDetailed(entt::entity a, entt::entity b, const glm::vec3& normal, const glm::vec3& point, float impulse, float approach,
                                    bool isTrigger = false) {
    PhysicsSystem::Contact contact = makeContact(a, b, normal, isTrigger);
    contact.point = point;
    contact.impulse = impulse;
    contact.approachSpeed = approach;
    return contact;
}

// A speculative record, as PhysicsSystem::Update's outApproaching holds one: the pair is APART (its penetration is the negative gap).
PhysicsSystem::Contact makeApproach(entt::entity a, entt::entity b, float approach, bool isTrigger = false) {
    PhysicsSystem::Contact contact = makeContact(a, b, glm::vec3(0.0f, 1.0f, 0.0f), isTrigger);
    contact.penetration = -0.05f;
    contact.approachSpeed = approach;
    return contact;
}

const ContactTracker::Event* eventOf(const ContactTracker& tracker, entt::entity self, entt::entity other) {
    const auto* events = tracker.For(self);
    if (!events) return nullptr;
    for (const auto& event : *events) {
        if (event.other == other) return &event;
    }
    return nullptr;
}

int phaseOf(const ContactTracker& tracker, entt::entity self, entt::entity other) {
    const auto* events = tracker.For(self);
    if (!events) return -1;
    for (const auto& event : *events) {
        if (event.other == other) return static_cast<int>(event.phase);
    }
    return -1;
}

} // namespace

static void testFirstTouchIsEnterAndThenStay() {
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;

    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Enter));
    CHECK_EQ(phaseOf(tracker, b, a), static_cast<int>(ContactTracker::Phase::Enter));

    // Still touching: Enter must not repeat, or a door opening on Enter would
    // re-open on every frame it stayed open.
    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Stay));

    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Stay));
}

static void testSeparationIsReportedOnceAsExit() {
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(a, b) });

    // The contact is simply ABSENT now. Without the diff there is nothing to
    // read at all, which is why "stopped touching" could not be written.
    tracker.Update({});
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Exit));
    CHECK_EQ(phaseOf(tracker, b, a), static_cast<int>(ContactTracker::Phase::Exit));

    // And exactly once: a second empty frame reports nothing.
    tracker.Update({});
    CHECK_MSG(tracker.CountFor(a) == 0, "Exit must fire once, not every frame afterwards");
}

static void testPairOrderDoesNotRestartTheContact() {
    // The broadphase sorts its proxies on X, so two bodies swapping positions
    // swaps their order in every pair they appear in. If the key were ordered
    // by arrival, that would read as an Exit and an immediate re-Enter.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Enter));

    tracker.Update({ makeContact(b, a) });   // same pair, other way round
    CHECK_MSG(phaseOf(tracker, a, b) == static_cast<int>(ContactTracker::Phase::Stay),
              "a pair reported in the other order is the same pair");
}

static void testTheNormalPointsAwayFromWhoeverAsks() {
    // The solver's normal points from a toward b. A script reading "which way
    // did I get hit from" needs it pointing away from itself, whichever half of
    // the pair it happens to be.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(a, b, glm::vec3(0.0f, 1.0f, 0.0f)) });

    const auto* eventsA = tracker.For(a);
    const auto* eventsB = tracker.For(b);
    CHECK(eventsA != nullptr && eventsB != nullptr);
    if (!eventsA || !eventsB) return;

    CHECK_NEAR((*eventsA)[0].normal.y, 1.0f);
    CHECK_MSG(::test::nearly((*eventsB)[0].normal.y, -1.0f),
              "the second half of the pair must read the flipped normal");
}

static void testRepeatsWithinOneFrameAreOneTouch() {
    // The fixed step can run several times in a frame and the app concatenates
    // each step's contacts, so the same pair legitimately appears more than
    // once. That is one touch continuing, not several.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(a, b), makeContact(a, b), makeContact(a, b) });

    CHECK_EQ(tracker.CountFor(a), size_t{1});
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Enter));
}

static void testTriggersAreFlaggedAndStillReported() {
    entt::registry registry;
    const auto player = registry.create();
    const auto volume = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(player, volume, glm::vec3(0.0f, 1.0f, 0.0f), true) });

    const auto* events = tracker.For(player);
    CHECK(events != nullptr);
    if (!events) return;
    CHECK_EQ(events->size(), size_t{1});
    CHECK_MSG((*events)[0].isTrigger, "a trigger overlap must be reported AS a trigger");
}

static void testClearForgetsThePreviousFrame() {
    // Needed on Stop and on scene load. Carrying pairs across would report an
    // Exit for handles that have since been recycled into different entities.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(a, b) });
    tracker.Clear();

    CHECK_EQ(tracker.CountFor(a), size_t{0});

    // The next contact is an Enter again, not a Stay.
    tracker.Update({ makeContact(a, b) });
    CHECK_MSG(phaseOf(tracker, a, b) == static_cast<int>(ContactTracker::Phase::Enter),
              "after Clear the next touch must read as a fresh Enter");
}

static void testSeveralPartnersAreAllReported() {
    entt::registry registry;
    const auto centre = registry.create();
    const auto left = registry.create();
    const auto right = registry.create();

    ContactTracker tracker;
    tracker.Update({ makeContact(centre, left), makeContact(centre, right) });

    CHECK_EQ(tracker.CountFor(centre), size_t{2});
    CHECK_EQ(tracker.CountFor(left), size_t{1});
    CHECK_EQ(phaseOf(tracker, centre, left), static_cast<int>(ContactTracker::Phase::Enter));
    CHECK_EQ(phaseOf(tracker, centre, right), static_cast<int>(ContactTracker::Phase::Enter));
}

static void testATicksContactsAreThatTicksAlone() {
    // WHY THE CALLER MUST NOT ACCUMULATE. Enter/Stay/Exit is a diff between two
    // calls, so whatever a call covers is what the events end up being about -
    // and the app loop used to clear its contact list once per FRAME while
    // calling this once per TICK, so the second tick of a frame was handed the
    // first tick's contacts as well as its own.
    //
    // The effect, reproduced here by passing the two ticks together the way the
    // accumulating version did: a pair that touches and separates inside one
    // frame never reports Exit. The identical two ticks, one per frame, do.
    // Which of the two a game saw depended on how fast the machine was drawing.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();

    // Two ticks, delivered one per call, which is the contract.
    {
        ContactTracker perTick;
        perTick.Update({ makeContact(a, b) });     // tick 1: touching
        perTick.Update({});                        // tick 2: apart
        const auto* events = perTick.For(a);
        CHECK_MSG(events != nullptr && events->size() == 1, "tick 2 reports one event");
        if (events && events->size() == 1) {
            CHECK_MSG((*events)[0].phase == ContactTracker::Phase::Exit,
                      "and it is the Exit, because they came apart");
        }
    }

    // The same two ticks, accumulated into one call. The tick-1 contact is
    // still in the list, so the pair looks like it is still touching.
    {
        ContactTracker accumulated;
        accumulated.Update({ makeContact(a, b) });
        accumulated.Update({ makeContact(a, b) });  // tick 1's contact, carried
        const auto* events = accumulated.For(a);
        CHECK_MSG(events != nullptr && events->size() == 1, "one event either way");
        if (events && events->size() == 1) {
            CHECK_MSG((*events)[0].phase == ContactTracker::Phase::Stay,
                      "but it is Stay - the Exit the game needed never arrives");
        }
    }
}

static void testSortedExitsComeOutInAscendingPairOrder() {
    // Exit events are produced by walking the set of last tick's pairs, and a set
    // iterates in an order its C++ library chose - libstdc++, libc++ and MSVC
    // differ - while a script reads events by index. With the switch on they come
    // out in ascending pair order whatever the set did.
    entt::registry registry;
    const auto hub = registry.create();
    std::vector<entt::entity> others;
    for (int i = 0; i < 40; ++i) others.push_back(registry.create());

    // The pairs arrive in a scrambled order, so ascending is not the input order.
    std::vector<PhysicsSystem::Contact> touching;
    for (int i = 0; i < 40; ++i) {
        touching.push_back(makeContact(hub, others[static_cast<size_t>((i * 17) % 40)]));
    }

    ContactTracker tracker;
    tracker.SetSortedExits(true);
    tracker.Update(touching);
    tracker.Update({});

    const auto* events = tracker.For(hub);
    CHECK_MSG(events != nullptr, "the hub has events");
    if (events == nullptr) return;
    CHECK_EQ(events->size(), size_t{40});
    bool ascending = true;
    for (size_t i = 1; i < events->size(); ++i) {
        if (static_cast<uint32_t>((*events)[i].other) <= static_cast<uint32_t>((*events)[i - 1].other)) {
            ascending = false;
        }
    }
    CHECK_MSG(ascending, "with sorted exits on, the Exit events are in ascending order of the other entity");
    for (const auto& event : *events) CHECK(event.phase == ContactTracker::Phase::Exit);
}

static void testExitsAreStillReportedWithTheSwitchOff() {
    // The default path is untouched: the same events, in the set's own order. What
    // is pinned is that nothing is lost or duplicated, not the order.
    entt::registry registry;
    const auto hub = registry.create();
    std::vector<PhysicsSystem::Contact> touching;
    for (int i = 0; i < 20; ++i) touching.push_back(makeContact(hub, registry.create()));

    ContactTracker tracker;
    CHECK_MSG(!tracker.SortedExits(), "off by default");
    tracker.Update(touching);
    tracker.Update({});
    const auto* events = tracker.For(hub);
    CHECK_MSG(events != nullptr && events->size() == 20, "every pair reports its Exit once");
}

static void testAHeldTickReportsNoEdgesAndKeepsThePairsForTheNextRealTick() {
    // A WORLD HOLD (TimeControl): the engine's physics does not run, so nothing starts or stops touching, and the
    // tracker is not fed (an empty list would report Exit for every pair that is merely held). Layers still tick
    // under a hold and read the tracker through the registry, so what it holds on a held tick is what they see.
    // It used to hold the LAST real tick's events untouched: an Enter was delivered again on every held tick (up to
    // 3600 for a counted hold, without limit for an indefinite one), and a handler that plays a sound on Enter
    // played it each tick.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();
    const auto c = registry.create();
    ContactTracker tracker;

    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Enter));

    // The Enter was delivered by the tick that reported it. A held tick says the pair is STILL touching, and
    // nothing else: no edge, however many held ticks follow.
    for (int heldTick = 0; heldTick < 3; ++heldTick) {
        tracker.HoldTick();
        CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Stay));
        CHECK_EQ(phaseOf(tracker, b, a), static_cast<int>(ContactTracker::Phase::Stay));
        CHECK_EQ(tracker.CountFor(a), size_t{1});
    }

    // The pair set is untouched, so the first real tick after the hold diffs against what the hold began with:
    // the same contact is a Stay, not a second Enter.
    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Stay));

    // And a pair that came apart during the hold is reported by the first real tick as the Exit it is.
    tracker.HoldTick();
    tracker.HoldTick();
    tracker.Update({});
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Exit));
    CHECK_EQ(phaseOf(tracker, b, a), static_cast<int>(ContactTracker::Phase::Exit));

    // An Exit is an edge too: delivered once, and a held tick does not deliver it again. Nothing touches, so
    // nothing is reported at all.
    tracker.HoldTick();
    CHECK_MSG(tracker.For(a) == nullptr && tracker.For(b) == nullptr, "an Exit is not repeated on a held tick");
    CHECK_EQ(tracker.CountFor(a), size_t{0});
    CHECK_EQ(tracker.TrackedEntityCount(), size_t{0});
    // Apart through the hold, so touching again afterwards is a new Enter.
    tracker.Update({ makeContact(a, b) });
    CHECK_EQ(phaseOf(tracker, a, b), static_cast<int>(ContactTracker::Phase::Enter));

    // Pairs the hold did not begin with stay out of it: a held tick reports only what was already touching.
    ContactTracker other;
    other.Update({ makeContact(a, b), makeContact(b, c) });
    other.Update({ makeContact(a, b) });                    // b-c ends: Exit for b and c
    CHECK_EQ(phaseOf(other, b, c), static_cast<int>(ContactTracker::Phase::Exit));
    other.HoldTick();
    CHECK_EQ(phaseOf(other, a, b), static_cast<int>(ContactTracker::Phase::Stay));
    CHECK_MSG(other.For(c) == nullptr && phaseOf(other, b, c) == -1, "the Exit before the hold is not delivered again");

    // The normal and the trigger flag survive the hold, so a layer polling a Stay reads what it read before.
    ContactTracker normals;
    normals.Update({ makeContact(a, b, glm::vec3(1.0f, 0.0f, 0.0f), true) });
    normals.HoldTick();
    const auto* events = normals.For(a);
    CHECK(events != nullptr && events->size() == 1);
    if (events != nullptr && events->size() == 1) {
        CHECK((*events)[0].isTrigger);
        CHECK_EQ((*events)[0].normal.x, 1.0f);
        CHECK_EQ(static_cast<int>((*events)[0].phase), static_cast<int>(ContactTracker::Phase::Stay));
    }
}


// ---- S1: what an event carries -------------------------------------------------------------------------------------------------------------------------------------

static void testEventsCarryPointImpulseAndApproach() {
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();
    ContactTracker tracker;

    // One pair, reported by two physics substeps of the tick (the app concatenates them): the FIRST record decides the phase, the normal and the point; the impulses are
    // SUMMED (what was pushed with over the tick); the approach speed is the LARGEST.
    // (The larger closing speed is the FIRST record's, so a tracker that took the last one, or the first one, or the sum, is told apart by it: 7 against 5.)
    tracker.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 2.0f, 3.0f), 2.0f, 7.0f),
                     makeDetailed(a, b, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(9.0f, 9.0f, 9.0f), 3.0f, 5.0f) });
    const auto* first = eventOf(tracker, a, b);
    const auto* second = eventOf(tracker, b, a);
    CHECK(first != nullptr && second != nullptr);
    if (first == nullptr || second == nullptr) return;
    CHECK_EQ(static_cast<int>(first->phase), static_cast<int>(ContactTracker::Phase::Enter));
    CHECK_MSG(first->normal.y == 1.0f && first->normal.x == 0.0f, "the normal is the first record's");
    CHECK_MSG(first->point == glm::vec3(1.0f, 2.0f, 3.0f), "and so is the point");
    CHECK_MSG(first->impulse == 5.0f, "the impulses of the tick's records are summed: " + std::to_string(first->impulse));
    CHECK_MSG(first->approachSpeed == 7.0f, "the closing speed is the largest of them: " + std::to_string(first->approachSpeed));
    // The second half of the pair: the same place, push and speed; the normal turned round, as ever.
    CHECK_MSG(second->normal.y == -1.0f && second->normal.x == 0.0f, "the partner reads the flipped normal");
    CHECK_MSG(second->point == first->point && second->impulse == first->impulse && second->approachSpeed == first->approachSpeed,
              "and the same point, impulse and approach");

    // And the larger one may come later: three records of another pair, 2, 9, 4, report 9 (not the first, the last or the sum).
    ContactTracker peaks;
    peaks.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 1.0f, 2.0f), makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 1.0f, 9.0f),
                   makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 1.0f, 4.0f) });
    CHECK_MSG(eventOf(peaks, a, b) != nullptr && eventOf(peaks, a, b)->approachSpeed == 9.0f && eventOf(peaks, a, b)->impulse == 3.0f, "the peak of three records is 9 and their impulses sum to 3");

    // A later Stay carries its own tick's values and none of the Enter's.
    tracker.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(4.0f, 5.0f, 6.0f), 1.5f, 0.25f) });
    const auto* stay = eventOf(tracker, a, b);
    CHECK(stay != nullptr);
    if (stay != nullptr) {
        CHECK_EQ(static_cast<int>(stay->phase), static_cast<int>(ContactTracker::Phase::Stay));
        CHECK_MSG(stay->point == glm::vec3(4.0f, 5.0f, 6.0f) && stay->impulse == 1.5f && stay->approachSpeed == 0.25f, "a Stay reads its own tick");
    }

    // An Exit says nothing about where, how hard or how fast, as it says nothing of a direction.
    tracker.Update({});
    for (const auto& pair : {std::make_pair(a, b), std::make_pair(b, a)}) {
        const auto* exit = eventOf(tracker, pair.first, pair.second);
        CHECK(exit != nullptr);
        if (exit == nullptr) continue;
        CHECK_EQ(static_cast<int>(exit->phase), static_cast<int>(ContactTracker::Phase::Exit));
        CHECK_MSG(exit->point == glm::vec3(0.0f) && exit->impulse == 0.0f && exit->approachSpeed == 0.0f && exit->normal == glm::vec3(0.0f),
                  "an Exit carries a zero normal, point, impulse and approach speed");
    }
}

static void testTheMergeKeepsTheOrderTheEventsWereFirstSeenIn() {
    // Events per entity come out in the order the pairs were first seen, whatever later records of earlier pairs do: a merge that re-sorted, or moved a pair to where its LAST
    // record was, would change what a script reads by index.
    entt::registry registry;
    const auto hub = registry.create();
    const auto x = registry.create();
    const auto y = registry.create();
    const auto z = registry.create();
    ContactTracker tracker;
    tracker.Update({ makeContact(hub, y), makeContact(hub, x), makeContact(hub, y), makeContact(hub, z), makeContact(hub, x) });
    const auto* events = tracker.For(hub);
    CHECK(events != nullptr && events->size() == 3);
    if (events == nullptr || events->size() != 3) return;
    CHECK_MSG((*events)[0].other == y && (*events)[1].other == x && (*events)[2].other == z, "first-seen order: y, x, z");
}

static void testApproachMemoryIsHeldWhileClosingAndForgottenOnLeaving() {
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();
    const auto c = registry.create();
    const auto d = registry.create();
    ContactTracker tracker;

    // A pair on the approaching list for three ticks, closing at 8, 6 and 2 (the solver braking it), and then touching at the braked speed of 1: the Enter says 8.
    tracker.Update({}, { makeApproach(a, b, 8.0f) });
    tracker.Update({}, { makeApproach(a, b, 6.0f) });
    tracker.Update({}, { makeApproach(a, b, 2.0f) });
    CHECK_MSG(tracker.CountFor(a) == 0, "an approach alone is no event");
    tracker.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) });
    const auto* enter = eventOf(tracker, a, b);
    CHECK(enter != nullptr);
    if (enter != nullptr) {
        CHECK_EQ(static_cast<int>(enter->phase), static_cast<int>(ContactTracker::Phase::Enter));
        CHECK_MSG(enter->approachSpeed == 8.0f, "the Enter reports the speed from before the brake: " + std::to_string(enter->approachSpeed));
    }
    // The memory is spent by the Enter: a Stay reads its own tick, and so does a re-entry after an Exit.
    tracker.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 0.5f) });
    CHECK_MSG(eventOf(tracker, a, b)->approachSpeed == 0.5f, "a Stay does not read the memory");
    tracker.Update({});
    tracker.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 0.75f) });
    CHECK_MSG(eventOf(tracker, a, b)->approachSpeed == 0.75f, "after an Exit a new touch starts from nothing");

    // Approaching for two ticks, then in NEITHER list for a while, then touching. A pair the solver has stopped short has no reach (its margin is its own speed), so it can
    // be out of both lists for several ticks while it creeps in, and the memory has to outlast that: up to kApproachMemoryTicks silent ticks, and no longer.
    const auto silentThenTouch = [&](int silentTicks) {
        ContactTracker lapsed;
        lapsed.Update({}, { makeApproach(c, d, 9.0f) });
        lapsed.Update({}, { makeApproach(c, d, 2.0f) });
        for (int i = 0; i < silentTicks; ++i) {
            lapsed.Update({});
            CHECK_MSG(lapsed.TrackedEntityCount() == 0, "a silent tick is no event");
        }
        lapsed.Update({ makeDetailed(c, d, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) });
        const auto* event = eventOf(lapsed, c, d);
        return event != nullptr ? event->approachSpeed : -1.0f;
    };
    CHECK_MSG(silentThenTouch(0) == 9.0f, "touching the tick after the last record reads the peak, not the last record");
    CHECK_MSG(silentThenTouch(1) == 9.0f && silentThenTouch(5) == 9.0f, "and so does a pair that was out of sight for a few ticks");
    CHECK_MSG(silentThenTouch(ContactTracker::kApproachMemoryTicks) == 9.0f, "up to kApproachMemoryTicks ticks of silence");
    CHECK_MSG(silentThenTouch(ContactTracker::kApproachMemoryTicks + 1) == 1.0f, "and one more forgets it: the Enter reports only its own speed");

    // A record in the list again renews the memory (the silence is counted from the LAST record), at the larger speed.
    {
        ContactTracker renewed;
        renewed.Update({}, { makeApproach(c, d, 9.0f) });
        for (int i = 0; i < ContactTracker::kApproachMemoryTicks; ++i) renewed.Update({});
        renewed.Update({}, { makeApproach(c, d, 3.0f) });
        for (int i = 0; i < ContactTracker::kApproachMemoryTicks; ++i) renewed.Update({});
        renewed.Update({ makeDetailed(c, d, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) });
        CHECK_MSG(eventOf(renewed, c, d)->approachSpeed == 9.0f, "a later record renews the memory without lowering it");
    }

    // Approaching and then leaving without touching reports nothing, and once the memory has lapsed nothing is left of it.
    ContactTracker left;
    left.Update({}, { makeApproach(a, c, 9.0f) });
    left.Update({});
    CHECK_MSG(left.CountFor(a) == 0 && left.CountFor(c) == 0 && left.TrackedEntityCount() == 0, "an approach that never touched is not an event of any kind");
    for (int i = 0; i < ContactTracker::kApproachMemoryTicks + 2; ++i) left.Update({});
    left.Update({ makeDetailed(a, c, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 2.0f) });
    CHECK_MSG(eventOf(left, a, c)->approachSpeed == 2.0f, "and leaves nothing behind");

    // In the contact list and the approaching list in the SAME tick as a Stay: the memory has nothing to say about a pair that is already touching, and it is not carried.
    ContactTracker staying;
    staying.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 3.0f) });
    staying.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 0.5f) }, { makeApproach(a, b, 20.0f) });
    CHECK_MSG(eventOf(staying, a, b)->approachSpeed == 0.5f && eventOf(staying, a, b)->phase == ContactTracker::Phase::Stay, "a Stay ignores a record of the same tick");
    staying.Update({});
    staying.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) });
    CHECK_MSG(eventOf(staying, a, b)->approachSpeed == 1.0f, "and was not remembered for a later Enter");

    // In the SAME tick as the Enter (the app concatenates substeps: the first one approaches, the second touches): the larger wins.
    ContactTracker together;
    together.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) }, { makeApproach(a, b, 12.0f), makeApproach(b, a, 4.0f) });
    CHECK_MSG(eventOf(together, a, b)->approachSpeed == 12.0f, "an approach of the same tick counts for the Enter");

    // Clear() drops it all, and the pair set with it.
    ContactTracker cleared;
    cleared.Update({}, { makeApproach(a, b, 8.0f) });
    cleared.Clear();
    cleared.Update({ makeDetailed(a, b, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 0.0f, 1.0f) });
    CHECK_MSG(eventOf(cleared, a, b)->approachSpeed == 1.0f, "Clear forgets what a pair was closing at");

    // A held tick is not a tick of physics: it does not age the memory, and it reports no impulse or closing speed on the Stay it makes of an Enter.
    ContactTracker held;
    held.Update({}, { makeApproach(c, d, 8.0f) });
    held.HoldTick();
    held.HoldTick();
    held.Update({ makeDetailed(c, d, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 2.5f, 1.0f) });
    CHECK_MSG(eventOf(held, c, d)->approachSpeed == 8.0f && eventOf(held, c, d)->impulse == 2.5f, "a world hold does not age the approach memory (and the Enter has an impulse to lose)");
    held.HoldTick();
    const auto* heldStay = eventOf(held, c, d);
    CHECK(heldStay != nullptr);
    if (heldStay != nullptr) {
        CHECK_EQ(static_cast<int>(heldStay->phase), static_cast<int>(ContactTracker::Phase::Stay));
        CHECK_MSG(heldStay->approachSpeed == 0.0f && heldStay->impulse == 0.0f, "no physics ran in a held tick: nothing was pushed and nothing closed");
    }
}

static void testAnExitRemembersThatTheTouchWasATrigger() {
    // The Exit of a pair used to be reported as isTrigger = false whatever the pair was: nothing is touching, so there is no contact to read the flag from, and the
    // tracker hard-coded it. A script that tells a volume's exit from a solid's by that flag could not. It is now what the LAST tick that touched said.
    entt::registry registry;
    const auto player = registry.create();
    const auto zone = registry.create();
    const auto wall = registry.create();
    const auto switching = registry.create();
    ContactTracker tracker;

    tracker.Update({ makeContact(player, zone, glm::vec3(0.0f, 1.0f, 0.0f), true), makeContact(player, wall) });
    tracker.Update({});
    for (const auto& pair : {std::make_pair(player, zone), std::make_pair(zone, player)}) {
        const auto* exit = eventOf(tracker, pair.first, pair.second);
        CHECK(exit != nullptr && exit->phase == ContactTracker::Phase::Exit);
        CHECK_MSG(exit != nullptr && exit->isTrigger, "both halves of a trigger pair's Exit say it was a trigger");
    }
    for (const auto& pair : {std::make_pair(player, wall), std::make_pair(wall, player)}) {
        const auto* exit = eventOf(tracker, pair.first, pair.second);
        CHECK(exit != nullptr && exit->phase == ContactTracker::Phase::Exit);
        CHECK_MSG(exit != nullptr && !exit->isTrigger, "and a solid pair's Exit says it was not");
    }

    // The flag of the last tick that touched, not the first: a collider whose trigger flag was turned off while it overlapped something exits as the solid it had become.
    tracker.Update({ makeContact(player, switching, glm::vec3(0.0f, 1.0f, 0.0f), true) });
    tracker.Update({ makeContact(player, switching, glm::vec3(0.0f, 1.0f, 0.0f), false) });
    tracker.Update({});
    CHECK_MSG(eventOf(tracker, player, switching) != nullptr && !eventOf(tracker, player, switching)->isTrigger, "an Exit carries the flag of the last tick the pair touched");

    // A held tick in between does not forget it; Clear does (the pairs are gone with it, and so is any Exit).
    ContactTracker held;
    held.Update({ makeContact(player, zone, glm::vec3(0.0f, 1.0f, 0.0f), true) });
    held.HoldTick();
    held.Update({});
    CHECK_MSG(eventOf(held, player, zone) != nullptr && eventOf(held, player, zone)->isTrigger, "a world hold between the touch and the Exit keeps the flag");
    // And a pair that touches again after an Exit does not inherit the old flag.
    held.Update({ makeContact(player, zone, glm::vec3(0.0f, 1.0f, 0.0f), false) });
    held.Update({});
    CHECK_MSG(eventOf(held, player, zone) != nullptr && !eventOf(held, player, zone)->isTrigger, "a pair that touches again as a solid exits as one");
}

static void testAContactWithNoEntityIsIgnoredAndTheRestAreNot() {
    // A contact (or an approaching record) naming no entity is skipped whole: no event for anybody, no entry in any set, and the contacts beside it are as they were.
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();
    ContactTracker tracker;
    tracker.Update({ makeContact(entt::null, a), makeContact(a, b), makeContact(b, entt::null) }, { makeApproach(entt::null, b, 5.0f) });
    CHECK_MSG(tracker.CountFor(a) == 1 && tracker.CountFor(b) == 1 && tracker.TrackedEntityCount() == 2, "only the pair of two real entities is an event");
    tracker.Update({});
    CHECK_MSG(tracker.CountFor(a) == 1 && tracker.CountFor(b) == 1 && phaseOf(tracker, a, b) == static_cast<int>(ContactTracker::Phase::Exit), "and only it exits");
}

static void testDefaultExitOrderIsUnchanged() {
    // THE ORDER RECORDINGS DEPEND ON. With sortedContactExits off, Exit events come out in the iteration order of the SET of last tick's pairs, which differs between C++
    // libraries and is the order every recording on disk was made against. So the reference here is the same operations on a plain unordered_set<uint64_t> of the same keys,
    // built the same way (a set that is cleared and refilled every tick, and copy-assigned to the previous one), on whatever library runs this test: the tracker's Exit order
    // must be that set's, however much new state the tracker has grown. A control: it passes on the tracker before S1's members as well.
    entt::registry registry;
    const auto hub = registry.create();
    std::vector<entt::entity> others;
    for (int i = 0; i < 40; ++i) others.push_back(registry.create());

    const auto keyOf = [](entt::entity x, entt::entity y) {
        auto lo = static_cast<uint64_t>(entt::to_integral(x));
        auto hi = static_cast<uint64_t>(entt::to_integral(y));
        if (lo > hi) std::swap(lo, hi);
        return (lo << 32) | hi;
    };

    ContactTracker tracker;
    std::unordered_set<uint64_t> current;
    std::unordered_set<uint64_t> previous;
    const auto tick = [&](const std::vector<PhysicsSystem::Contact>& touching, const std::vector<PhysicsSystem::Contact>& approaching, std::vector<uint64_t>& exits) {
        exits.clear();
        current.clear();
        for (const auto& contact : touching) current.insert(keyOf(contact.a, contact.b));
        for (const uint64_t key : previous) {
            if (!current.count(key)) exits.push_back(key);
        }
        previous = current;
        tracker.Update(touching, approaching);
    };

    // Tick 1: 40 pairs entered in a scrambled order. Tick 2: ten of them stay (with an approach list and records of both kinds in play). Tick 3: nothing: the rest exit.
    std::vector<PhysicsSystem::Contact> touching;
    for (int i = 0; i < 40; ++i) touching.push_back(makeDetailed(hub, others[static_cast<size_t>((i * 17) % 40)], glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f), 1.0f, 2.0f, i % 3 == 0));
    std::vector<uint64_t> exits;
    tick(touching, {}, exits);

    std::vector<PhysicsSystem::Contact> some(touching.begin(), touching.begin() + 10);
    tick(some, { makeApproach(hub, others[39], 9.0f) }, exits);
    CHECK_MSG(exits.size() == 30, "thirty pairs ended on the second tick");
    {
        const auto* events = tracker.For(hub);
        std::vector<entt::entity> got;
        if (events != nullptr) {
            for (const auto& event : *events) {
                if (event.phase == ContactTracker::Phase::Exit) got.push_back(event.other);
            }
        }
        std::vector<entt::entity> expected;
        for (const uint64_t key : exits) {
            const auto low = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
            const auto high = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));
            expected.push_back(low == hub ? high : low);
        }
        CHECK_MSG(got == expected, "the Exit events are in the order the reference set iterates its keys");
    }

    tick({}, {}, exits);
    CHECK_MSG(exits.size() == 10, "and the ten that were left");
    const auto* events = tracker.For(hub);
    std::vector<entt::entity> got;
    if (events != nullptr) {
        for (const auto& event : *events) got.push_back(event.other);
    }
    std::vector<entt::entity> expected;
    for (const uint64_t key : exits) {
        const auto low = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
        const auto high = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));
        expected.push_back(low == hub ? high : low);
    }
    CHECK_MSG(got == expected, "again, on the third tick");
}

// ---- S2: floor, wall, ceiling ----------------------------------------------------------------------------------------------------------------------------------

// The same scene through the two sources a game can hold: the contact list of the tick (the exact one) and the events the tracker builds from it for the entity (one tick old for a layer).
// The surface normal points from the obstacle toward the body: -normal of a contact where the body is `a`, +normal where it is `b`, and -event.normal for EVERY event, which already points
// away from its reader. Applied twice, the sign would flip twice, which is the mistake this holds the two overloads against each other for.
static glm::vec3 slopeNormal(float degrees) {
    const float radians = glm::radians(degrees);
    return glm::vec3(std::sin(radians), std::cos(radians), 0.0f);   // tilted from up toward +x
}

static ContactSurface::Surfaces throughTracker(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity self, float limit) {
    ContactTracker tracker;
    tracker.Update(contacts);
    const auto* events = tracker.For(self);
    return events != nullptr ? ContactSurface::Classify(*events, glm::vec3(0.0f, 1.0f, 0.0f), limit) : ContactSurface::Surfaces{};
}

static ContactSurface::Surfaces throughTrackerWith(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity self, float limit, const entt::registry* ids) {
    ContactTracker tracker;
    tracker.Update(contacts);
    const auto* events = tracker.For(self);
    return events != nullptr ? ContactSurface::Classify(*events, glm::vec3(0.0f, 1.0f, 0.0f), limit, ids) : ContactSurface::Surfaces{};
}

static bool sameSurfaces(const ContactSurface::Surfaces& a, const ContactSurface::Surfaces& b) {
    return a.floor == b.floor && a.wall == b.wall && a.ceiling == b.ceiling && a.floorEntity == b.floorEntity &&
           glm::length(a.floorNormal - b.floorNormal) < 1.0e-6f && glm::length(a.wallNormal - b.wallNormal) < 1.0e-6f;
}

static void testContactSurfaceClassifiesFloorWallCeiling() {
    entt::registry registry;
    const entt::entity self = registry.create();
    const entt::entity floorA = registry.create();
    const entt::entity floorB = registry.create();
    const entt::entity wall = registry.create();
    const entt::entity ceiling = registry.create();
    const entt::entity other = registry.create();
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const float limit = 46.0f;

    // A box on a floor, self as `a` (the floor is above `a`'s -y, so the normal a -> b is -y) and self as `b`.
    {
        const auto asA = ContactSurface::Classify({makeContact(self, floorA, glm::vec3(0.0f, -1.0f, 0.0f))}, self, up, limit);
        CHECK_MSG(asA.floor && !asA.wall && !asA.ceiling, "a floor under self as a: floor only");
        CHECK_MSG(glm::length(asA.floorNormal - up) < 1.0e-6f && asA.floorEntity == floorA, "its normal points up, from the floor toward self, and it names the floor");
        const auto asB = ContactSurface::Classify({makeContact(floorA, self, up)}, self, up, limit);
        CHECK_MSG(sameSurfaces(asA, asB) || (asB.floor && glm::length(asB.floorNormal - up) < 1.0e-6f && asB.floorEntity == floorA), "the same floor with self as b: the same answer");
    }
    // A wall on +x: the normal a -> b is +x for self as a, and the surface normal is -x.
    {
        const auto result = ContactSurface::Classify({makeContact(self, wall, glm::vec3(1.0f, 0.0f, 0.0f))}, self, up, limit);
        CHECK_MSG(!result.floor && result.wall && !result.ceiling, "a wall on the right: wall only");
        CHECK_MSG(glm::length(result.wallNormal - glm::vec3(-1.0f, 0.0f, 0.0f)) < 1.0e-6f, "its normal points back at self (-x)");
        CHECK_MSG(result.floorEntity == entt::null && result.floorNormal == glm::vec3(0.0f), "and there is no floor to name");
    }
    // A ceiling: a -> b is +y, so the surface normal is -y.
    {
        const auto result = ContactSurface::Classify({makeContact(self, ceiling, up)}, self, up, limit);
        CHECK_MSG(!result.floor && !result.wall && result.ceiling, "a ceiling over self: ceiling only");
    }
    // A 30 degree slope under self is a floor, a 60 degree one is a wall, at the 46 degree limit; a slope of 46 + a hair is a wall.
    {
        const auto gentle = ContactSurface::Classify({makeContact(floorA, self, slopeNormal(30.0f))}, self, up, limit);
        CHECK_MSG(gentle.floor && !gentle.wall, "30 degrees is a floor at the 46 degree limit");
        const auto steep = ContactSurface::Classify({makeContact(floorA, self, slopeNormal(60.0f))}, self, up, limit);
        CHECK_MSG(!steep.floor && steep.wall, "60 degrees is a wall");
        CHECK_MSG(ContactSurface::Classify({makeContact(floorA, self, slopeNormal(45.0f))}, self, up, 46.0f).floor, "a 45 degree tile is walkable at the default 46 (the reason it is not 45)");
        CHECK_MSG(ContactSurface::Classify({makeContact(floorA, self, slopeNormal(47.0f))}, self, up, 46.0f).wall, "47 degrees is a wall at 46");
        CHECK_MSG(ContactSurface::Classify({makeContact(floorA, self, slopeNormal(60.0f))}, self, up, 70.0f).floor, "and 60 is a floor when the limit is 70");
        CHECK_MSG(ContactSurface::Classify({makeContact(self, floorA, -glm::vec3(0.0f, 0.8660254f, 0.5f))}, self, up, limit).floor, "a normal a -> b tilted 30 degrees off straight down is a floor for self as a");
    }
    // Triggers, other pairs and nothing: no surfaces.
    {
        CHECK_MSG(!ContactSurface::Classify({makeContact(self, floorA, glm::vec3(0.0f, -1.0f, 0.0f), true)}, self, up, limit).floor, "a trigger is not a surface");
        CHECK_MSG(!ContactSurface::Classify({makeContact(other, floorA, up)}, self, up, limit).floor, "a contact between two other entities is not self's");
        const auto none = ContactSurface::Classify(std::vector<PhysicsSystem::Contact>{}, self, up, limit);
        CHECK_MSG(!none.floor && !none.wall && !none.ceiling && none.floorEntity == entt::null, "no contacts, no surfaces");
        CHECK_MSG(!ContactSurface::Classify({makeContact(self, floorA, glm::vec3(0.0f))}, self, up, limit).floor, "a zero normal is skipped");
        CHECK_MSG(!ContactSurface::Classify({makeContact(self, floorA, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f))}, self, up, limit).floor, "a NaN normal is skipped");
    }

    // Everything at once, in every order of the list: the floor chosen is the one with the largest dot (the flatter), the wall the most vertical; two equal floors go to the lower entity.
    {
        std::vector<PhysicsSystem::Contact> all = {
            makeContact(floorA, self, slopeNormal(20.0f)),
            makeContact(floorB, self, up),
            makeContact(wall, self, glm::vec3(-1.0f, 0.0f, 0.0f)),
            makeContact(self, ceiling, up),
            makeContact(other, self, glm::vec3(-0.9f, 0.43588987f, 0.0f)),   // a steep slope, 64 degrees from up: a wall, but not the most vertical
        };
        const auto reference = ContactSurface::Classify(all, self, up, limit);
        CHECK_MSG(reference.floor && reference.wall && reference.ceiling, "a floor, a wall and a ceiling together set all three flags");
        CHECK_MSG(reference.floorEntity == floorB && glm::length(reference.floorNormal - up) < 1.0e-6f, "the flattest floor is the floor");
        CHECK_MSG(glm::length(reference.wallNormal - glm::vec3(-1.0f, 0.0f, 0.0f)) < 1.0e-6f, "and the most vertical wall is the wall");
        bool everyOrderAgrees = true;
        std::vector<size_t> order = {0, 1, 2, 3, 4};
        do {
            std::vector<PhysicsSystem::Contact> shuffled;
            for (const size_t i : order) shuffled.push_back(all[i]);
            everyOrderAgrees = everyOrderAgrees && sameSurfaces(ContactSurface::Classify(shuffled, self, up, limit), reference);
        } while (std::next_permutation(order.begin(), order.end()));
        CHECK_MSG(everyOrderAgrees, "the answer is the same for all 120 orders of the list");

        std::vector<PhysicsSystem::Contact> equal = {makeContact(floorB, self, up), makeContact(floorA, self, up)};
        const entt::entity lower = floorA < floorB ? floorA : floorB;
        CHECK_MSG(ContactSurface::Classify(equal, self, up, limit).floorEntity == lower, "two equal floors: the lower entity index");
        std::swap(equal[0], equal[1]);
        CHECK_MSG(ContactSurface::Classify(equal, self, up, limit).floorEntity == lower, "in either order");

        // Two equally vertical walls: the lower entity's, whichever the list names first.
        std::vector<PhysicsSystem::Contact> walls = {makeContact(wall, self, glm::vec3(-1.0f, 0.0f, 0.0f)), makeContact(other, self, glm::vec3(0.0f, 0.0f, -1.0f))};
        const glm::vec3 lowerWallNormal = wall < other ? glm::vec3(-1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, -1.0f);
        CHECK_MSG(glm::length(ContactSurface::Classify(walls, self, up, limit).wallNormal - lowerWallNormal) < 1.0e-6f, "two equally vertical walls: the lower entity's normal");
        std::swap(walls[0], walls[1]);
        CHECK_MSG(glm::length(ContactSurface::Classify(walls, self, up, limit).wallNormal - lowerWallNormal) < 1.0e-6f, "in either order");
    }

    // THE TRACKER'S EVENTS say the same through the other overload, for self as a and as b, every scene above.
    {
        const std::vector<std::vector<PhysicsSystem::Contact>> scenes = {
            {makeContact(self, floorA, glm::vec3(0.0f, -1.0f, 0.0f))},
            {makeContact(floorA, self, up)},
            {makeContact(self, wall, glm::vec3(1.0f, 0.0f, 0.0f))},
            {makeContact(wall, self, glm::vec3(-1.0f, 0.0f, 0.0f))},
            {makeContact(self, ceiling, up)},
            {makeContact(floorA, self, slopeNormal(30.0f))},
            {makeContact(floorA, self, slopeNormal(60.0f))},
            {makeContact(floorA, self, slopeNormal(20.0f)), makeContact(floorB, self, up), makeContact(wall, self, glm::vec3(-1.0f, 0.0f, 0.0f)), makeContact(self, ceiling, up)},
            {makeContact(self, floorA, glm::vec3(0.0f, -1.0f, 0.0f), true)},
        };
        for (size_t i = 0; i < scenes.size(); ++i) {
            const auto exact = ContactSurface::Classify(scenes[i], self, up, limit);
            const auto viaTracker = throughTracker(scenes[i], self, limit);
            CHECK_MSG(sameSurfaces(exact, viaTracker), "scene " + std::to_string(i) + ": the events built from the same contacts give the same flags, normals and floor");
        }
        // The point of the cases: a sign applied twice would call the floor a ceiling.
        const auto floorOnly = throughTracker(scenes[0], self, limit);
        CHECK_MSG(floorOnly.floor && !floorOnly.ceiling, "a floor under self is a floor through the tracker, not a ceiling");
    }

    // An Exit event is apart and has no normal: skipped. A tracker tick with nothing after one that touched.
    {
        ContactTracker tracker;
        tracker.Update({makeContact(self, floorA, glm::vec3(0.0f, -1.0f, 0.0f))});
        tracker.Update({});
        const auto* events = tracker.For(self);
        CHECK_MSG(events != nullptr && events->size() == 1 && (*events)[0].phase == ContactTracker::Phase::Exit, "the control: the second tick reports an Exit");
        if (events != nullptr) {
            const auto result = ContactSurface::Classify(*events, up, limit);
            CHECK_MSG(!result.floor && !result.wall && !result.ceiling, "an Exit event is not a surface");
        }
    }

    // An Exit event that carries a normal (a hand-built one: the tracker gives a zero normal) is still not a surface, and neither is a zero or NaN normal of a LIVE event: no floor, no wall.
    {
        ContactTracker::Event exiting;
        exiting.other = floorA;
        exiting.normal = glm::vec3(0.0f, -1.0f, 0.0f);
        exiting.phase = ContactTracker::Phase::Exit;
        const auto result = ContactSurface::Classify(std::vector<ContactTracker::Event>{exiting}, up, limit);
        CHECK_MSG(!result.floor && !result.wall && !result.ceiling, "an Exit event with a normal is not a surface");
        ContactTracker::Event nothing;
        nothing.other = floorA;
        nothing.normal = glm::vec3(0.0f);
        nothing.phase = ContactTracker::Phase::Stay;
        ContactTracker::Event broken = nothing;
        broken.normal = glm::vec3(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f);
        const auto neither = ContactSurface::Classify(std::vector<ContactTracker::Event>{nothing, broken}, up, limit);
        CHECK_MSG(!neither.floor && !neither.wall && !neither.ceiling, "a live event with a zero or a NaN normal is not a surface of any kind");
        const auto zeroContact = ContactSurface::Classify({makeContact(self, floorA, glm::vec3(0.0f))}, self, up, limit);
        CHECK_MSG(!zeroContact.wall, "a zero normal of a contact is not a wall either");
    }

    // A surface EXACTLY at the limit is a floor (>=): the normal whose dot with up is the cosine, to the bit, and the one a float below it is a wall.
    {
        const float cosine = ContactSurface::SlopeCosine(46.0f);
        const glm::vec3 atTheLimit(std::sqrt(1.0f - cosine * cosine), cosine, 0.0f);
        CHECK_MSG(ContactSurface::KindOf(atTheLimit, up, cosine) == ContactSurface::Kind::Floor, "a normal exactly at the limit is a floor");
        const glm::vec3 justSteeper(atTheLimit.x, std::nextafter(cosine, 0.0f), 0.0f);
        CHECK_MSG(ContactSurface::KindOf(justSteeper, up, cosine) == ContactSurface::Kind::Wall, "and one float steeper is a wall");
        const glm::vec3 ceilingAtTheLimit(atTheLimit.x, -cosine, 0.0f);
        CHECK_MSG(ContactSurface::KindOf(ceilingAtTheLimit, up, cosine) == ContactSurface::Kind::Ceiling, "the same on the ceiling side");
    }

    // The limit is cosine-d ONCE by DetMath, with 0..89 degrees, and a NaN is the default.
    CHECK_MSG(ContactSurface::SlopeCosine(46.0f) == DetMath::cos(glm::radians(46.0f)), "the slope limit is DetMath::cos of the limit in radians");
    CHECK_MSG(ContactSurface::SlopeCosine(120.0f) == ContactSurface::SlopeCosine(89.0f) && ContactSurface::SlopeCosine(-5.0f) == ContactSurface::SlopeCosine(0.0f), "held to 0..89");
    CHECK_MSG(ContactSurface::SlopeCosine(std::numeric_limits<float>::quiet_NaN()) == ContactSurface::SlopeCosine(46.0f), "a NaN limit is 46");
    const float cosine = ContactSurface::SlopeCosine(46.0f);
    CHECK_MSG(ContactSurface::KindOf(slopeNormal(30.0f), up, cosine) == ContactSurface::Kind::Floor && ContactSurface::KindOf(slopeNormal(80.0f), up, cosine) == ContactSurface::Kind::Wall &&
              ContactSurface::KindOf(-up, up, cosine) == ContactSurface::Kind::Ceiling, "KindOf names a single normal");
    CHECK_MSG(ContactSurface::KindOf(up, glm::vec3(0.0f), cosine) == ContactSurface::Kind::Floor, "a zero up is +y");
    // A different up: a game that walks on a wall.
    CHECK_MSG(ContactSurface::Classify({makeContact(self, wall, glm::vec3(1.0f, 0.0f, 0.0f))}, self, glm::vec3(-1.0f, 0.0f, 0.0f), limit).floor, "with up = -x the wall at +x is the floor");
}

// Review pass of S2: the index is a SLOT, and slots are reused, so two registries that hold the same world (the same stable ids on the same data) in different slots chose another floor
// and another wall by the index rule. Given the registry, a tie is ordered by EntityIds::Before: an id first, the index only between entities with none.
static void testATieBetweenTwoSurfacesFollowsTheStableIdWhenTheRegistryIsGiven() {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const float limit = 46.0f;
    entt::registry registry;
    const entt::entity self = registry.create();
    const entt::entity slotOne = registry.create();    // the lower index, the HIGHER id
    const entt::entity slotTwo = registry.create();    // the higher index, the LOWER id
    const entt::entity slotThree = registry.create();  // no id at all
    registry.emplace<IdComponent>(slotOne).value = 20u;
    registry.emplace<IdComponent>(slotTwo).value = 10u;

    // Two equal floors, both orders of the list, every overload.
    std::vector<PhysicsSystem::Contact> floors = {makeContact(slotOne, self, up), makeContact(slotTwo, self, up)};
    CHECK_MSG(ContactSurface::Classify(floors, self, up, limit).floorEntity == slotOne, "without a registry two equal floors go to the lower index, as they always did");
    CHECK_MSG(ContactSurface::Classify(floors, self, up, limit, &registry).floorEntity == slotTwo, "with the registry they go to the lower id, which is the entity in the HIGHER slot");
    std::swap(floors[0], floors[1]);
    CHECK_MSG(ContactSurface::Classify(floors, self, up, limit, &registry).floorEntity == slotTwo, "in either order of the list");
    CHECK_MSG(throughTrackerWith(floors, self, limit, &registry).floorEntity == slotTwo, "and through the tracker's events");
    CHECK_MSG(throughTrackerWith(floors, self, limit, nullptr).floorEntity == slotOne, "which without the registry are the index's");

    // An entity with an id comes before one without, whatever the slots; two without are by index.
    std::vector<PhysicsSystem::Contact> mixed = {makeContact(slotThree, self, up), makeContact(slotOne, self, up)};
    CHECK_MSG(ContactSurface::Classify(mixed, self, up, limit, &registry).floorEntity == slotOne, "an id before none (slot three has none and the highest index; slot one has an id)");
    const entt::entity bare = registry.create();
    std::vector<PhysicsSystem::Contact> bareOnes = {makeContact(bare, self, up), makeContact(slotThree, self, up)};
    CHECK_MSG(ContactSurface::Classify(bareOnes, self, up, limit, &registry).floorEntity == slotThree, "and between two with none the lower index");

    // Two equally vertical walls.
    std::vector<PhysicsSystem::Contact> walls = {makeContact(slotOne, self, glm::vec3(-1.0f, 0.0f, 0.0f)), makeContact(slotTwo, self, glm::vec3(0.0f, 0.0f, -1.0f))};
    const glm::vec3 byIndex(-1.0f, 0.0f, 0.0f), byId(0.0f, 0.0f, -1.0f);
    CHECK_MSG(glm::length(ContactSurface::Classify(walls, self, up, limit).wallNormal - byIndex) < 1.0e-6f, "two equally vertical walls without the registry: the lower index's");
    CHECK_MSG(glm::length(ContactSurface::Classify(walls, self, up, limit, &registry).wallNormal - byId) < 1.0e-6f, "with it: the lower id's");
    std::swap(walls[0], walls[1]);
    CHECK_MSG(glm::length(ContactSurface::Classify(walls, self, up, limit, &registry).wallNormal - byId) < 1.0e-6f, "in either order of the list");
}

static void runTests() {
    testATieBetweenTwoSurfacesFollowsTheStableIdWhenTheRegistryIsGiven();
    testContactSurfaceClassifiesFloorWallCeiling();
    testAHeldTickReportsNoEdgesAndKeepsThePairsForTheNextRealTick();
    testATicksContactsAreThatTicksAlone();
    testFirstTouchIsEnterAndThenStay();
    testSeparationIsReportedOnceAsExit();
    testPairOrderDoesNotRestartTheContact();
    testTheNormalPointsAwayFromWhoeverAsks();
    testRepeatsWithinOneFrameAreOneTouch();
    testTriggersAreFlaggedAndStillReported();
    testClearForgetsThePreviousFrame();
    testSeveralPartnersAreAllReported();
    testSortedExitsComeOutInAscendingPairOrder();
    testExitsAreStillReportedWithTheSwitchOff();

    // S1.
    testEventsCarryPointImpulseAndApproach();
    testTheMergeKeepsTheOrderTheEventsWereFirstSeenIn();
    testApproachMemoryIsHeldWhileClosingAndForgottenOnLeaving();
    testDefaultExitOrderIsUnchanged();
    testAnExitRemembersThatTheTouchWasATrigger();
    testAContactWithNoEntityIsIgnoredAndTheRestAreNot();
}

TEST_MAIN("test_contacts", 275)
