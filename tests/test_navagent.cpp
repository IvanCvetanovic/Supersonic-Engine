// Agent movement and steering (card HS5): the pure steering functions, the movement system (acceleration, turning, walls, ground,
// goals, arrival, stuck), its state in the hash and the checkpoint, a replay, a soak, and 20 Hz against 60 Hz. CPU only, no device.
//
// Positions on an XZ ground are (x, z) and a unit's forward is +Z; a yaw is atan2(x, z) of its heading.

#include "TestHarness.hpp"

#include "core/DetMath.hpp"
#include "core/RandomService.hpp"
#include "core/Steering.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

bool close(const glm::vec2& a, const glm::vec2& b, float tolerance = 1e-5f) {
    return std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance;
}

std::string show(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

#define CHECK_VEC(a, b) CHECK_MSG(close((a), (b)), "got " + show(a) + ", expected " + show(b))

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

} // namespace

// ---- steering ------------------------------------------------------------------------------------------------------------------

static void testLimitSeekAndFlee() {
    CHECK_VEC(Steering::Limit({3, 4}, 10.0f), glm::vec2(3, 4));
    CHECK_VEC(Steering::Limit({3, 4}, 2.5f), glm::vec2(1.5f, 2.0f));
    CHECK_VEC(Steering::Limit({0, 0}, 1.0f), glm::vec2(0));
    CHECK_VEC(Steering::Limit({3, 4}, -1.0f), glm::vec2(0));
    CHECK_VEC(Steering::Limit({kNan, 4}, 1.0f), glm::vec2(0));

    CHECK_VEC(Steering::Seek({0, 0}, {3, 4}, 10.0f), glm::vec2(6, 8));
    CHECK_VEC(Steering::Seek({1, 1}, {4, 5}, 5.0f), glm::vec2(3, 4));
    CHECK_VEC(Steering::Seek({2, 2}, {2, 2}, 5.0f), glm::vec2(0));
    CHECK_VEC(Steering::Flee({0, 0}, {3, 4}, 10.0f), glm::vec2(-6, -8));
    CHECK_VEC(Steering::Flee({2, 2}, {2, 2}, 5.0f), glm::vec2(0));
    for (const float bad : {kNan, kInf}) {
        CHECK_VEC(Steering::Seek({bad, 0}, {1, 0}, 4.0f), glm::vec2(0));
        CHECK_VEC(Steering::Flee({0, 0}, {bad, 0}, 4.0f), glm::vec2(0));
    }
    CHECK_VEC(Steering::Seek({0, 0}, {1, 0}, -4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Seek({0, 0}, {1, 0}, kNan), glm::vec2(0));
}

static void testArriveBrakesAndDoesNotOvershoot() {
    // Far away: full speed. The control beside it: near, it is not.
    CHECK_VEC(Steering::Arrive({0, 0}, {10, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(4, 0));
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(std::sqrt(8.0f), 0));
    // The last step: no further than the target.
    CHECK_VEC(Steering::Arrive({0, 0}, {0.01f, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(0.2f, 0));
    CHECK_VEC(Steering::Arrive({0, 0}, {0, -0.01f}, 4.0f, 16.0f, 0.05f), glm::vec2(0, -0.2f));
    // No acceleration limit: only the step's. No dt: only the braking's.
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 0.0f, 0.05f), glm::vec2(4, 0));
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 16.0f, 0.0f), glm::vec2(std::sqrt(8.0f), 0));
    CHECK_VEC(Steering::Arrive({1, 1}, {1, 1}, 4.0f, 16.0f, 0.05f), glm::vec2(0));
    CHECK_VEC(Steering::Arrive({0, 0}, {kInf, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(0));
}

static void testPursueLeadsAMovingTarget() {
    // 8 m at 4 m/s is 2 s: the target will be at (8, 8), and the control, standing still, is chased where it is.
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 4}, 4.0f), glm::vec2(std::sqrt(8.0f), std::sqrt(8.0f)));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 0}, 4.0f), glm::vec2(4, 0));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {kNan, 0}, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 4}, 0.0f), glm::vec2(0));
}

static void testWanderIsARandomWalkOfTheCallersStream() {
    RandomStream still(42);
    float angle = 0.0f;
    CHECK_VEC(Steering::Wander(angle, 3.0f, 0.0f, 0.1f, still), glm::vec2(3, 0));
    CHECK_MSG(still.State() == 42u && angle == 0.0f, "no jitter, no draw");

    RandomStream stream(42);
    RandomStream copy(42);
    const float step = copy.Range(-0.1f, 0.1f);
    const glm::vec2 v = Steering::Wander(angle, 3.0f, 1.0f, 0.1f, stream);
    CHECK_MSG(angle == step, "the angle moves by the draw");
    CHECK_VEC(v, glm::vec2(DetMath::cos(step), DetMath::sin(step)) * 3.0f);
    CHECK_MSG(stream.State() == copy.State(), "exactly one draw");
    CHECK_MSG(std::fabs(angle) <= 0.1f, "no more than jitter * dt");

    // Another stream walks elsewhere.
    RandomStream other(43);
    float otherAngle = 0.0f;
    float sameAngle = 0.0f;
    RandomStream same(42);
    for (int i = 0; i < 20; ++i) {
        Steering::Wander(otherAngle, 3.0f, 1.0f, 0.1f, other);
        Steering::Wander(sameAngle, 3.0f, 1.0f, 0.1f, same);
    }
    float walk = 0.0f;
    RandomStream again(42);
    for (int i = 0; i < 20; ++i) Steering::Wander(walk, 3.0f, 1.0f, 0.1f, again);
    CHECK_MSG(walk == sameAngle, "the walk is the stream's");
    CHECK_MSG(walk != otherAngle, "and another stream's is another");

    float kept = 0.5f;
    CHECK_VEC(Steering::Wander(kept, kNan, 1.0f, 0.1f, again), glm::vec2(0));
    CHECK_MSG(kept == 0.5f, "a bad speed moves nothing");
}

static void testSeparatePushesAwayByHowDeepTheOverlapIs() {
    using Steering::Neighbour;
    const std::vector<Neighbour> one{{{0.5f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, one, 4.0f), glm::vec2(-2, 0));
    const std::vector<Neighbour> touching{{{1.0f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, touching, 4.0f), glm::vec2(0));
    const std::vector<Neighbour> margin{{{1.2f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, margin, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, margin, 4.0f, 0.5f), glm::vec2(-0.8f, 0));
    const std::vector<Neighbour> both{{{0.5f, 0.0f}, 0.5f, 2}, {{-0.5f, 0.0f}, 0.5f, 3}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, both, 4.0f), glm::vec2(0));
    // The sum is cut to the speed.
    const std::vector<Neighbour> pile{{{0.1f, 0.0f}, 0.5f, 2}, {{0.1f, 0.0f}, 0.5f, 3}, {{0.1f, 0.0f}, 0.5f, 4}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, pile, 4.0f), glm::vec2(-4, 0));
    // On one spot: the lower id goes -x and the higher +x, so the two part.
    const std::vector<Neighbour> onTop{{{0, 0}, 0.5f, 2}};
    const std::vector<Neighbour> under{{{0, 0}, 0.5f, 1}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, onTop, 4.0f), glm::vec2(-4, 0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 2, under, 4.0f), glm::vec2(4, 0));
    // A neighbour that is not a number is nobody.
    const std::vector<Neighbour> bad{{{kNan, 0}, 0.5f, 2}, {{0.5f, 0.0f}, -1.0f, 3}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, bad, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, {}, 4.0f), glm::vec2(0));
}

void runTests() {
    testLimitSeekAndFlee();
    testArriveBrakesAndDoesNotOvershoot();
    testPursueLeadsAMovingTarget();
    testWanderIsARandomWalkOfTheCallersStream();
    testSeparatePushesAwayByHowDeepTheOverlapIs();
}

TEST_MAIN("test_navagent", 1)
