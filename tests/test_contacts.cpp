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
#include "core/ContactTracker.hpp"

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

static void runTests() {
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
}

TEST_MAIN("test_contacts", 16)
