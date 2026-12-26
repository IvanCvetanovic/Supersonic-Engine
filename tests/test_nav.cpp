// A grid of integer movement costs, and the flow field that solves it.
//
// Every failure here is a unit walking somewhere sensible-looking and wrong.
// A field that cuts a corner sends it through the seam between two buildings.
// A tie broken differently on two machines sends it left of an obstacle here
// and right of it there, which is a desync that shows up minutes later as two
// armies in different places. A goal seeded on a wall floods a field out of a
// cell nothing can stand in, and every unit in the level walks confidently
// into it. None of those looks like a bug in the pathfinder.
//
// The roadmap that asked for this asked for "a deliberately-broken replay test
// first", and the first case below is that: a grid IS simulation state, so the
// oracle has to see a wall move before anything else here is worth having.
// The whole point of the exercise is that a hash which cannot notice reports
// SUCCESS while blind, which is the failure this engine has shipped twice.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace Supersonic {
// What NavGrid::PathBuffers lets a test see of its search number (it names this struct as a friend): the number wraps after four billion
// searches on one buffer, which no run reaches, so a case sets it beside the wrap and runs the clear of the stamps that the wrap does.
struct NavGridTestAccess {
    static uint32_t& Search(NavGrid::PathBuffers& buffers) { return buffers.m_search; }
};
} // namespace Supersonic

using namespace Supersonic;

namespace {

using Cell = NavGrid::Cell;

NavGrid open(uint32_t width, uint32_t height) {
    NavGrid grid;
    grid.Resize(width, height);
    return grid;
}

std::string picture(const NavGrid& grid) {
    std::string out = "\n";
    for (uint32_t y = 0; y < grid.Height(); ++y) {
        for (uint32_t x = 0; x < grid.Width(); ++x) {
            if (grid.Blocked(x, y)) { out += '#'; continue; }
            const uint32_t d = grid.DistanceAt(x, y);
            if (d == NavGrid::kUnreachable) { out += '.'; continue; }
            if (d == 0) { out += 'G'; continue; }
            // The numeric keypad, so every one of the eight directions has a
            // character of its own: 8 is up, 2 down, 4 left, 6 right, and the
            // corners are 7, 9, 1, 3. Arrows were the first version and two
            // pairs of them collided - a backslash meant both up-left and
            // down-right - so a pinned picture could have missed a flow that
            // had reversed along a diagonal.
            const glm::ivec2 flow = grid.FlowAt(x, y);
            const char kKeypad[3][3] = {{'7', '8', '9'}, {'4', 'o', '6'}, {'1', '2', '3'}};
            out += kKeypad[flow.y + 1][flow.x + 1];
        }
        out += '\n';
    }
    return out;
}

// A straight-line walk down the flow from a cell, for asking whether the field
// actually leads anywhere. Stops on a goal, on a cell with no flow, or after a
// bound - a field with a cycle in it would otherwise hang the suite.
uint32_t walk(const NavGrid& grid, uint32_t x, uint32_t y, uint32_t limit = 4096) {
    uint32_t steps = 0;
    while (steps < limit) {
        if (grid.DistanceAt(x, y) == 0) return steps;
        const glm::ivec2 flow = grid.FlowAt(x, y);
        if (flow.x == 0 && flow.y == 0) return limit;   // stuck, not arrived
        x = static_cast<uint32_t>(static_cast<int32_t>(x) + flow.x);
        y = static_cast<uint32_t>(static_cast<int32_t>(y) + flow.y);
        ++steps;
    }
    return limit;
}

} // namespace

// --- the oracle, first -----------------------------------------------------

static void testTheHashSeesAWallMoveAndACostChange() {
    // THE TEST THE ROADMAP ASKED FOR FIRST, and the reason it is first. A grid
    // is state the moment a tick writes it: a wall knocked down on one tick is
    // read by every unit on the next. A hash that could not see that would let
    // a replay diverge and report success, which is not a weaker test than no
    // hash at all - it is a worse one, because it is believed.
    NavGrid a = open(8, 8);
    NavGrid b = open(8, 8);
    CHECK_MSG(a.Hash() == b.Hash(), "two identical grids agree");
    CHECK_MSG(a.Hash() != 0, "and a grid never hashes to the sentinel");

    b.SetCost(3, 3, NavGrid::kBlocked);
    CHECK_MSG(a.Hash() != b.Hash(), "a wall built where there was none is a different world");

    b.SetCost(3, 3, NavGrid::kNormal);
    CHECK_MSG(a.Hash() == b.Hash(), "and knocked down again is the old one");

    b.SetCost(5, 1, 9);
    CHECK_MSG(a.Hash() != b.Hash(), "so is mud where there was road");

    NavGrid wider = open(9, 8);
    CHECK_MSG(a.Hash() != wider.Hash(), "and so is a grid of another size");
}

static void testTheHashSeesTheGoalsAndWhetherTheFieldStillMatchesThem() {
    NavGrid a = open(6, 6);
    NavGrid b = open(6, 6);
    a.Build({ Cell{0, 0} });
    b.Build({ Cell{5, 5} });
    CHECK_MSG(a.Hash() != b.Hash(), "where the army is heading is state");

    // A WALL BUILT BEFORE THE SEARCH AND ONE BUILT AFTER IT. Identical costs,
    // identical goals, and different answers from every unit standing on the
    // grid - one field routes around the wall and the other has never heard of
    // it. The first version of this hash covered only the costs and the goals
    // and called those two worlds the same, which is the exact shape of the
    // failure this suite opens by naming: an oracle that reports success while
    // blind.
    NavGrid searchedThenWalled = open(6, 6);
    searchedThenWalled.Build({ Cell{0, 0} });
    searchedThenWalled.SetCost(2, 2, NavGrid::kBlocked);

    NavGrid walledThenSearched = open(6, 6);
    walledThenSearched.SetCost(2, 2, NavGrid::kBlocked);
    walledThenSearched.Build({ Cell{0, 0} });

    CHECK_MSG(searchedThenWalled.Hash() != walledThenSearched.Hash(),
              "a stale field and a current one over the same walls are different worlds");
    CHECK_MSG(!searchedThenWalled.FieldIsCurrent() && walledThenSearched.FieldIsCurrent(),
              "and that is the difference between them");

    // Rebuilt, they agree again - so the hash is reading the staleness rather
    // than merely counting how many times Build was called.
    searchedThenWalled.Build({ Cell{0, 0} });
    CHECK_MSG(searchedThenWalled.Hash() == walledThenSearched.Hash(),
              "the same walls searched from the same goal is one world, however it got there");
}

// --- the grid itself -------------------------------------------------------

static void testAFreshGridIsOpenGroundAndOutsideIsWall() {
    const NavGrid grid = open(4, 3);
    CHECK_EQ(grid.Width(), 4u);
    CHECK_EQ(grid.Height(), 3u);
    CHECK_EQ(grid.CostAt(0, 0), NavGrid::kNormal);
    CHECK_MSG(!grid.Blocked(3, 2), "the far corner is inside");
    CHECK_MSG(grid.Blocked(4, 0), "one past the width is outside, and outside is wall");
    CHECK_MSG(grid.Blocked(0, 3), "and so is one past the height");
    CHECK_MSG(grid.DistanceAt(0, 0) == NavGrid::kUnreachable,
              "with no field built, nothing has a distance");
    CHECK_MSG(!grid.FieldIsCurrent(), "and it says so");
}

static void testResizeRefusesWhatItCannotHoldAndKeepsWhatItHad() {
    // Sized FIRST, so "a refusal leaves the grid alone" is a claim with
    // something to lose. Asserted against a default-constructed grid it read
    // zero against zero and would have passed a Resize that cleared the grid
    // before checking its arguments.
    NavGrid grid;
    CHECK(grid.Resize(6, 5));
    grid.SetCost(3, 2, NavGrid::kBlocked);

    CHECK_MSG(!grid.Resize(0, 4), "a zero side is not a grid");
    CHECK_MSG(!grid.Resize(4, 0), "either way round");
    CHECK_MSG(!grid.Resize(2048, 2048), "four million cells is past the cap");
    // 65,536 x 65,536 is zero as a 32-bit product, and zero is under the cap:
    // the check has to multiply in 64 bits on a 32-bit build too.
    CHECK_MSG(!grid.Resize(65536, 65536), "a product that wraps a 32-bit count is still past the cap");

    CHECK_MSG(grid.Width() == 6 && grid.Height() == 5,
              "a refused resize leaves the grid the size it was");
    CHECK_MSG(grid.Blocked(3, 2), "with the level still in it");

    CHECK_MSG(grid.Resize(1024, 1024), "exactly the cap is allowed");
    CHECK_MSG(!grid.Blocked(3, 2), "and a resize that succeeds is a fresh grid");
}

static void testWritingACostStalesTheField() {
    NavGrid grid = open(4, 4);
    grid.Build({ Cell{0, 0} });
    CHECK(grid.FieldIsCurrent());

    grid.SetCost(2, 2, NavGrid::kBlocked);
    CHECK_MSG(!grid.FieldIsCurrent(),
              "a field that routes around a wall that has since moved is not a field");

    grid.Build({ Cell{0, 0} });
    CHECK(grid.FieldIsCurrent());
    grid.Fill(NavGrid::kNormal);
    CHECK_MSG(!grid.FieldIsCurrent(), "and a fill is a write like any other");
}

// --- the field -------------------------------------------------------------

static void testDistancesAreTenPerStepAndFourteenPerDiagonal() {
    NavGrid grid = open(5, 5);
    CHECK_EQ(grid.Build({ Cell{0, 0} }), 25u);

    CHECK_EQ(grid.DistanceAt(0, 0), 0u);
    CHECK_MSG(grid.DistanceAt(1, 0) == 10u, "one step across");
    CHECK_MSG(grid.DistanceAt(0, 1) == 10u, "one step down");
    CHECK_MSG(grid.DistanceAt(1, 1) == 14u, "one diagonal, not twenty");
    CHECK_MSG(grid.DistanceAt(2, 1) == 24u, "a diagonal and a straight");
    CHECK_MSG(grid.DistanceAt(4, 4) == 56u, "four diagonals");
}

static void testACostlyCellIsWalkedAroundRatherThanThrough() {
    // The whole point of a cost that is not one, and the grid has to leave a
    // way round for the claim to mean anything: a patch of mud that spans the
    // map cannot be avoided, so a test built on one asserts only the price of
    // entering it. This mud blocks the middle row and leaves the top and
    // bottom open.
    NavGrid grid = open(5, 3);
    grid.SetCost(2, 1, 20);
    grid.Build({ Cell{0, 1} });

    // Standing IN the mud costs what the mud costs - ten for the step from
    // the cell beside the goal, times twenty for the ground.
    CHECK_MSG(grid.DistanceAt(2, 1) == 10u + 20u * 10u,
              "entering mud costs its own multiple of the step");

    // THE PROPERTY THE NAME CLAIMS is about the far side, not about the mud:
    // (3,1) is reached for thirty-eight by stepping over the clear row above,
    // rather than for two hundred and twenty by ploughing straight through.
    // The first version of this test walled the mud across the whole map, so
    // there was no way round and nothing to prefer.
    CHECK_MSG(grid.DistanceAt(3, 1) == 14u + 10u + 14u,
              "the cheapest way to the far side goes around the mud, not through it:" +
                  picture(grid));
    CHECK_MSG(grid.DistanceAt(3, 1) < grid.DistanceAt(2, 1),
              "which is nearer than the mud itself, and that is what going around means");

    // A unit that finds itself in the mud still walks home the cheapest way,
    // which here is straight out along its own row - the cell to its left is
    // ordinary ground ten from the goal, and no diagonal beats that. Written
    // as "the flow leads somewhere strictly nearer" rather than as a
    // direction, because the direction was a guess and the guess was wrong.
    const glm::ivec2 outOfTheMud = grid.FlowAt(2, 1);
    CHECK_MSG(outOfTheMud != glm::ivec2(0, 0), "the mud is not a dead end");
    CHECK_MSG(grid.DistanceAt(2 + outOfTheMud.x, 1 + outOfTheMud.y) < grid.DistanceAt(2, 1),
              "and it leads out rather than deeper in:" + picture(grid));

    // Raise the price of going around and the mud becomes the way through -
    // which is the property a cost is for, and the direction that proves the
    // field is comparing rather than avoiding.
    NavGrid pricey = open(5, 3);
    pricey.SetCost(2, 1, 20);
    for (uint32_t x = 0; x < 5; ++x) {
        pricey.SetCost(x, 0, NavGrid::kBlocked);
        pricey.SetCost(x, 2, NavGrid::kBlocked);
    }
    pricey.Build({ Cell{0, 1} });
    CHECK_MSG(pricey.DistanceAt(2, 1) == 20u * 10u + 10u,
              "with the ways round walled off, the mud is entered and costs what it costs");
}

static void testAWallIsRoutedAroundAndTheFlowAgreesWithTheField() {
    // A wall across the middle with a gap at the bottom. Every reachable cell
    // must flow to the goal, and the only way there is through the gap.
    NavGrid grid = open(7, 5);
    for (uint32_t y = 0; y < 4; ++y) grid.SetCost(3, y, NavGrid::kBlocked);
    CHECK(grid.Build({ Cell{0, 0} }) > 0);

    CHECK_MSG(grid.DistanceAt(3, 0) == NavGrid::kUnreachable, "a wall has no distance");
    CHECK_MSG(grid.DistanceAt(6, 0) != NavGrid::kUnreachable,
              "the far side is reachable through the gap: " + picture(grid));

    for (uint32_t y = 0; y < 5; ++y) {
        for (uint32_t x = 0; x < 7; ++x) {
            if (grid.Blocked(x, y)) continue;
            CHECK_MSG(walk(grid, x, y) < 4096u,
                      "every open cell flows home from (" + std::to_string(x) + ", " +
                          std::to_string(y) + "):" + picture(grid));
        }
    }
}

static void testAWalledOffRegionIsUnreachableRatherThanFar() {
    NavGrid grid = open(5, 5);
    for (uint32_t y = 0; y < 5; ++y) grid.SetCost(2, y, NavGrid::kBlocked);
    const uint32_t reached = grid.Build({ Cell{0, 0} });

    CHECK_MSG(reached == 10u, "only the near half, and the wall is not part of it");
    CHECK_MSG(grid.DistanceAt(4, 4) == NavGrid::kUnreachable,
              "cut off is a different answer from a long way away - a unit can act on it");
    CHECK_MSG(grid.FlowAt(4, 4) == glm::ivec2(0, 0), "and there is nowhere to walk");
}

static void testNoDiagonalThroughTheSeamBetweenTwoWalls() {
    // THE CORNER RULE. Without it the field steps from (0,0) to (1,1) between
    // two blocked cells that touch at their corner - through solid geometry,
    // diagonally, which is exactly what it looks like in a game.
    NavGrid grid = open(3, 3);
    grid.SetCost(1, 0, NavGrid::kBlocked);
    grid.SetCost(0, 1, NavGrid::kBlocked);
    grid.Build({ Cell{0, 0} });

    CHECK_MSG(grid.DistanceAt(1, 1) != 14u,
              "the diagonal between two walls is not a step:" + picture(grid));
    CHECK_MSG(grid.DistanceAt(1, 1) == NavGrid::kUnreachable,
              "and with both its ways in blocked, that corner is sealed off");

    // THE RULE IS THE STRICT ONE: a diagonal is refused when EITHER of the two
    // cells it passes between is blocked, not only when both are. A unit has
    // width, and the one that clips a single wall's corner on the diagonal is
    // walking through the wall by half its own body.
    //
    // The cost of choosing this is a slightly longer path around every corner
    // in the level, which is the direction to be wrong in - the loose rule
    // buys fourteen units of distance and sells a unit walking through a
    // building.
    NavGrid oneWall = open(3, 3);
    oneWall.SetCost(1, 0, NavGrid::kBlocked);
    oneWall.Build({ Cell{0, 0} });
    CHECK_MSG(oneWall.DistanceAt(1, 1) == 20u,
              "one wall still refuses the diagonal past its corner - two straight steps, "
              "not one diagonal:" + picture(oneWall));

    // And with nothing in the way at all, the diagonal is a diagonal.
    NavGrid clear = open(3, 3);
    clear.SetCost(2, 2, NavGrid::kBlocked);   // a wall that touches neither orthogonal
    clear.Build({ Cell{0, 0} });
    CHECK_MSG(clear.DistanceAt(1, 1) == 14u,
              "an open corner costs fourteen:" + picture(clear));
}

static void testAGoalOnAWallIsRefusedRatherThanFloodedFrom() {
    NavGrid grid = open(4, 4);
    grid.SetCost(2, 2, NavGrid::kBlocked);
    const uint32_t reached = grid.Build({ Cell{2, 2} });

    CHECK_MSG(reached == 0u, "a wall is not a destination");
    CHECK_MSG(grid.DistanceAt(0, 0) == NavGrid::kUnreachable,
              "so nothing flows into it, which is what every unit would have done");
}

static void testAGoalOutsideTheGridIsIgnoredAndTheRestStillWork() {
    NavGrid grid = open(4, 4);
    const uint32_t reached = grid.Build({ Cell{99, 99}, Cell{1, 1} });
    CHECK_EQ(reached, 16u);
    CHECK_EQ(grid.DistanceAt(1, 1), 0u);
}

static void testSeveralGoalsAreOneSearchToTheNearest() {
    // The reason a flow field is worth having: "the nearest of these" costs
    // exactly one search, and every cell knows which one that is without ever
    // naming it.
    NavGrid grid = open(9, 1);
    CHECK_EQ(grid.Build({ Cell{0, 0}, Cell{8, 0} }), 9u);

    CHECK_EQ(grid.DistanceAt(0, 0), 0u);
    CHECK_EQ(grid.DistanceAt(8, 0), 0u);
    CHECK_MSG(grid.DistanceAt(4, 0) == 40u, "the middle is four steps from either end");
    CHECK_MSG(grid.FlowAt(1, 0) == glm::ivec2(-1, 0), "and near the left end you walk left");
    CHECK_MSG(grid.FlowAt(7, 0) == glm::ivec2(1, 0), "and near the right end, right");
}

static void testATieIsBrokenByTheNeighbourOrderAndTheOrderIsFixed() {
    // TWO NEIGHBOURS, EXACTLY THE SAME DISTANCE AWAY. On a uniform grid that
    // is the ordinary case rather than the exception, and something has to
    // decide - so the neighbour order decides, and it is written down as part
    // of the answer rather than left as a detail of the loop.
    //
    // The first version of this test asserted the property against a cell
    // whose best neighbour was strictly closer than the rest, so there was no
    // tie to break and reversing the whole order changed nothing it looked at.
    // A test of a tie-break has to contain a tie.

    // A straight step and a diagonal one, both onto a goal. Straight comes
    // first, so a unit crossing open ground walks the line rather than a
    // staircase to a point directly beside it.
    NavGrid straightVsDiagonal = open(3, 3);
    straightVsDiagonal.Build({ Cell{1, 0}, Cell{0, 0} });
    CHECK_MSG(straightVsDiagonal.DistanceAt(1, 0) == 0u && straightVsDiagonal.DistanceAt(0, 0) == 0u,
              "both are goals, so both neighbours of (1,1) are at distance zero");
    CHECK_MSG(straightVsDiagonal.FlowAt(1, 1) == glm::ivec2(0, -1),
              "the straight step wins the tie, not the diagonal:" + picture(straightVsDiagonal));

    // Two straight steps, opposite ways, both onto a goal. Up is listed before
    // down, so up wins - which is arbitrary and is the point: it is the SAME
    // arbitrary answer on every machine, which is what a replay needs.
    NavGrid upVsDown = open(3, 3);
    upVsDown.Build({ Cell{1, 0}, Cell{1, 2} });
    CHECK_MSG(upVsDown.FlowAt(1, 1) == glm::ivec2(0, -1),
              "an exact tie falls the same way every time:" + picture(upVsDown));

    // And left before right, for the same reason.
    NavGrid leftVsRight = open(3, 3);
    leftVsRight.Build({ Cell{0, 1}, Cell{2, 1} });
    CHECK_MSG(leftVsRight.FlowAt(1, 1) == glm::ivec2(-1, 0),
              "and so does the other axis:" + picture(leftVsRight));

    // UP AGAINST LEFT, which is the pair the three cases above cannot see.
    // Each of them ties two neighbours that face each other, so swapping the
    // first two entries of the table - up and left - reordered nothing any of
    // them looked at, and a mutation run said the order was untested. A tie
    // has to be between the two entries whose order is in question.
    NavGrid upVsLeft = open(3, 3);
    upVsLeft.Build({ Cell{1, 0}, Cell{0, 1} });
    CHECK_MSG(upVsLeft.FlowAt(1, 1) == glm::ivec2(0, -1),
              "up is listed before left, so up wins:" + picture(upVsLeft));

    // And the diagonals against each other, for the same reason.
    NavGrid diagonals = open(3, 3);
    diagonals.Build({ Cell{0, 0}, Cell{2, 0} });
    CHECK_MSG(diagonals.FlowAt(1, 1) == glm::ivec2(-1, -1),
              "up-left is listed before up-right:" + picture(diagonals));
}

static void testTheWholeFieldIsPinnedSoAnyChangeOfAnswerIsVisible() {
    // THE FIELD ITSELF, WRITTEN DOWN. The first version of this ran the same
    // build twice in one process and compared the two - which is true of any
    // deterministic function of its arguments, so it would have passed with
    // any queue at all and could not have failed. Determinism across runs is
    // not a thing a single process can observe; what it CAN observe is that
    // the answer is still the answer it was, and that is what a pinned picture
    // is for.
    //
    // A wall with a gap, a patch of mud, two goals. Any change to the queue,
    // the neighbour order, the step costs or the corner rule moves at least
    // one of these characters.
    //
    // AND IT IS THE SAME PICTURE ON EVERY TOOLCHAIN, which is the question a
    // pinned answer has to survive before it is worth pinning. Nothing here
    // reads a library's choice: std::map iterates its keys in ascending order
    // by the standard rather than by implementation, a bucket is a vector in
    // push order, push order comes from the goals as the caller gave them and
    // from a fixed neighbour table, and every comparison in between is between
    // integers. Held byte-for-byte under MSVC and MinGW GCC.
    NavGrid grid = open(9, 5);
    for (uint32_t y = 0; y < 4; ++y) grid.SetCost(4, y, NavGrid::kBlocked);
    grid.SetCost(6, 2, 5);
    grid.Build({ Cell{0, 0}, Cell{8, 4} });

    // Read before it was pinned, rather than guessed and then pasted:
    //
    //   the left half walks to the goal at (0,0) and the right half to the one
    //   at (8,4), and the two meet at (4,4) - the only cell the wall leaves
    //   open - which picks the right-hand goal because forty is less than the
    //   fifty-six that four diagonals to the left one would cost;
    //
    //   the mud at (6,2) is visibly gone round. (5,1) steps EAST rather than
    //   south-east, and (5,2) steps south-east rather than east, both of which
    //   are detours of exactly one cell around the expensive one. That is the
    //   cost doing its job, and it is the character in this picture most
    //   likely to move if the arithmetic ever changes.
    const std::string expected =
        "\n"
        "G444#3332\n"
        "8777#6332\n"
        "8777#3332\n"
        "8777#3332\n"
        "87776666G\n";

    CHECK_MSG(picture(grid) == expected,
              "the field is not the one that was pinned. If this is a deliberate change, "
              "read the new picture and paste it in - but a change here is a change to "
              "where every unit in a game walks, so read it rather than pasting it.\n"
              "got:" + picture(grid) + "expected:" + expected);
}

static void testADistanceThatWouldNotFitIsUnreachableRatherThanWrapped() {
    // THE GUARD, ACTUALLY EXECUTED. A step costs at most fourteen times the
    // dearest cell and fits easily; the RUNNING TOTAL over a long path through
    // expensive ground does not, and an unsigned sum that wraps produces a
    // small number - which passes the "is this shorter" test, gets stored, and
    // gets pushed into a bucket below the one being drained. The field would
    // be wrong and the queue's ordering claim false, both silently.
    //
    // Reaching it needs no million-cell grid, which is the point of doing this
    // rather than writing "unreachable in practice" beside the branch: a
    // corridor one cell tall at the dearest cost climbs by 655,350 a step, so
    // seven thousand cells is enough to run out of uint32.
    NavGrid corridor;
    CHECK(corridor.Resize(7000, 1));
    corridor.Fill(65535);
    corridor.Build({ Cell{0, 0} });

    // 655,350 per step, and the largest number that is a distance rather than
    // the sentinel is 4,294,967,294. 6,553 steps fit; 6,554 do not.
    constexpr uint32_t kPerStep = NavGrid::kStraightStep * 65535u;
    CHECK_MSG(corridor.DistanceAt(6553, 0) == 6553u * kPerStep, "the last one that fits");
    CHECK_MSG(6553u * kPerStep <= NavGrid::kMaxDistance, "and it really does fit");
    CHECK_MSG(corridor.DistanceAt(6554, 0) == NavGrid::kUnreachable,
              "one step further is refused, not wrapped to a small number");
    CHECK_MSG(corridor.DistanceAt(6999, 0) == NavGrid::kUnreachable,
              "and so is everything behind it, rather than a corridor of nonsense");

    // The flow at the last reachable cell still leads home, so the boundary is
    // a wall rather than a hole in the field.
    CHECK_MSG(corridor.FlowAt(6553, 0) == glm::ivec2(-1, 0), "the edge of the world still flows");
    CHECK_MSG(corridor.FlowAt(6554, 0) == glm::ivec2(0, 0), "and past it there is nowhere to go");
}

static void testEveryDistanceIsConsistentWithItsNeighbours() {
    // The invariant Dijkstra is supposed to leave behind, checked over an
    // awkward grid rather than argued: no open cell can be reached more
    // cheaply than the field says it can.
    NavGrid grid = open(13, 11);
    for (uint32_t y = 2; y < 9; ++y) grid.SetCost(6, y, NavGrid::kBlocked);
    for (uint32_t x = 2; x < 6; ++x) grid.SetCost(x, 5, NavGrid::kBlocked);
    grid.SetCost(9, 3, 7);
    grid.SetCost(9, 4, 7);
    grid.Build({ Cell{0, 0} });

    bool consistent = true;
    for (uint32_t y = 0; y < 11; ++y) {
        for (uint32_t x = 0; x < 13; ++x) {
            const uint32_t here = grid.DistanceAt(x, y);
            if (here == NavGrid::kUnreachable) continue;

            for (int32_t dy = -1; dy <= 1; ++dy) {
                for (int32_t dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int64_t nx = static_cast<int64_t>(x) + dx;
                    const int64_t ny = static_cast<int64_t>(y) + dy;
                    if (nx < 0 || ny < 0) continue;
                    const auto ux = static_cast<uint32_t>(nx);
                    const auto uy = static_cast<uint32_t>(ny);
                    if (grid.Blocked(ux, uy)) continue;
                    if (dx != 0 && dy != 0) {
                        if (grid.Blocked(static_cast<uint32_t>(static_cast<int64_t>(x) + dx), y)) continue;
                        if (grid.Blocked(x, static_cast<uint32_t>(static_cast<int64_t>(y) + dy))) continue;
                    }

                    const uint32_t step = (dx != 0 && dy != 0) ? NavGrid::kDiagonalStep
                                                               : NavGrid::kStraightStep;
                    const uint32_t viaHere = here + step * grid.CostAt(ux, uy);
                    if (grid.DistanceAt(ux, uy) > viaHere) consistent = false;
                }
            }
        }
    }
    CHECK_MSG(consistent, "no cell has a cheaper route than the one the field found");
}

// --- where the grid is in the world ----------------------------------------

static void testCellCentresAreHalfACellInFromTheCorner() {
    NavBounds bounds;
    bounds.origin = glm::vec3(10.0f, 0.0f, 20.0f);
    bounds.cellSize = 2.0f;

    const glm::vec3 first = bounds.CellCenter(0, 0);
    CHECK_NEAR(first.x, 11.0f);
    CHECK_NEAR(first.z, 21.0f);
    CHECK_MSG(first.y == 0.0f, "the ground plane is where the origin put it");

    const glm::vec3 next = bounds.CellCenter(1, 0);
    CHECK_MSG(next.x - first.x == 2.0f, "one cell across is one cell size");
}

static void testTheTwoPlanesDisagreeAboutWhichWayIsForward() {
    // The 3D lane walks on XZ; the 2D lane is authored in XY with rows running
    // DOWN, the way a tilemap is. A grid that assumed one of them would sit
    // edge-on to the world of the other, which is not a subtle failure but is
    // an easy one to write.
    NavBounds ground;
    ground.plane = NavBounds::Plane::XZ;
    NavBounds flat;
    flat.plane = NavBounds::Plane::XY;

    const glm::vec3 groundCell = ground.CellCenter(0, 3);
    const glm::vec3 flatCell = flat.CellCenter(0, 3);
    CHECK_MSG(groundCell.z == 3.5f && groundCell.y == 0.0f, "rows run along +Z on the ground");
    CHECK_MSG(flatCell.y == -3.5f && flatCell.z == 0.0f, "and DOWN -Y in a flat scene");
}

static void testCellAtIsTheInverseOfCellCentreAndRefusesTheOutside() {
    NavBounds bounds;
    bounds.origin = glm::vec3(-5.0f, 0.0f, -5.0f);
    bounds.cellSize = 0.5f;

    uint32_t x = 99, y = 99;
    CHECK(bounds.CellAt(bounds.CellCenter(7, 3), 10, 10, x, y));
    CHECK_EQ(x, 7u);
    CHECK_EQ(y, 3u);

    CHECK_MSG(bounds.CellAt(glm::vec3(-5.0f, 0.0f, -5.0f), 10, 10, x, y),
              "the outer corner is inside the first cell");
    CHECK_MSG(x == 0 && y == 0, "and it is cell zero");

    CHECK_MSG(!bounds.CellAt(glm::vec3(-5.01f, 0.0f, -5.0f), 10, 10, x, y),
              "a hair outside is outside, not cell four billion");
    CHECK_MSG(!bounds.CellAt(glm::vec3(0.0f, 0.0f, -5.0f), 10, 10, x, y),
              "and so is past the far edge");
}

// --- stamping the world into it ---------------------------------------------

static void testABoxColliderBlocksTheCellsItCovers() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(5.0f, 0.0f, 5.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f, 2.0f, 2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    bounds.cellSize = 1.0f;
    NavGrid grid = open(10, 10);

    const uint32_t blocked = NavSystem::StampColliders(registry, bounds, grid);
    CHECK_MSG(blocked > 0, "a two-metre crate on a one-metre grid blocks something");
    CHECK_MSG(grid.Blocked(4, 4) && grid.Blocked(5, 5),
              "the cells whose centres are under it");
    CHECK_MSG(!grid.Blocked(0, 0), "and nothing else");
    CHECK_MSG(!grid.FieldIsCurrent(), "and the field is stale, because the world moved");

    // Additive and idempotent: stamping twice blocks nothing new, so a caller
    // can compose several passes without counting the same wall twice.
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, grid), 0u);
}

static void testATriggerIsWalkedIntoRatherThanAround() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(5.0f, 0.0f, 5.0f);
    auto& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(4.0f);
    box.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    NavGrid grid = open(10, 10);
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, grid) == 0u,
              "a trigger volume exists to be walked into");
}

static void testACapsuleIsAUnitAndDoesNotBlockTheGround() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(5.0f, 0.0f, 5.0f);
    registry.emplace<CapsuleColliderComponent>(entity);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    NavGrid grid = open(10, 10);
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, grid) == 0u,
              "a capsule is a character, and walling the ground under one traps its neighbours");
}

static void testAColliderOutsideTheGridStampsNothing() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(-100.0f, 0.0f, -100.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    NavGrid grid = open(10, 10);
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, grid), 0u);

    bool anyBlocked = false;
    for (uint32_t y = 0; y < 10; ++y) {
        for (uint32_t x = 0; x < 10; ++x) {
            if (grid.Blocked(x, y)) anyBlocked = true;
        }
    }
    CHECK_MSG(!anyBlocked, "a negative coordinate must not wrap into the grid");
}

static void testAColliderStraddlingTheOriginIsClampedRatherThanWrapped() {
    // THE ONLY INPUT THAT REACHES THE CLAMP. The test above places its crate
    // entirely outside the grid, so the range check refuses it before the
    // clamp is ever consulted - the guard it was named for was uncovered. A
    // collider that hangs over the origin is the case where a cell index is
    // computed from a negative coordinate, and where flooring it and casting
    // to unsigned would give four billion.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f, 0.0f, 0.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(4.0f, 4.0f, 4.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    bounds.cellSize = 1.0f;
    NavGrid grid = open(10, 10);

    const uint32_t blocked = NavSystem::StampColliders(registry, bounds, grid);
    CHECK_MSG(blocked > 0, "the quarter of the crate that is over the grid blocks cells");
    CHECK_MSG(grid.Blocked(0, 0) && grid.Blocked(1, 1),
              "the cells near the corner it covers");
    CHECK_MSG(!grid.Blocked(3, 3), "and not the ones past its reach");

    uint32_t count = 0;
    for (uint32_t y = 0; y < 10; ++y) {
        for (uint32_t x = 0; x < 10; ++x) {
            if (grid.Blocked(x, y)) ++count;
        }
    }
    CHECK_MSG(count == blocked && count < 100,
              "a negative index clamped to zero, not wrapped past the far edge");
}

static void testStampingAnUnsizedGridIsRefusedRatherThanReadOffItsEnd() {
    // A Resize that was refused leaves a grid at zero by zero, and a caller
    // that ignored the return value would hand one to the stamp. Width() - 1
    // is unsigned, so the clamp that is meant to bound the walk to the grid
    // would bound it to the collider instead - which is a read off the end of
    // an empty vector.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 0.0f, 1.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavGrid unsized;
    CHECK_MSG(!unsized.Resize(4096, 4096), "refused, so the grid is still nothing");
    CHECK_EQ(NavSystem::StampColliders(registry, NavBounds{}, unsized), 0u);

    // A cell size that is not a size has no cells to stamp. With zero every cell's middle is the origin, and a box that covers the origin
    // would otherwise block the corner cell of a grid that has no extent.
    NavBounds zeroSized;
    zeroSized.origin = glm::vec3(1.0f, 0.0f, 1.0f);
    zeroSized.cellSize = 0.0f;
    NavGrid grid;
    grid.Resize(4, 4);
    const auto walls = [&grid]() {
        size_t count = 0;
        for (uint32_t y = 0; y < grid.Height(); ++y) {
            for (uint32_t x = 0; x < grid.Width(); ++x) count += grid.Blocked(x, y) ? 1 : 0;
        }
        return count;
    };
    const size_t stampedZero = NavSystem::StampColliders(registry, zeroSized, grid);
    CHECK_MSG(stampedZero == 0u && walls() == 0u, "a cell size of zero stamps nothing");
    zeroSized.cellSize = -1.0f;
    const size_t stampedNegative = NavSystem::StampColliders(registry, zeroSized, grid);
    CHECK_MSG(stampedNegative == 0u && walls() == 0u, "and neither does a negative one");
}

static void testAScaledColliderBlocksMoreThanAnUnscaledOne() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(5.0f, 0.0f, 5.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(1.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    NavGrid small = open(10, 10);
    const uint32_t before = NavSystem::StampColliders(registry, bounds, small);

    transform.scale = glm::vec3(4.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid large = open(10, 10);
    const uint32_t after = NavSystem::StampColliders(registry, bounds, large);

    CHECK_MSG(after > before,
              "the world matrix decides the footprint, so scaling a crate up blocks more ground");
}

// --- one path: A*, with the flow field as its oracle -------------------------------------------------------------------------------------
//
// S24. The field already answers "what does it cost to get there from here" for every cell at once, and it is
// pinned: so the search for ONE pair has an oracle that needs no second opinion, the field's own number. Every
// case below that is not a hand-made picture is that comparison, over every pair of every small grid and
// over sampled pairs of the large ones, with each path re-walked cell by cell by a checker (tests/NavFixtures.hpp)
// that does not use the grid's code.

namespace {

using navfix::AllCells;
using navfix::FromPicture;
using navfix::PathPicture;

struct OracleTally {
    size_t pairs{0};
    size_t reachable{0};
    size_t unreachable{0};
};

std::string cellText(const Cell& cell) {
    return "(" + std::to_string(cell.x) + ", " + std::to_string(cell.y) + ")";
}

// Every goal against every start: the field built from the goal, then the search from the start. "" when
// every pair agrees on whether there is a path, on its cost, and on the path being a legal walk of that
// cost between those two cells; else the first disagreement in words.
std::string disagreement(NavGrid& grid, const std::vector<Cell>& goals, const std::vector<Cell>& starts,
                         OracleTally& tally) {
    for (const Cell& goal : goals) {
        grid.Build({ goal });
        for (const Cell& start : starts) {
            ++tally.pairs;
            const std::string pair = " from " + cellText(start) + " to " + cellText(goal);
            const NavGrid::Path path = grid.FindPath(start, goal);
            const uint32_t field = grid.DistanceAt(start.x, start.y);
            const bool reachable = field != NavGrid::kUnreachable;
            (reachable ? tally.reachable : tally.unreachable)++;

            if (path.found != reachable) {
                return std::string("found is ") + (path.found ? "true" : "false") + " but the field says " +
                       (reachable ? "reachable" : "unreachable") + pair;
            }
            if (!path.found) {
                if (!path.cells.empty() || path.cost != NavGrid::kUnreachable) {
                    return "a path that was not found carries cells or a cost" + pair;
                }
                continue;
            }
            if (path.cost != field) {
                return "cost " + std::to_string(path.cost) + " but the field says " + std::to_string(field) + pair;
            }
            const navfix::Walked walked = navfix::Walk(grid, path.cells);
            if (!walked.ok) return "the path is not a legal walk (" + walked.why + ")" + pair;
            if (walked.cost != path.cost) {
                return "the path walks to " + std::to_string(walked.cost) + " but says " + std::to_string(path.cost) + pair;
            }
            if (!(path.cells.front() == start) || !(path.cells.back() == goal)) {
                return "the path does not run from the start to the goal" + pair;
            }
            if (path.expanded == 0 || path.generated < path.expanded) {
                return "the counts are impossible (expanded " + std::to_string(path.expanded) + ", generated " +
                       std::to_string(path.generated) + ")" + pair;
            }
        }
    }
    return "";
}

// The grids a person drew, each chosen for a way a search can go wrong.
std::vector<std::pair<std::string, NavGrid>> handGrids() {
    std::vector<std::pair<std::string, NavGrid>> grids;
    grids.emplace_back("open", FromPicture({ "......", "......", "......", "......", "......" }));
    grids.emplace_back("a wall with a gap", FromPicture({ "...#...", "...#...", "...#...", "...#...", "......." }));
    grids.emplace_back("two walls meeting at a corner", FromPicture({ "..#..", ".#...", "...#.", "..#.." }));
    grids.emplace_back("a staircase of walls (every diagonal is a seam)",
                       FromPicture({ ".#....", "..#...", "...#..", "....#.", ".....#" }));
    grids.emplace_back("mud with a cheap way round and a dear way through",
                       FromPicture({ ".....", ".999.", ".999.", ".....", "....." }));
    grids.emplace_back("a corridor of mud against a long clear detour",
                       FromPicture({ "........", "#######.", "2222222.", "#######." }));
    grids.emplace_back("a spiral",
                       FromPicture({ ".......", ".#####.", ".#...#.", ".#.#.#.", ".#.##..", ".#.....", ".####.." }));
    grids.emplace_back("islands the walls cut off", FromPicture({ "..#..", "..#..", "###..", "..#..", "..#.." }));
    grids.emplace_back("a sealed corner and a one cell pocket", FromPicture({ ".#.", "#..", "...", ".#." }));
    return grids;
}

} // namespace

static void testTheSplitMixGeneratorIsThePublishedOne() {
    // The pins below are read from grids this generator draws. The first output for seed 0 is published
    // (0xE220A8397B1DCDAF), so a pin that moves because the generator was edited fails here and says so.
    navfix::SplitMix64 rng(0);
    CHECK_MSG(rng.next() == 0xE220A8397B1DCDAFull, "the first output for seed 0 is the published one");
    CHECK_MSG(rng.next() == 0x6E789E6AA1B965F4ull, "and the second");
    navfix::SplitMix64 a(7), b(7);
    CHECK_MSG(a.next() == b.next() && a.below(100) == b.below(100), "one seed, one stream");
}

static void testAStarCostsWhatTheFieldSaysOnEveryPairOfEveryHandBuiltGrid() {
    OracleTally tally;
    for (auto& [name, grid] : handGrids()) {
        const std::vector<Cell> cells = AllCells(grid);
        const std::string said = disagreement(grid, cells, cells, tally);
        CHECK_MSG(said.empty(), "on '" + name + "': " + said);
    }
    CHECK_MSG(tally.pairs > 2000, "the oracle compared a real number of pairs: " + std::to_string(tally.pairs));
    CHECK_MSG(tally.reachable > 1000 && tally.unreachable > 100,
              "and both answers occurred, so neither half of the comparison was vacuous");
    std::printf("  [S24] oracle, hand-built grids: %zu pairs, %zu reachable, %zu unreachable\n", tally.pairs,
                tally.reachable, tally.unreachable);
}

static void testAStarCostsWhatTheFieldSaysOnEveryPairOfSeededGrids() {
    // Twelve grids from the generator, each every pair: walls, mud of several dearnesses, and so every
    // way the corner rule, the leave-cost and the heuristic can disagree with the field. The seeds are
    // a record: a grid that ever finds a disagreement is named by its seed.
    struct Spec { uint64_t seed; uint32_t w, h, wall, mud, mudMax; };
    const Spec specs[] = {
        { 1, 7, 6, 20, 15, 5 },   { 2, 8, 8, 25, 20, 9 },    { 3, 9, 7, 30, 10, 4 },
        { 4, 10, 9, 15, 30, 9 },  { 5, 11, 11, 35, 15, 6 }, { 6, 12, 8, 20, 25, 9 },
        { 7, 12, 12, 28, 12, 3 }, { 8, 6, 12, 22, 18, 7 },  { 9, 9, 9, 40, 0, 2 },
        { 10, 8, 11, 10, 40, 9 }, { 11, 12, 10, 30, 20, 8 }, { 12, 5, 5, 25, 25, 5 },
    };

    OracleTally tally;
    for (const Spec& spec : specs) {
        NavGrid grid = navfix::RandomGrid(spec.w, spec.h, spec.seed, spec.wall, spec.mud, spec.mudMax);
        const std::vector<Cell> cells = AllCells(grid);
        const std::string said = disagreement(grid, cells, cells, tally);
        CHECK_MSG(said.empty(), "seed " + std::to_string(spec.seed) + ": " + said);
    }
    CHECK_MSG(tally.pairs > 60000, "a real number of pairs: " + std::to_string(tally.pairs));
    CHECK_MSG(tally.reachable > 20000 && tally.unreachable > 5000, "both answers, in numbers");
    std::printf("  [S24] oracle, seeded grids: %zu pairs, %zu reachable, %zu unreachable\n", tally.pairs,
                tally.reachable, tally.unreachable);
}

static void testAStarCostsWhatTheFieldSaysOnSampledPairsOfLargerGrids() {
    // 48 by 32 is 1,536 cells: every pair would be two million searches. Ten goals and sixty starts of each,
    // drawn from the generator, which is still 1,800 pairs against a field built from each goal.
    OracleTally tally;
    for (uint64_t seed = 101; seed <= 103; ++seed) {
        NavGrid grid = navfix::RandomGrid(48, 32, seed, 22, 15, 9);
        navfix::SplitMix64 pick(seed * 7919u);
        std::vector<Cell> goals, starts;
        for (int i = 0; i < 10; ++i) goals.push_back(Cell{ pick.below(48), pick.below(32) });
        for (int i = 0; i < 60; ++i) starts.push_back(Cell{ pick.below(48), pick.below(32) });
        const std::string said = disagreement(grid, goals, starts, tally);
        CHECK_MSG(said.empty(), "seed " + std::to_string(seed) + ": " + said);
    }
    CHECK_MSG(tally.pairs == 1800 && tally.reachable > 600, "the sample was drawn and most of it is a path");
}

static void testARouteCostsWhatLeavingItsCellsCostsSoOneWayIsNotTheOther() {
    // THE LEAVE-COST RULE, from the search's side. Three ground cells and a cell of mud at the end. Walking
    // toward the mud, its cost is never paid (it is the goal, not a cell left); walking away from it, it is
    // the first thing paid. The field says the same, and the header now does too.
    NavGrid strip = FromPicture({ "...5" });
    const NavGrid::Path toward = strip.FindPath(Cell{0, 0}, Cell{3, 0});
    const NavGrid::Path away = strip.FindPath(Cell{3, 0}, Cell{0, 0});
    CHECK_MSG(toward.found && away.found, "both ways are open");
    CHECK_MSG(toward.cost == 30u, "three steps off ground, and the mud at the end is never left");
    CHECK_MSG(away.cost == 5u * 10u + 10u + 10u, "off the mud first: fifty, then two steps off ground");

    strip.Build({ Cell{3, 0} });
    CHECK_MSG(strip.DistanceAt(0, 0) == toward.cost, "the field walking toward the mud says what the search does");
    strip.Build({ Cell{0, 0} });
    CHECK_MSG(strip.DistanceAt(3, 0) == away.cost, "and walking away from it");

    // And at the start: standing IN mud, the first step is dear, whichever way it goes.
    NavGrid mud = FromPicture({ "5.." });
    CHECK_MSG(mud.FindPath(Cell{0, 0}, Cell{2, 0}).cost == 5u * 10u + 10u, "the start's own cost is paid");
}

static void testAPathNeedsAnOpenStartAndGoalInsideTheGrid() {
    NavGrid grid = FromPicture({ "..#", "...", "..." });
    const std::vector<std::pair<Cell, Cell>> refused = {
        { Cell{2, 0}, Cell{0, 0} },   // the start is a wall
        { Cell{0, 0}, Cell{2, 0} },   // the goal is a wall
        { Cell{2, 0}, Cell{2, 0} },   // both, and the same cell
        { Cell{3, 0}, Cell{0, 0} },   // the start is one past the width
        { Cell{0, 0}, Cell{0, 3} },   // the goal is one past the height
        { Cell{99, 99}, Cell{0, 0} }, // nowhere near
        { Cell{0xFFFFFFFFu, 0}, Cell{0, 0} },
    };
    for (const auto& [start, goal] : refused) {
        const NavGrid::Path path = grid.FindPath(start, goal);
        CHECK_MSG(!path.found && path.cells.empty() && path.cost == NavGrid::kUnreachable,
                  "not found, no cells, the unreachable sentinel: " + cellText(start) + " to " + cellText(goal));
        CHECK_MSG(path.expanded == 0 && path.generated == 0, "and nothing was searched");
    }

    NavGrid unsized;
    CHECK_MSG(!unsized.FindPath(Cell{0, 0}, Cell{0, 0}).found, "a grid that was never sized has no cells to walk");
}

static void testAStartThatIsTheGoalIsOneCellAndCostsNothing() {
    NavGrid grid = open(4, 4);
    grid.SetCost(2, 2, 9);   // its cost is not paid: no step leaves it
    const NavGrid::Path path = grid.FindPath(Cell{2, 2}, Cell{2, 2});
    CHECK_MSG(path.found && path.cost == 0u && path.cells.size() == 1 && path.cells[0] == (Cell{2, 2}),
              "one cell, no cost, however dear the cell");
    CHECK_MSG(path.expanded == 1u && path.generated == 1u, "and exactly one expansion");
}

static void testAPathDoesNotCutTheSeamBetweenTwoWallsOrClipOneWallsCorner() {
    // The corner rule from the search's side, as the field's case above it states it.
    NavGrid sealed = open(3, 3);
    sealed.SetCost(1, 0, NavGrid::kBlocked);
    sealed.SetCost(0, 1, NavGrid::kBlocked);
    CHECK_MSG(!sealed.FindPath(Cell{0, 0}, Cell{1, 1}).found, "two walls meeting at a corner seal what is behind them");

    NavGrid oneWall = open(3, 3);
    oneWall.SetCost(1, 0, NavGrid::kBlocked);
    const NavGrid::Path path = oneWall.FindPath(Cell{0, 0}, Cell{1, 1});
    CHECK_MSG(path.found && path.cost == 20u, "one wall still refuses the diagonal past its corner: two straight steps, not one diagonal");
    CHECK_MSG(path.cells.size() == 3 && path.cells[1] == (Cell{0, 1}), "and the path goes round it, below");

    NavGrid clear = open(3, 3);
    clear.SetCost(2, 2, NavGrid::kBlocked);
    CHECK_MSG(clear.FindPath(Cell{0, 0}, Cell{1, 1}).cost == 14u, "with the corner open, the diagonal is fourteen");
}

static void testAPathGoesRoundMudWhenRoundIsCheaperAndThroughItWhenItIsNot() {
    NavGrid grid = open(5, 3);
    grid.SetCost(2, 1, 20);
    const NavGrid::Path round = grid.FindPath(Cell{3, 1}, Cell{0, 1});
    CHECK_MSG(round.found && round.cost == 14u + 10u + 14u, "thirty-eight round, as the field says");
    bool throughMud = false;
    for (const Cell& cell : round.cells) throughMud = throughMud || cell == (Cell{2, 1});
    CHECK_MSG(!throughMud, "and not through the mud:" + PathPicture(grid, round.cells));

    NavGrid walled = open(5, 3);
    walled.SetCost(2, 1, 20);
    for (uint32_t x = 0; x < 5; ++x) {
        walled.SetCost(x, 0, NavGrid::kBlocked);
        walled.SetCost(x, 2, NavGrid::kBlocked);
    }
    const NavGrid::Path through = walled.FindPath(Cell{4, 1}, Cell{0, 1});
    CHECK_MSG(through.found && through.cost == 10u + 10u + 20u * 10u + 10u && through.cells.size() == 5,
              "with the ways round walled off, the mud is crossed and paid for: two steps, the mud's twenty tens, one more");
}

static void testTheOverflowGuardRefusesWhatCannotBePricedAndTakesTheLastThatFits() {
    // The field's own case (testADistanceThatWouldNotFit...), asked of the search: a one-cell corridor of the
    // dearest ground climbs 655,350 a step, so 6,553 steps fit under kMaxDistance and 6,554 do not. A total
    // that wrapped would be a small number, and the search would call a long way home a short one.
    NavGrid corridor;
    CHECK(corridor.Resize(7000, 1));
    corridor.Fill(65535);
    constexpr uint32_t kPerStep = NavGrid::kStraightStep * 65535u;

    const NavGrid::Path last = corridor.FindPath(Cell{6553, 0}, Cell{0, 0});
    CHECK_MSG(last.found && last.cost == 6553u * kPerStep, "the last start that fits is found at its exact price");
    CHECK_MSG(last.cells.size() == 6554, "over its 6,554 cells");
    CHECK_MSG(last.expanded == 7000u && last.generated == 7000u,
              "after expanding the whole corridor: the heuristic is ten a cell against a price of 655,350, so the cells "
              "behind the start are all cheaper than the goal's total and are searched first (counts pinned)");

    const NavGrid::Path past = corridor.FindPath(Cell{6554, 0}, Cell{0, 0});
    CHECK_MSG(!past.found && past.cost == NavGrid::kUnreachable, "one step further is refused, not wrapped");
    CHECK_MSG(!corridor.FindPath(Cell{6999, 0}, Cell{0, 0}).found, "and so is everything behind it");

    corridor.Build({ Cell{0, 0} });
    CHECK_MSG(corridor.DistanceAt(6553, 0) == last.cost && corridor.DistanceAt(6554, 0) == NavGrid::kUnreachable,
              "the same two answers the field gives");
}

static void testARouteThatCostsExactlyTheLargestDistanceIsFoundAndOneMoreIsRefused() {
    // The guard's boundary, which the case above does not reach: kMaxDistance is the largest number that is a distance, so a route that
    // lands exactly on it is a route and the next number up is not. Every step of a straight run costs a multiple of ten, so the total has
    // to be made with ONE diagonal step (a fourteen) to end in a four: a corridor along row 0, whose last cell is left on a diagonal onto
    // row 1 (row 1 is wall but for the two cells the corner rule needs and the goal). The straight cells add up to 429,496,728 (6,553 of
    // the dearest ground and one of 45,873), so the total is 10 * 429,496,728 + 14 * 1 = 4,294,967,294. Worked out by arithmetic, not read
    // off the search; the field says the same.
    constexpr uint32_t kLast = 6555;   // the goal's column
    NavGrid corridor;
    CHECK(corridor.Resize(kLast + 1, 2));
    for (uint32_t x = 0; x <= kLast; ++x) corridor.SetCost(x, 1, NavGrid::kBlocked);
    corridor.SetCost(kLast - 1, 1, NavGrid::kNormal);
    corridor.SetCost(kLast, 1, NavGrid::kNormal);
    for (uint32_t x = 0; x < kLast - 2; ++x) corridor.SetCost(x, 0, 65535);
    corridor.SetCost(kLast - 2, 0, 45873);
    corridor.SetCost(kLast - 1, 0, NavGrid::kNormal);
    corridor.SetCost(kLast, 0, NavGrid::kNormal);

    const NavGrid::Path exact = corridor.FindPath(Cell{ 0, 0 }, Cell{ kLast, 1 });
    CHECK_MSG(exact.found && exact.cost == NavGrid::kMaxDistance, "a route that costs exactly kMaxDistance is found, at that price: " + std::to_string(exact.cost));
    const Cell goalCell{ kLast, 1 };
    const Cell lastOnTheRow{ kLast - 1, 0 };
    const bool alongTheRow = exact.cells.size() == size_t{ kLast } + 1 && exact.cells.back() == goalCell && exact.cells[exact.cells.size() - 2] == lastOnTheRow;
    CHECK_MSG(alongTheRow, "along the corridor and off its last cell on the diagonal");
    corridor.Build({ Cell{ kLast, 1 } });
    CHECK_MSG(corridor.DistanceAt(0, 0) == NavGrid::kMaxDistance, "and the field agrees, on the same boundary");

    corridor.SetCost(kLast - 2, 0, 45874);   // one more on one cell: ten more on the total
    CHECK_MSG(!corridor.FindPath(Cell{ 0, 0 }, Cell{ kLast, 1 }).found, "ten past it is refused, not wrapped to a small number");
    corridor.Build({ Cell{ kLast, 1 } });
    CHECK_MSG(corridor.DistanceAt(0, 0) == NavGrid::kUnreachable, "as the field refuses it");

    corridor.SetCost(kLast - 2, 0, 45872);   // ten less: found at kMaxDistance - 10
    const NavGrid::Path below = corridor.FindPath(Cell{ 0, 0 }, Cell{ kLast, 1 });
    CHECK_MSG(below.found && below.cost == NavGrid::kMaxDistance - 10u, "ten under it is found at its exact price");
}

static void testTheSearchStopsAtTheGoalAndTheHeuristicEarnsItsKeep() {
    // COUNTS ARE ASSERTED, MILLISECONDS ARE RECORDED. A heuristic that stopped helping would still return the
    // right path, only through more cells; the time says so only on the machine that measured it, the count says
    // so everywhere. On open ground the octile distance is exact, so the search walks the path and little else.
    NavGrid openMap = open(64, 64);
    const NavGrid::Path diagonal = openMap.FindPath(Cell{0, 0}, Cell{63, 63});
    CHECK_MSG(diagonal.found && diagonal.cost == 63u * 14u, "sixty-three diagonals");
    CHECK_MSG(diagonal.expanded == 64u && diagonal.generated == 314u, "64 expansions to cross 64 cells (counts pinned)");

    const NavGrid::Path row = openMap.FindPath(Cell{0, 10}, Cell{63, 10});
    CHECK_MSG(row.cost == 630u && row.expanded == 64u && row.generated == 192u, "a straight run: 64 expansions");

    const NavGrid::Path knight = openMap.FindPath(Cell{0, 0}, Cell{63, 31});
    CHECK_MSG(knight.cost == 754u && knight.expanded == 64u && knight.generated == 252u, "an awkward slope: still 64");

    const uint32_t reached = openMap.Build({ Cell{63, 63} });
    CHECK_MSG(diagonal.expanded * 50 < reached, "against 4,096 cells the field has to reach for the same answer");
}

static void testASearchAtTheCellCapFindsItsWayAndTouchesAlmostNothing() {
    NavGrid grid;
    CHECK(grid.Resize(1024, 1024));

    NavGrid::PathBuffers buffers;
    const auto before = std::chrono::steady_clock::now();
    const NavGrid::Path path = grid.FindPath(Cell{0, 0}, Cell{1023, 1023}, buffers);
    const auto after = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(after - before).count();

    CHECK_MSG(path.found && path.cost == 1023u * 14u && path.cells.size() == 1024,
              "a million cells, and a diagonal across them");
    CHECK_MSG(path.expanded == 1024u && path.generated == 5114u, "found by expanding 1,024 of them (counts pinned)");

    // A number to read and never to gate: the search's milliseconds are the machine's.
    std::printf("  [S24] FindPath, 1024 x 1024 open, corner to corner: %.3f ms, %u expanded of %zu cells "
                "(recorded, not asserted)\n", ms, path.expanded, grid.CellCount());
}

static void testThePathPicturesArePinnedSoAnyChangeOfTieBreakIsVisible() {
    // THE PATH, WRITTEN DOWN, as testTheWholeFieldIsPinned writes the field down. On open ground every route of
    // the same shape costs the same, so WHICH ONE the search returns is nothing but its tie-break: lower h first
    // among equal f, then the cell pushed first, then the neighbour order. Any change to any of the three moves
    // a character of one of these pictures. Read before they were pinned (and re-derived by an independent
    // reference, docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py), not pasted:
    //
    //   A: the diagonals come first, then the straights - the search leans toward the goal's row last;
    //   B: two ways round a block of the same length, and it goes below it (the neighbour order puts down
    //      before up, so the lower route is pushed first);
    //   C: the wall's gap is the only way, the mud at (6,2) is passed on the open row below it, and going
    //      back the other way is the SAME cells, with different counts.
    NavGrid a = open(9, 6);
    const NavGrid::Path pathA = a.FindPath(Cell{0, 0}, Cell{8, 5});
    CHECK_MSG(PathPicture(a, pathA.cells) ==
                  "\nS........\n.*.......\n..*......\n...*.....\n....*....\n.....***G\n",
              "scene A:" + PathPicture(a, pathA.cells));
    CHECK_MSG(pathA.cost == 100u && pathA.expanded == 9u && pathA.generated == 30u, "A's cost and counts");

    NavGrid b = FromPicture({ ".........", ".........", "....###..", "....###..", ".........", "........." });
    const NavGrid::Path pathB = b.FindPath(Cell{0, 3}, Cell{8, 3});
    CHECK_MSG(PathPicture(b, pathB.cells) ==
                  "\n.........\n.........\n....###..\nS**.###.G\n...*****.\n.........\n",
              "scene B:" + PathPicture(b, pathB.cells));
    CHECK_MSG(pathB.cost == 88u && pathB.expanded == 11u && pathB.generated == 28u, "B's cost and counts");

    NavGrid c = open(9, 5);
    for (uint32_t y = 0; y < 4; ++y) c.SetCost(4, y, NavGrid::kBlocked);
    c.SetCost(6, 2, 5);
    const NavGrid::Path there = c.FindPath(Cell{0, 0}, Cell{8, 4});
    CHECK_MSG(PathPicture(c, there.cells) == "\nS...#....\n.*..#....\n..*.#.5..\n...*#....\n...*****G\n",
              "scene C:" + PathPicture(c, there.cells));
    CHECK_MSG(there.cost == 102u && there.expanded == 16u && there.generated == 29u, "C's cost and counts");

    const NavGrid::Path back = c.FindPath(Cell{8, 4}, Cell{0, 0});
    CHECK_MSG(PathPicture(c, back.cells) == "\nG...#....\n*...#....\n.*..#.5..\n..*.#....\n...*****S\n",
              "scene C, the other way:" + PathPicture(c, back.cells));
    CHECK_MSG(back.cost == 102u && back.expanded == 15u && back.generated == 38u, "same cost, other counts");
}

static void testBuffersReusedAcrossSearchesAndGridsGiveTheAnswersOfFreshOnes() {
    // The scratch forgets by stamping, not by clearing, and that is only safe if nothing a search writes is
    // ever read by the next. A long run of different searches through ONE buffer - across two grids of
    // different sizes, a not-found in the middle, a start that is the goal - must equal each search with a
    // fresh one, counts included.
    NavGrid small = navfix::RandomGrid(12, 9, 31, 25, 15, 6);
    NavGrid large = navfix::RandomGrid(30, 20, 32, 20, 20, 9);
    NavGrid::PathBuffers shared;
    navfix::SplitMix64 pick(99);

    size_t compared = 0;
    bool same = true;
    std::string first;
    for (int i = 0; i < 400; ++i) {
        const NavGrid& grid = (i % 3 == 2) ? large : small;
        const Cell start{ pick.below(grid.Width()), pick.below(grid.Height()) };
        const Cell goal{ pick.below(grid.Width()), pick.below(grid.Height()) };
        const NavGrid::Path reused = grid.FindPath(start, goal, shared);
        const NavGrid::Path fresh = grid.FindPath(start, goal);
        ++compared;
        const bool equal = reused.found == fresh.found && reused.cost == fresh.cost && reused.cells == fresh.cells &&
                           reused.expanded == fresh.expanded && reused.generated == fresh.generated;
        if (!equal && same) {
            same = false;
            first = "search " + std::to_string(i) + " from " + cellText(start) + " to " + cellText(goal);
        }
    }
    CHECK_MSG(same, "a reused buffer changed an answer at " + first);
    CHECK_EQ(compared, size_t{400});
}

static void testAStepOffEveryCostThereIsIsPricedInFullAndTheSearchAgreesWithTheField() {
    // THE WIDTH OF A STEP, ONE COST AT A TIME. A step costs 10 or 14 times the cost of the cell LEFT, and 14 times 4,682 is the
    // first that does not fit in 16 bits, 10 times 6,554 the first that does not for a straight one: a search that priced a step
    // in 16 bits is right for every cost the other cases use (a few units) and wrong from there. On a grid of two by two with the
    // cost under test at the start, the search, the field (which is another algorithm over the same arithmetic) and the sum
    // written here have to be the same number for every cost from 2 to 65,535; the diagonal is the cheaper way only for the
    // smallest costs, so the line's own price is held to 14 times the cost too, which no search needs to take.
    NavGrid grid = open(2, 2);
    NavGrid::PathBuffers buffers;
    size_t wrong = 0;
    uint32_t firstWrong = 0;
    std::string what;
    for (uint32_t cost = 2; cost <= 65535; ++cost) {
        grid.SetCost(0, 0, static_cast<NavGrid::Cost>(cost));
        const uint32_t straight = 10u * cost;
        const uint32_t viaCorner = straight + 10u;                      // the first step to the corner, then one off an ordinary cell
        const uint32_t diagonal = 14u * cost;
        const uint32_t toTheDiagonal = std::min(diagonal, viaCorner);
        const NavGrid::Path right = grid.FindPath(Cell{ 0, 0 }, Cell{ 1, 0 }, buffers);
        const NavGrid::Path down = grid.FindPath(Cell{ 0, 0 }, Cell{ 0, 1 }, buffers);
        const NavGrid::Path across = grid.FindPath(Cell{ 0, 0 }, Cell{ 1, 1 }, buffers);
        grid.Build({ Cell{ 1, 0 } });
        const uint32_t fieldRight = grid.DistanceAt(0, 0);
        grid.Build({ Cell{ 1, 1 } });
        const uint32_t fieldAcross = grid.DistanceAt(0, 0);
        uint64_t line = 0;
        const bool sees = grid.LineOfSight(Cell{ 0, 0 }, Cell{ 1, 1 }, &line);
        const bool ok = right.found && right.cost == straight && down.found && down.cost == straight && across.found &&
                        across.cost == toTheDiagonal && fieldRight == straight && fieldAcross == toTheDiagonal && sees && line == diagonal;
        if (!ok && wrong++ == 0) {
            firstWrong = cost;
            what = "right " + std::to_string(right.cost) + " down " + std::to_string(down.cost) + " across " + std::to_string(across.cost) +
                   " field " + std::to_string(fieldRight) + "/" + std::to_string(fieldAcross) + " line " + std::to_string(line) + " (want " +
                   std::to_string(straight) + ", " + std::to_string(toTheDiagonal) + ", line " + std::to_string(diagonal) + ")";
        }
    }
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " costs priced wrong, the first " + std::to_string(firstWrong) + ": " + what);
}

static void testAStarCostsWhatTheFieldSaysOnGridsWhoseMudSpansEveryMagnitude() {
    // The oracle of the cases above draws mud of a few units, which leaves every defect that needs a cost in the hundreds or the tens of
    // thousands unvisited. These grids draw each mud cell's cost with a random NUMBER OF BITS (1 to 16) and then a cost of that many bits,
    // so a small grid holds costs of every magnitude between 2 and 65,535, and every pair of cells is searched and held to the field.
    struct Spec { uint64_t seed; uint32_t w, h, wall, mud; };
    const Spec specs[] = { { 101, 6, 5, 10, 60 }, { 102, 7, 5, 15, 55 }, { 103, 6, 6, 5, 70 },  { 104, 8, 4, 10, 60 },
                           { 105, 5, 7, 20, 50 }, { 106, 7, 6, 10, 65 }, { 107, 6, 7, 15, 60 }, { 108, 9, 4, 5, 75 },
                           { 109, 5, 8, 10, 60 }, { 110, 8, 5, 20, 55 }, { 111, 6, 6, 0, 80 },  { 112, 7, 7, 10, 60 },
                           { 113, 10, 4, 10, 65 }, { 114, 4, 10, 10, 65 }, { 115, 8, 6, 15, 60 }, { 116, 6, 8, 5, 70 } };
    OracleTally tally;
    uint32_t dearest = 0;
    size_t mud = 0;
    for (const Spec& spec : specs) {
        NavGrid grid = navfix::RandomGridWide(spec.w, spec.h, spec.seed, spec.wall, spec.mud);
        for (const Cell& cell : AllCells(grid)) {
            if (grid.Blocked(cell.x, cell.y)) continue;
            const uint32_t cost = grid.CostAt(cell.x, cell.y);
            if (cost > 1) ++mud;
            dearest = std::max(dearest, cost);
        }
        const std::vector<Cell> cells = AllCells(grid);
        const std::string said = disagreement(grid, cells, cells, tally);
        CHECK_MSG(said.empty(), "seed " + std::to_string(spec.seed) + ": " + said);
    }
    CHECK_MSG(mud > 350 && dearest > 60000, "the grids hold costs across the whole range: " + std::to_string(mud) + " mud cells, the dearest " + std::to_string(dearest));
    CHECK_MSG(tally.reachable > 3000 && tally.unreachable > 200, "with pairs that are reachable and pairs that are not: " + std::to_string(tally.reachable) + " and " + std::to_string(tally.unreachable));
}

static void testALineAcrossAMillionCellsOfTheDearestGroundIsPricedAndSmoothedInSixtyFourBits() {
    // 1,048,575 steps of 655,350 each: 687,183,626,250, which is 160 times 2^32 and then some (nav_reference.py `review`). The line's price
    // is a 64-bit number (a path of that many cells is priced by Smooth against the same sum, and a 32-bit one wraps in both places).
    NavGrid row;
    CHECK(row.Resize(static_cast<uint32_t>(NavGrid::kMaxCells), 1));
    row.Fill(65535);
    const Cell last{ static_cast<uint32_t>(NavGrid::kMaxCells) - 1u, 0 };
    uint64_t price = 0;
    CHECK(row.LineOfSight(Cell{ 0, 0 }, last, &price));
    CHECK_EQ(price, uint64_t{ 687183626250ull });

    // The same row smoothed from three cells: the middle is dropped only if the line's price compares to the sum of the two hops' prices
    // (327,675,000,000 and 359,508,626,250) as the 64-bit numbers they are, which is equal.
    const std::vector<Cell> three{ Cell{ 0, 0 }, Cell{ 500000, 0 }, last };
    CHECK_MSG(row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last }), "the middle of a row at the dearest price is dropped: the line costs what the two hops do");
}

static void testARouteWhoseOpenEntriesPassTwoToTheThirtySecondIsFoundAndTheEntriesAreNotExpanded() {
    // THE WIDTH OF f. A route may be priced all the way to kMaxDistance and an open entry's f (the price so far plus the heuristic) may
    // pass 2^32 without its g passing kMaxDistance: such an entry sorts after every entry of a real route and must never be expanded; kept
    // in 32 bits it wraps to a small number and is expanded first. The corridor of the exact-distance case, with a pocket beside its last
    // stretch: a cell P1 under (6552, 0) at 45,874 and a cell P2 under it (row 2, otherwise wall) at 1. The route takes 4,294,967,294
    // (kMaxDistance) along row 0; P2 is reached at 4,294,967,290 and has a heuristic of 34 to the goal (one diagonal, two straight), so its f
    // is 4,294,967,324, which is 28 past 2^32. Counts worked out by nav_reference.py `review` from the rules: 6,556 cells, 6,557 cells
    // expanded, 6,560 generated (P1 and P2 are two of the generated and neither is expanded).
    constexpr uint32_t kLast = 6555;
    NavGrid corridor;
    CHECK(corridor.Resize(kLast + 1, 3));
    corridor.Fill(NavGrid::kBlocked);
    for (uint32_t x = 0; x < kLast - 2; ++x) corridor.SetCost(x, 0, 65535);
    corridor.SetCost(kLast - 2, 0, 45873);
    corridor.SetCost(kLast - 1, 0, NavGrid::kNormal);
    corridor.SetCost(kLast, 0, NavGrid::kNormal);
    corridor.SetCost(kLast - 1, 1, NavGrid::kNormal);
    corridor.SetCost(kLast, 1, NavGrid::kNormal);
    corridor.SetCost(kLast - 3, 1, 45874);   // P1
    corridor.SetCost(kLast - 3, 2, NavGrid::kNormal);   // P2

    const NavGrid::Path path = corridor.FindPath(Cell{ 0, 0 }, Cell{ kLast, 1 });
    CHECK_MSG(path.found && path.cost == NavGrid::kMaxDistance, "found at kMaxDistance: " + std::to_string(path.cost));
    CHECK_EQ(path.cells.size(), size_t{ 6556 });
    CHECK_MSG(path.expanded == 6557u && path.generated == 6560u,
              "P2's total passes 2^32, so it sorts last and is never expanded: expanded " + std::to_string(path.expanded) + ", generated " + std::to_string(path.generated));
}

static void testTheSearchNumberWrapsAndClearsTheStampsSoNothingOfTheLastRoundIsRead() {
    // The search number is 32 bits and a buffer's stamps hold the number of the search that last wrote each cell. When it comes round to
    // zero the stamps are cleared and it restarts at 1: without the clear, a stamp left by the very first search (number 1) is read as
    // this search's own, and its g and parent (from a different search) steer this one. Four billion searches is not a thing a case runs;
    // NavGridTestAccess sets the number beside the wrap. The first search floods everything reachable from the corner (the goal is walled
    // in, so nothing stops it) and stamps every cell with 1; then the number is set to 0xFFFFFFFF and every search that follows must
    // equal the same search on a fresh buffer, counts and cells, and the number must read 1, 2, 3 ... after the wrap.
    NavGrid grid = navfix::RandomGrid(14, 12, 77, 15, 20, 7);
    grid.SetCost(0, 0, NavGrid::kNormal);
    grid.SetCost(13, 11, NavGrid::kNormal);
    grid.SetCost(12, 10, NavGrid::kBlocked);
    grid.SetCost(12, 11, NavGrid::kBlocked);
    grid.SetCost(13, 10, NavGrid::kBlocked);

    NavGrid::PathBuffers shared;
    const NavGrid::Path flood = grid.FindPath(Cell{ 0, 0 }, Cell{ 13, 11 }, shared);
    CHECK_MSG(!flood.found && flood.expanded > 60, "the first search floods what it can reach and finds nothing: expanded " + std::to_string(flood.expanded));
    CHECK_EQ(NavGridTestAccess::Search(shared), 1u);

    NavGridTestAccess::Search(shared) = 0xFFFFFFFFu;
    std::vector<Cell> open;
    for (const Cell& cell : AllCells(grid)) if (!grid.Blocked(cell.x, cell.y) && !(cell.x == 13 && cell.y == 11)) open.push_back(cell);
    navfix::SplitMix64 pick(5);
    size_t differing = 0;
    std::string first;
    for (uint32_t i = 0; i < 40; ++i) {
        const Cell from = open[pick.below(static_cast<uint32_t>(open.size()))];
        const Cell to = open[pick.below(static_cast<uint32_t>(open.size()))];
        const NavGrid::Path reused = grid.FindPath(from, to, shared);
        const NavGrid::Path fresh = grid.FindPath(from, to);
        if (i == 0) CHECK_MSG(NavGridTestAccess::Search(shared) == 1u, "the wrap restarts the number at 1, not 0 (which every stamp would read as written)");
        const bool equal = reused.found == fresh.found && reused.cost == fresh.cost && reused.cells == fresh.cells &&
                           reused.expanded == fresh.expanded && reused.generated == fresh.generated;
        if (!equal && differing++ == 0) first = "search " + std::to_string(i) + " from " + cellText(from) + " to " + cellText(to);
    }
    CHECK_MSG(differing == 0, std::to_string(differing) + " searches after the wrap differ from a fresh buffer's, the first " + first);
    CHECK_EQ(NavGridTestAccess::Search(shared), 40u);
}

static void testASearchReadsTheCostsAndLeavesTheFieldAlone() {
    // The field is a result of the LAST Build, and a stale one is a caller's decision. A search that rebuilt
    // it, or read it, would make a stale field one thing in one call and another in the next.
    NavGrid grid = open(8, 8);
    grid.Build({ Cell{7, 7} });
    grid.SetCost(3, 3, NavGrid::kBlocked);
    CHECK_MSG(!grid.FieldIsCurrent(), "the field is stale: a wall went up after it was built");

    std::vector<uint32_t> before;
    for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) before.push_back(grid.DistanceAt(x, y));
    const uint64_t hashBefore = grid.Hash();

    const NavGrid::Path path = grid.FindPath(Cell{0, 0}, Cell{7, 7});
    CHECK_MSG(path.found, "the search found its way on a grid whose field is stale");
    CHECK_MSG(!grid.FieldIsCurrent() && grid.Hash() == hashBefore, "and did not make it current, or touch the grid's state");
    std::vector<uint32_t> after;
    for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) after.push_back(grid.DistanceAt(x, y));
    CHECK_MSG(before == after, "or one distance in it");

    // And it sees the wall the stale field does not: (3,3) is on the old diagonal.
    for (const Cell& cell : path.cells) CHECK_MSG(!(cell == (Cell{3, 3})), "the path goes round the wall the field never heard of");

    NavGrid never;
    never.Resize(5, 5);
    CHECK_MSG(never.FindPath(Cell{0, 0}, Cell{4, 4}).found && !never.FieldIsCurrent(),
              "and it needs no Build at all");
}

// --- line of sight and smoothing --------------------------------------------------------------------------------------------------------------
//
// S24, step 3. A path of cells is a staircase; a unit following it walks every stair. Smoothing keeps the corners
// that matter and drops the rest, and two things have to be true of what it drops: nothing in the way (the line
// between the kept cells touches no wall, a grazed corner included) and nothing dearer (a shortcut across mud the
// path went round is not a shortcut). The first is a geometric fact with an exact answer, held here against an
// independent test of it; the second is the grid's own price, held against the path's cost.

namespace {

// Whether the closed segment between the middles of cells a and b meets the closed square of cell c: the
// separating-axis test in doubled coordinates (a middle is a whole number, a square's edge is one more or less),
// all in 64-bit integers. It is NOT the grid's algorithm (which walks the line cell to cell); it asks the question
// of every cell and answers it by geometry, which is what makes it an oracle.
bool segmentTouchesSquare(const Cell& a, const Cell& b, const Cell& c) {
    const int64_t px = 2 * static_cast<int64_t>(a.x), py = 2 * static_cast<int64_t>(a.y);
    const int64_t qx = 2 * static_cast<int64_t>(b.x), qy = 2 * static_cast<int64_t>(b.y);
    const int64_t x0 = 2 * static_cast<int64_t>(c.x) - 1, x1 = 2 * static_cast<int64_t>(c.x) + 1;
    const int64_t y0 = 2 * static_cast<int64_t>(c.y) - 1, y1 = 2 * static_cast<int64_t>(c.y) + 1;

    if (std::min(px, qx) > x1 || std::max(px, qx) < x0) return false;
    if (std::min(py, qy) > y1 || std::max(py, qy) < y0) return false;

    const int64_t dx = qx - px, dy = qy - py;
    int above = 0, below = 0;
    for (const int64_t cx : { x0, x1 }) {
        for (const int64_t cy : { y0, y1 }) {
            const int64_t cross = dx * (cy - py) - dy * (cx - px);
            if (cross > 0) ++above;
            if (cross < 0) ++below;
        }
    }
    return above != 4 && below != 4;
}

// What LineOfSight must answer, by asking every cell of the bounding box.
bool sightByGeometry(const NavGrid& grid, const Cell& a, const Cell& b, size_t* touched = nullptr) {
    bool clear = true;
    for (uint32_t y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y) {
        for (uint32_t x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x) {
            if (!segmentTouchesSquare(a, b, Cell{ x, y })) continue;
            if (touched) ++*touched;
            if (grid.Blocked(x, y)) clear = false;
        }
    }
    return clear;
}

uint64_t pathPrice(const NavGrid& grid, const std::vector<Cell>& cells) {
    uint64_t total = 0;
    for (size_t i = 0; i + 1 < cells.size(); ++i) {
        uint64_t hop = 0;
        if (!grid.LineOfSight(cells[i], cells[i + 1], &hop)) return ~0ull;
        total += hop;
    }
    return total;
}

bool isSubsequenceKeepingTheEnds(const std::vector<Cell>& whole, const std::vector<Cell>& part) {
    if (part.empty() || whole.empty()) return part.empty() && whole.empty();
    if (!(part.front() == whole.front()) || !(part.back() == whole.back())) return false;
    size_t at = 0;
    for (const Cell& cell : part) {
        while (at < whole.size() && !(whole[at] == cell)) ++at;
        if (at == whole.size()) return false;
        ++at;
    }
    return true;
}

std::string cellsText(const std::vector<Cell>& cells) {
    std::string out;
    for (const Cell& cell : cells) out += cellText(cell);
    return out;
}

} // namespace

static void testLineOfSightIsExactlyWhatTheSegmentTouchesOnEveryPairAndEveryWall() {
    // THE EXHAUSTIVE FORM. On an open 7 by 7 grid, for every ordered pair of cells and every cell as the one
    // wall: sight holds exactly when the wall is not among the cells the segment touches. 2,401 pairs, 49 walls
    // each: the walker cannot visit one cell too many (a wall in it would refuse a clear line) or one too few
    // (a wall in the missing cell would pass a blocked one), anywhere on the grid, in any of the eight octants.
    NavGrid grid = open(7, 7);
    const std::vector<Cell> cells = AllCells(grid);

    size_t asked = 0, refused = 0, mismatches = 0;
    std::string first;
    for (const Cell& a : cells) {
        for (const Cell& b : cells) {
            for (const Cell& wall : cells) {
                grid.SetCost(wall.x, wall.y, NavGrid::kBlocked);
                const bool want = !segmentTouchesSquare(a, b, wall);
                const bool got = grid.LineOfSight(a, b);
                grid.SetCost(wall.x, wall.y, NavGrid::kNormal);
                ++asked;
                if (!want) ++refused;
                if (got != want && mismatches++ == 0) {
                    first = cellText(a) + " to " + cellText(b) + " with a wall at " + cellText(wall) +
                            ": wanted " + (want ? "sight" : "none");
                }
            }
        }
    }
    CHECK_MSG(mismatches == 0, std::to_string(mismatches) + " disagreements, the first at " + first);
    CHECK_EQ(asked, size_t{ 7 * 7 * 7 * 7 * 7 * 7 });
    // Each (pair, wall) is refused exactly when the wall is among the cells the pair touches, so the number refused
    // is the number of cells touched summed over the pairs: 14,593 for 7 by 7, which the independent reference
    // (nav_reference.py, exact rationals) gives as well. Both answers occur: 14,593 refused of 117,649 asked.
    CHECK_EQ(refused, size_t{ 14593 });

    // The geometry itself, against exact rationals in an independent reference (docs/planning/2026-12-21-s24-mutants/
    // tools/nav_reference.py, Fractions and a slab test): the cells touched, summed over every pair of a 9 by 9 grid.
    NavGrid nine = open(9, 9);
    size_t touchedTotal = 0;
    for (const Cell& a : AllCells(nine)) {
        for (const Cell& b : AllCells(nine)) sightByGeometry(nine, a, b, &touchedTotal);
    }
    CHECK_EQ(touchedTotal, size_t{ 49057 });
}

static void testLineOfSightOnRandomGridsAgreesWithTheGeometryAndIsSymmetric() {
    // Walls in the hundreds across grids of three sizes, every pair of open cells of the small ones and sampled
    // pairs of a large one: LineOfSight equals the geometric answer, and a to b equals b to a.
    size_t pairs = 0, sighted = 0, mismatches = 0, asymmetric = 0;
    std::string first;
    const auto compare = [&](const NavGrid& grid, const Cell& a, const Cell& b) {
        ++pairs;
        const bool got = grid.LineOfSight(a, b);
        const bool want = !grid.Blocked(a.x, a.y) && !grid.Blocked(b.x, b.y) && sightByGeometry(grid, a, b);
        if (got) ++sighted;
        if (got != want && mismatches++ == 0) first = cellText(a) + " to " + cellText(b);
        if (got != grid.LineOfSight(b, a)) ++asymmetric;
    };

    for (uint64_t seed = 201; seed <= 206; ++seed) {
        NavGrid grid = navfix::RandomGrid(9, 9, seed, 10 + static_cast<uint32_t>(seed - 201) * 5, 20, 6);
        for (const Cell& a : AllCells(grid)) {
            for (const Cell& b : AllCells(grid)) compare(grid, a, b);
        }
    }
    NavGrid big = navfix::RandomGrid(40, 30, 207, 12, 10, 5);
    navfix::SplitMix64 pick(207);
    for (int i = 0; i < 3000; ++i) {
        // A statement each: braces order a cell's two draws and not the two cells, which GCC 13 and Clang 18 took in different orders.
        const Cell to{ pick.below(40), pick.below(30) };  // drawn first, GCC's order
        const Cell from{ pick.below(40), pick.below(30) };
        compare(big, from, to);
    }

    CHECK_MSG(mismatches == 0, std::to_string(mismatches) + " disagreements, the first " + first);
    CHECK_EQ(asymmetric, size_t{ 0 });
    CHECK_MSG(sighted > pairs / 5 && sighted < pairs * 9 / 10, "sight was neither rare nor the rule: " + std::to_string(sighted) +
                                                                " of " + std::to_string(pairs));
}

static void testALineThroughACornerTouchesBothSideCellsAndOneThroughAnEdgeTouchesBoth() {
    // The two places a supercover is easy to get wrong. (0,0) to (2,2) goes through the lattice corner at
    // (0.5,0.5) and (1.5,1.5): the side cells (1,0) and (0,1) are touched there, and a wall in either refuses it.
    for (const Cell& wall : { Cell{ 1, 0 }, Cell{ 0, 1 }, Cell{ 2, 1 }, Cell{ 1, 2 } }) {
        NavGrid grid = open(3, 3);
        grid.SetCost(wall.x, wall.y, NavGrid::kBlocked);
        CHECK_MSG(!grid.LineOfSight(Cell{ 0, 0 }, Cell{ 2, 2 }), "a diagonal grazing the corner of a wall at " + cellText(wall));
        CHECK_MSG(!grid.LineOfSight(Cell{ 2, 2 }, Cell{ 0, 0 }), "and the other way");
    }
    NavGrid free = open(3, 3);
    free.SetCost(2, 0, NavGrid::kBlocked);
    free.SetCost(0, 2, NavGrid::kBlocked);
    CHECK_MSG(free.LineOfSight(Cell{ 0, 0 }, Cell{ 2, 2 }), "walls at the far corners are not on the line");

    // (0,1) to (2,0): the line crosses the boundary between (1,0) and (1,1) at its middle, so it is IN both.
    NavGrid edge = open(3, 3);
    edge.SetCost(1, 1, NavGrid::kBlocked);
    CHECK_MSG(!edge.LineOfSight(Cell{ 0, 1 }, Cell{ 2, 0 }), "a line across the edge between two cells is in both");
    edge.SetCost(1, 1, NavGrid::kNormal);
    edge.SetCost(1, 2, NavGrid::kBlocked);
    CHECK_MSG(edge.LineOfSight(Cell{ 0, 1 }, Cell{ 2, 0 }), "and not in a third");

    // Two cells that are the same cell see each other, if open; neighbours see each other past anything beside them.
    NavGrid one = open(3, 3);
    one.SetCost(1, 0, NavGrid::kBlocked);
    CHECK_MSG(one.LineOfSight(Cell{ 0, 1 }, Cell{ 0, 1 }) && one.LineOfSight(Cell{ 0, 1 }, Cell{ 1, 1 }),
              "a cell sees itself and a neighbour");
    uint64_t price = 99;
    CHECK_MSG(one.LineOfSight(Cell{ 0, 1 }, Cell{ 0, 1 }, &price) && price == 0u, "at no price");
}

static void testLineOfSightNeedsOpenEndsInsideTheGridAndZeroesThePriceWhenRefused() {
    NavGrid grid = FromPicture({ "..#", "...", "..." });
    uint64_t price = 12345;
    CHECK_MSG(!grid.LineOfSight(Cell{ 2, 0 }, Cell{ 0, 0 }, &price) && price == 0u, "a wall as the start: refused, price zero");
    price = 12345;
    CHECK_MSG(!grid.LineOfSight(Cell{ 0, 0 }, Cell{ 2, 0 }, &price) && price == 0u, "a wall as the end");
    price = 12345;
    CHECK_MSG(!grid.LineOfSight(Cell{ 0, 0 }, Cell{ 3, 0 }, &price) && price == 0u, "one past the width");
    CHECK_MSG(!grid.LineOfSight(Cell{ 0, 0 }, Cell{ 0, 9 }) && !grid.LineOfSight(Cell{ 0xFFFFFFFFu, 0 }, Cell{ 0, 0 }),
              "nowhere near, and a coordinate that would wrap");
    NavGrid unsized;
    CHECK_MSG(!unsized.LineOfSight(Cell{ 0, 0 }, Cell{ 0, 0 }), "a grid with no cells");

    price = 12345;
    CHECK_MSG(grid.LineOfSight(Cell{ 0, 0 }, Cell{ 1, 2 }, nullptr) && grid.LineOfSight(Cell{ 0, 0 }, Cell{ 1, 2 }, &price),
              "a null price is allowed");
}

static void testTheDigitalLinePriceIsThePathsPriceAndIsAsymmetricLikeIt() {
    // The price is leave-cost along the digital line, the cell in each column nearest the true line, half up.
    NavGrid openMap = open(9, 6);
    uint64_t price = 0;
    CHECK(openMap.LineOfSight(Cell{ 0, 0 }, Cell{ 8, 5 }, &price));
    CHECK_MSG(price == 5u * 14u + 3u * 10u, "eight steps: five diagonals, three straight");
    CHECK(openMap.LineOfSight(Cell{ 8, 5 }, Cell{ 0, 0 }, &price));
    CHECK_MSG(price == 100u, "and the same coming back over ground that is all one cost");

    // Adjacent cells: exactly one step, so a path's own steps add up to its cost.
    NavGrid strip = FromPicture({ "...5" });
    CHECK(strip.LineOfSight(Cell{ 0, 0 }, Cell{ 3, 0 }, &price));
    CHECK_MSG(price == 30u, "toward the mud: the mud is never left");
    CHECK(strip.LineOfSight(Cell{ 3, 0 }, Cell{ 0, 0 }, &price));
    CHECK_MSG(price == 70u, "away from it: the mud's fifty first");

    // A line straight through mud: clear, and dear.
    NavGrid mud = FromPicture({ ".......", ".55555.", "......." });
    CHECK(mud.LineOfSight(Cell{ 0, 1 }, Cell{ 6, 1 }, &price));
    CHECK_MSG(price == 10u + 5u * 50u, "ten off the first cell and fifty off each of five mud cells");

    // Over a seeded grid, every pair: how many are in sight, what they sum to, and how many cost one way what
    // they do not cost the other. The three numbers are an independent reference's (nav_reference.py).
    NavGrid grid = navfix::RandomGrid(9, 9, 41, 15, 25, 6);
    size_t pairs = 0, sight = 0, asymmetric = 0;
    uint64_t sum = 0;
    for (const Cell& a : AllCells(grid)) {
        if (grid.Blocked(a.x, a.y)) continue;
        for (const Cell& b : AllCells(grid)) {
            if (grid.Blocked(b.x, b.y)) continue;
            ++pairs;
            uint64_t forward = 0, backward = 0;
            if (!grid.LineOfSight(a, b, &forward)) continue;
            ++sight;
            sum += forward;
            grid.LineOfSight(b, a, &backward);
            if (forward != backward) ++asymmetric;
        }
    }
    CHECK_EQ(pairs, size_t{ 4624 });
    CHECK_EQ(sight, size_t{ 2144 });
    CHECK_EQ(sum, uint64_t{ 154470 });
    CHECK_EQ(asymmetric, size_t{ 1394 });
}

static void testSmoothingKeepsOnlyTheCornersThatMatterOnTheThreePinnedScenes() {
    const auto smoothed = [](NavGrid& grid, const Cell& from, const Cell& to) {
        const NavGrid::Path path = grid.FindPath(from, to);
        return std::make_pair(path, grid.Smooth(path.cells));
    };

    NavGrid a = open(9, 6);
    const auto [pathA, smoothA] = smoothed(a, Cell{ 0, 0 }, Cell{ 8, 5 });
    CHECK_MSG(smoothA == (std::vector<Cell>{ { 0, 0 }, { 8, 5 } }),
              "scene A, a staircase over open ground, is one hop: " + cellsText(smoothA));
    CHECK_EQ(pathA.cells.size(), size_t{ 9 });

    NavGrid b = FromPicture({ ".........", ".........", "....###..", "....###..", ".........", "........." });
    const auto [pathB, smoothB] = smoothed(b, Cell{ 0, 3 }, Cell{ 8, 3 });
    CHECK_MSG(smoothB == (std::vector<Cell>{ { 0, 3 }, { 6, 4 }, { 8, 3 } }), "scene B, round a block: " + cellsText(smoothB));
    CHECK_MSG(pathPrice(b, smoothB) == pathB.cost, "and the two hops price exactly what the path cost: " + std::to_string(pathB.cost));

    NavGrid c = open(9, 5);
    for (uint32_t y = 0; y < 4; ++y) c.SetCost(4, y, NavGrid::kBlocked);
    c.SetCost(6, 2, 5);
    const auto [there, smoothThere] = smoothed(c, Cell{ 0, 0 }, Cell{ 8, 4 });
    CHECK_MSG(smoothThere == (std::vector<Cell>{ { 0, 0 }, { 3, 4 }, { 8, 4 } }), "scene C: " + cellsText(smoothThere));
    const auto [back, smoothBack] = smoothed(c, Cell{ 8, 4 }, Cell{ 0, 0 });
    CHECK_MSG(smoothBack == (std::vector<Cell>{ { 8, 4 }, { 3, 4 }, { 0, 0 } }), "scene C the other way: " + cellsText(smoothBack));
    CHECK_MSG(there.cost == back.cost && pathPrice(c, smoothThere) == there.cost, "same cost, and no more for the shortcut");
}

static void testASmoothedPathNeverCrossesDearerGroundThanTheWayItWentRound() {
    // THE COST-AWARE RULE. A path round a pond of mud has sight of the far shore straight across it, and a smoother
    // that only asked for sight would take the line. Here the line costs 260 and the way round 68.
    NavGrid pond = FromPicture({ ".......", ".55555.", "......." });
    const NavGrid::Path around = pond.FindPath(Cell{ 0, 1 }, Cell{ 6, 1 });
    uint64_t straight = 0;
    CHECK(pond.LineOfSight(Cell{ 0, 1 }, Cell{ 6, 1 }, &straight));
    CHECK_MSG(around.cost == 68u && straight == 260u, "the way round costs 68, straight across 260");
    const std::vector<Cell> kept = pond.Smooth(around.cells);
    CHECK_MSG(kept == (std::vector<Cell>{ { 0, 1 }, { 2, 0 }, { 5, 0 }, { 6, 1 } }), "smoothed along the shore: " + cellsText(kept));
    CHECK_MSG(pathPrice(pond, kept) == 68u, "at the price of the way round");

    // The margin is two. One cell of mud costing 2 makes the straight line 70 against the path's 68: refused;
    // a smoother with a rounding slip in the comparison (a less-than for a less-or-equal, or the reverse) is
    // wrong on one of this and the first scene.
    NavGrid puddle = FromPicture({ ".......", "..2....", "......." });
    const NavGrid::Path pathP = puddle.FindPath(Cell{ 0, 1 }, Cell{ 6, 1 });
    uint64_t line = 0;
    CHECK(puddle.LineOfSight(Cell{ 0, 1 }, Cell{ 6, 1 }, &line));
    CHECK_MSG(pathP.cost == 68u && line == 70u, "68 round, 70 across");
    CHECK_MSG(puddle.Smooth(pathP.cells) == (std::vector<Cell>{ { 0, 1 }, { 2, 0 }, { 6, 1 } }),
              "so the line across is refused and one corner is kept");

    // Equal price is accepted: scene A's line costs what its staircase does (100 and 100).
    NavGrid openMap = open(9, 6);
    uint64_t diagonal = 0;
    CHECK(openMap.LineOfSight(Cell{ 0, 0 }, Cell{ 8, 5 }, &diagonal));
    CHECK_MSG(diagonal == openMap.FindPath(Cell{ 0, 0 }, Cell{ 8, 5 }).cost, "equal price ...");
    CHECK_MSG(openMap.Smooth(openMap.FindPath(Cell{ 0, 0 }, Cell{ 8, 5 }).cells).size() == 2, "... is taken");
}

static void testAShortcutIsPricedByTheDigitalLineSoItsSegmentCanClipADearerCellAndThatIsTheDocumentedLimit() {
    // A CHARACTERISATION, NOT A FIX: it holds what the header and ARCHITECTURE.md section 12 say Smooth does, so that the words cannot
    // drift from the behaviour again (they once said "never crosses dearer ground"). It could not fail first: the code already does this.
    // Three by two, one cell of 99 at (1, 0). The path round it is (0,0) (1,1) (2,1) at 24 (a diagonal off a cell of 1, then one
    // straight step). Smooth takes the one hop (0,0) (2,1): in sight, and priced by the digital line (the cell in each column nearest
    // the line, half up) as (0,0) -> (1,1) -> (2,1), which is the path's own 24; but the SEGMENT between the two middles runs through the
    // cell of 99 for a quarter of its length. A smoother that also refused a hop whose segment touches a cell dearer than anything it
    // replaces would keep the corner here; measured, that rule moves both pinned path hashes of test_determinism (the integer one
    // 0xb5d74b8daa6d3242 to 0x910beb56df4466eb), so it is the card's owner decision and not this pass's. If this case fails because the
    // result is three cells, somebody changed the rule: read the card (S24, As built) before touching a pin.
    NavGrid grid = open(3, 2);
    grid.SetCost(1, 0, 99);
    const NavGrid::Path path = grid.FindPath(Cell{ 0, 0 }, Cell{ 2, 1 });
    CHECK_MSG(path.found && path.cost == 24u && path.cells == (std::vector<Cell>{ { 0, 0 }, { 1, 1 }, { 2, 1 } }),
              "the path round the cell of 99 costs 24: " + cellsText(path.cells));
    const std::vector<Cell> kept = grid.Smooth(path.cells);
    CHECK_MSG(kept == (std::vector<Cell>{ { 0, 0 }, { 2, 1 } }), "smoothing takes the one hop: " + cellsText(kept));
    uint64_t price = 0;
    CHECK_MSG(grid.LineOfSight(Cell{ 0, 0 }, Cell{ 2, 1 }, &price) && price == 24u && sightByGeometry(grid, Cell{ 0, 0 }, Cell{ 2, 1 }),
              "in sight, with no wall touched, and the digital line prices what the path cost");

    // The segment's own cells, by geometry (the doubled coordinates of segmentTouchesSquare): the share of its length inside each cell
    // it touches, by the slab method. The cell of 99 is touched, and a quarter of the segment is inside it.
    const auto share = [](const Cell& a, const Cell& b, const Cell& c) {
        const double px = 2.0 * a.x, py = 2.0 * a.y, dx = 2.0 * b.x - px, dy = 2.0 * b.y - py;
        double lo = 0.0, hi = 1.0;
        const double edges[2][2] = { { 2.0 * c.x - 1.0, 2.0 * c.x + 1.0 }, { 2.0 * c.y - 1.0, 2.0 * c.y + 1.0 } };
        const double origin[2] = { px, py }, direction[2] = { dx, dy };
        for (int axis = 0; axis < 2; ++axis) {
            if (direction[axis] == 0.0) {
                if (origin[axis] < edges[axis][0] || origin[axis] > edges[axis][1]) return 0.0;
                continue;
            }
            double t0 = (edges[axis][0] - origin[axis]) / direction[axis];
            double t1 = (edges[axis][1] - origin[axis]) / direction[axis];
            if (t0 > t1) std::swap(t0, t1);
            lo = std::max(lo, t0);
            hi = std::min(hi, t1);
        }
        return hi > lo ? hi - lo : 0.0;
    };
    double total = 0.0;
    size_t touched = 0;
    for (const Cell& cell : AllCells(grid)) {
        const double part = share(Cell{ 0, 0 }, Cell{ 2, 1 }, cell);
        total += part;
        if (part > 0.0) ++touched;
    }
    CHECK_MSG(total == 1.0 && touched == 4u, "the measure is sound: the shares of the cells the segment touches add up to the whole segment");
    CHECK_MSG(share(Cell{ 0, 0 }, Cell{ 2, 1 }, Cell{ 1, 0 }) == 0.25 && grid.CostAt(1, 0) == 99,
              "and a quarter of the segment is inside the cell of 99, which the path went round and the digital line never visits");
    CHECK_MSG(grid.CostAt(0, 0) == 1 && grid.CostAt(1, 1) == 1 && grid.CostAt(2, 1) == 1, "while every cell of the stretch it replaces costs 1");
}

static void testSmoothingWalksTheSpiralAndTheStaircaseOfWalls() {
    NavGrid spiral = FromPicture({ ".......", ".#####.", ".#...#.", ".#.#.#.", ".#.##..", ".#.....", ".####.." });
    const NavGrid::Path in = spiral.FindPath(Cell{ 0, 0 }, Cell{ 3, 2 });
    CHECK_MSG(in.found && in.cost == 184u && in.cells.size() == 19, "into the spiral: 184 over 19 cells");
    const std::vector<Cell> kept = spiral.Smooth(in.cells);
    CHECK_MSG(kept == (std::vector<Cell>{ { 0, 0 }, { 6, 0 }, { 6, 4 }, { 4, 5 }, { 2, 5 }, { 2, 2 }, { 3, 2 } }),
              "the corners of the spiral: " + cellsText(kept));

    NavGrid stairs = FromPicture({ ".#....", "..#...", "...#..", "....#.", ".....#" });
    const NavGrid::Path down = stairs.FindPath(Cell{ 0, 0 }, Cell{ 0, 4 });
    CHECK_MSG(stairs.Smooth(down.cells) == (std::vector<Cell>{ { 0, 0 }, { 0, 4 } }), "a straight run down a column is one hop");
    CHECK_MSG(!stairs.LineOfSight(Cell{ 0, 0 }, Cell{ 2, 2 }) && !stairs.LineOfSight(Cell{ 1, 0 }, Cell{ 3, 2 }),
              "and a line along a diagonal of walls is refused");
}

static void testSmoothingOnSeededPathsKeepsItsPromises() {
    // 1,171 paths over six seeded grids (the same selection and counts as the Python reference). Each smoothed
    // result: a subsequence with the ends; every hop in sight; the whole priced no more than the path's own cost
    // (and EQUAL to the path's cost where nothing was dropped); each hop no dearer than the cells it replaces,
    // priced as the path walked them; smoothing it again changes nothing.
    struct Spec { uint64_t seed; uint32_t w, h, wall, mud, mudMax; };
    const Spec specs[] = { { 1, 7, 6, 20, 15, 5 }, { 2, 8, 8, 25, 20, 9 }, { 3, 9, 7, 30, 10, 4 },
                           { 4, 10, 9, 15, 30, 9 }, { 5, 11, 11, 35, 15, 6 }, { 6, 12, 8, 20, 25, 9 } };

    size_t paths = 0, shortened = 0, hops = 0, broken = 0;
    std::string first;
    const auto fail = [&](const std::string& what) { if (broken++ == 0) first = what; };

    for (const Spec& spec : specs) {
        const NavGrid grid = navfix::RandomGrid(spec.w, spec.h, spec.seed, spec.wall, spec.mud, spec.mudMax);
        std::vector<Cell> openCells;
        for (const Cell& cell : AllCells(grid)) if (!grid.Blocked(cell.x, cell.y)) openCells.push_back(cell);
        navfix::SplitMix64 pick(spec.seed * 13);
        for (int i = 0; i < 200; ++i) {
            const Cell from = openCells[pick.below(static_cast<uint32_t>(openCells.size()))];
            const Cell to = openCells[pick.below(static_cast<uint32_t>(openCells.size()))];
            const NavGrid::Path path = grid.FindPath(from, to);
            if (!path.found) continue;
            ++paths;

            const std::string where = "seed " + std::to_string(spec.seed) + " " + cellText(from) + " to " + cellText(to) + ": ";
            const std::vector<Cell> kept = grid.Smooth(path.cells);
            if (!isSubsequenceKeepingTheEnds(path.cells, kept)) { fail(where + "not a subsequence keeping the ends"); continue; }
            if (kept.size() < path.cells.size()) ++shortened;
            hops += kept.size() - 1;

            if (pathPrice(grid, kept) > path.cost) fail(where + "dearer than the path");
            if (kept.size() == path.cells.size() && kept != path.cells) fail(where + "changed with nothing dropped");
            if (grid.Smooth(kept) != kept) fail(where + "smoothing twice is not smoothing once");

            // Hop by hop: the line's price against the walk the path made between the same two cells.
            size_t at = 0;
            for (size_t k = 0; k + 1 < kept.size(); ++k) {
                size_t j = at;
                while (!(path.cells[j] == kept[k + 1])) ++j;
                const std::vector<Cell> between(path.cells.begin() + static_cast<std::ptrdiff_t>(at),
                                                path.cells.begin() + static_cast<std::ptrdiff_t>(j) + 1);
                uint64_t hop = 0;
                if (!grid.LineOfSight(kept[k], kept[k + 1], &hop)) fail(where + "a hop with no sight");
                if (hop > navfix::Walk(grid, between).cost) fail(where + "a hop dearer than the cells it skips");
                at = j;
            }
        }
    }
    CHECK_MSG(broken == 0, std::to_string(broken) + " broken promises, the first: " + first);
    CHECK_EQ(paths, size_t{ 1171 });
    CHECK_EQ(shortened, size_t{ 1018 });
    CHECK_EQ(hops, size_t{ 2982 });
}

static void testSmoothingLeavesWhatItCannotReadAsItCame() {
    NavGrid grid = FromPicture({ "..#", "...", "..." });
    const std::vector<Cell> none;
    const std::vector<Cell> one{ { 0, 0 } };
    const std::vector<Cell> two{ { 0, 0 }, { 2, 2 } };
    CHECK_MSG(grid.Smooth(none).empty(), "an empty list is empty");
    CHECK_MSG(grid.Smooth(one) == one && grid.Smooth(two) == two, "one cell and two cells have nothing to drop");

    const std::vector<Cell> onWall{ { 0, 0 }, { 1, 0 }, { 2, 0 }, { 2, 1 } };
    CHECK_MSG(grid.Smooth(onWall) == onWall, "a list through a wall is returned as it came");
    const std::vector<Cell> outside{ { 0, 0 }, { 1, 1 }, { 3, 3 }, { 2, 2 } };
    CHECK_MSG(grid.Smooth(outside) == outside, "and a list with a cell outside the grid");
    NavGrid unsized;
    CHECK_MSG(unsized.Smooth(onWall) == onWall, "and any list on a grid with no cells");

    // A list that skips cells (not a path, but open cells in sight of each other) is smoothed the same way.
    NavGrid open5 = open(5, 1);
    const std::vector<Cell> sparse{ { 0, 0 }, { 1, 0 }, { 3, 0 }, { 4, 0 } };
    CHECK_MSG(open5.Smooth(sparse) == (std::vector<Cell>{ { 0, 0 }, { 4, 0 } }), "a list with gaps is pulled taut too");

    // BUT THE GUARANTEE OF SIGHT IS FOR THE HOPS SMOOTH MAKES. A list with a GAP in it (two listed cells that are not neighbours, which
    // FindPath never returns) keeps a hop it finds no shorter way to exactly as given, wall in the way or not: the header says a path
    // as FindPath returns it, and this is what any other list gets.
    NavGrid walled = FromPicture({ "..#...", "......", "......" });
    CHECK_MSG(!walled.LineOfSight(Cell{ 0, 0 }, Cell{ 4, 0 }), "the wall at (2, 0) is between the first two cells");
    const std::vector<Cell> gap{ { 0, 0 }, { 4, 0 }, { 4, 1 } };
    CHECK_MSG(walled.Smooth(gap) == gap, "a gap hop with no sight is kept as given: " + cellsText(walled.Smooth(gap)));
    const std::vector<Cell> gapThenJump{ { 0, 0 }, { 4, 0 }, { 4, 1 }, { 5, 2 } };
    CHECK_MSG(walled.Smooth(gapThenJump) == (std::vector<Cell>{ { 0, 0 }, { 4, 0 }, { 5, 2 } }),
              "and the hops after it are still pulled taut: " + cellsText(walled.Smooth(gapThenJump)));
}

static void testCellCentersAreTheWorldPlacesToWalkTo() {
    NavBounds ground;
    ground.origin = glm::vec3(10.0f, 0.0f, 20.0f);
    ground.cellSize = 2.0f;
    const std::vector<Cell> cells{ { 0, 0 }, { 3, 2 }, { 1, 5 } };
    const std::vector<glm::vec3> places = ground.CellCenters(cells);
    CHECK_EQ(places.size(), cells.size());
    if (places.size() != cells.size()) return;   // a short answer is a failure, not a crash on the next line
    CHECK_MSG(places[0] == glm::vec3(11.0f, 0.0f, 21.0f) && places[1] == glm::vec3(17.0f, 0.0f, 25.0f) &&
                  places[2] == glm::vec3(13.0f, 0.0f, 31.0f),
              "XZ: the middle of each cell, in the order given");
    for (size_t i = 0; i < cells.size(); ++i) CHECK_MSG(places[i] == ground.CellCenter(cells[i].x, cells[i].y), "each is CellCenter's");

    NavBounds sheet;
    sheet.plane = NavBounds::Plane::XY;
    const std::vector<glm::vec3> flat = sheet.CellCenters({ { 3, 2 }, { 0, 0 } });
    CHECK_MSG(flat.size() == 2 && flat[0] == glm::vec3(3.5f, -2.5f, 0.0f) && flat[1] == glm::vec3(0.5f, -0.5f, 0.0f),
              "XY: row zero at the top, counting down");
    CHECK_MSG(ground.CellCenters({}).empty(), "no cells, no places");

    // The whole pipeline: a path, smoothed, as places.
    NavGrid grid = open(9, 6);
    NavBounds bounds;
    const std::vector<glm::vec3> route = bounds.CellCenters(grid.Smooth(grid.FindPath(Cell{ 0, 0 }, Cell{ 8, 5 }).cells));
    CHECK_MSG(route.size() == 2 && route.front() == glm::vec3(0.5f, 0.0f, 0.5f) && route.back() == glm::vec3(8.5f, 0.0f, 5.5f),
              "FindPath, Smooth, CellCenters: two places");
}

// --- stamp options: layers, a height window, capsules and hulls --------------------------------------------------------------------------
//
// S24, step 4. The stamp used to ask one thing of the world: is it a box or a sphere that is not a trigger. A floor slab
// under a level blocks every cell of it; a bridge deck blocks the road beneath it; a layer of scenery for the eye blocks
// what it only decorates. Each of these is a filter the CALLER chooses, defaulted to none, and every scene below is a
// picture whose cells can be read against the colliders that made them (the pictures were worked out from the colliders
// by a few lines of arithmetic in nav_reference.py's neighbour, not copied from the code's answer).

namespace {

std::string wallPicture(const NavGrid& grid) { return PathPicture(grid, {}); }

std::string rowsPicture(std::initializer_list<const char*> rows) {
    std::string out = "\n";
    for (const char* row : rows) { out += row; out += '\n'; }
    return out;
}

size_t wallCount(const NavGrid& grid) {
    size_t count = 0;
    for (uint32_t y = 0; y < grid.Height(); ++y) {
        for (uint32_t x = 0; x < grid.Width(); ++x) count += grid.Blocked(x, y) ? 1 : 0;
    }
    return count;
}

NavStampOptions heightWindow(float low, float high) {
    NavStampOptions options;
    options.minHeight = low;
    options.maxHeight = high;
    return options;
}

NavStampOptions layersOf(uint32_t mask) {
    NavStampOptions options;
    options.layerMask = mask;
    return options;
}

// A twelve by twelve grid of one-metre cells with its corner at the origin, on the ground plane.
NavGrid stampGrid() { return open(12, 12); }

// The colliders of a level: a floor slab under all of it (its top at height 0), a crate standing on it, a bridge deck three
// metres up along one column, and a low beam at head height.
void buildFloorAndBridge(entt::registry& registry) {
    navfix::AddBox(registry, glm::vec3(6.0f, -0.5f, 6.0f), glm::vec3(12.0f, 1.0f, 12.0f));   // height [-1, 0]
    navfix::AddBox(registry, glm::vec3(2.0f, 0.5f, 2.0f), glm::vec3(2.0f, 1.0f, 2.0f));      // [0, 1]
    navfix::AddBox(registry, glm::vec3(8.0f, 3.0f, 6.0f), glm::vec3(2.0f, 0.5f, 12.0f));     // [2.75, 3.25]
    navfix::AddBox(registry, glm::vec3(4.0f, 1.5f, 9.0f), glm::vec3(2.0f, 1.0f, 2.0f));      // [1, 2]
    TransformSystem::UpdateWorldTransforms(registry);
}

const std::string kEverything = rowsPicture({ "############", "############", "############", "############", "############", "############",
                                              "############", "############", "############", "############", "############", "############" });
const std::string kNothing = rowsPicture({ "............", "............", "............", "............", "............", "............",
                                           "............", "............", "............", "............", "............", "............" });

} // namespace

static void testTheDefaultOptionsStampExactlyWhatTheThreeArgumentCallAlwaysDid() {
    entt::registry registry;
    navfix::BuildStampScene(registry);
    NavBounds bounds;

    NavGrid plain = stampGrid();
    const uint32_t blocked = NavSystem::StampColliders(registry, bounds, plain);
    CHECK_MSG(wallPicture(plain) == rowsPicture({ "............", "............", "..##...##...", "..##...##...", "............", "............",
                                                   "............", "..##...##...", "..##...##...", "............", "....####....", "............" }),
              "boxes (one turned, one stretched) and spheres (one scaled) are stamped; a trigger, a capsule and a hull are not:" +
                  wallPicture(plain));
    CHECK_EQ(blocked, 20u);
    CHECK_EQ(wallCount(plain), size_t{ 20 });

    NavGrid explicitDefault = stampGrid();
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, explicitDefault, NavStampOptions{}), blocked);
    CHECK_MSG(explicitDefault.Hash() == plain.Hash(), "the default options are the three-argument call");

    // THE HASH OF WHAT THE DEFAULT CALL LEAVES was read from the code as it stood BEFORE the options existed, by building this
    // scene against that tree (docs/planning/2026-12-21-s24-mutants/README.md, "the stamp's base value"): the options changed
    // nothing by default, to the bit.
    CHECK_EQ(plain.Hash(), uint64_t{ 1641865468111848095ull });

    const NavStampOptions defaults;
    CHECK_MSG(defaults.layerMask == 0xFFFFFFFFu && defaults.minHeight == -std::numeric_limits<float>::infinity() &&
                  defaults.maxHeight == std::numeric_limits<float>::infinity() && !defaults.capsules && defaults.hulls == nullptr,
              "the defaults are no filter, no window, no capsules, no hulls");
}

static void testALayerMaskStampsOnlyTheCollidersOnTheLayersItNames() {
    // Six colliders, two to a layer except that one layer is zero: boxes on layers 1, 2 and 4 along the first row, a box on
    // layer 0 and spheres on layers 2 and 0 along the second.
    entt::registry registry;
    navfix::AddBox(registry, glm::vec3(2.0f, 0.5f, 2.0f), glm::vec3(2.0f, 1.0f, 2.0f), 1u);
    navfix::AddBox(registry, glm::vec3(6.0f, 0.5f, 2.0f), glm::vec3(2.0f, 1.0f, 2.0f), 2u);
    navfix::AddBox(registry, glm::vec3(10.0f, 0.5f, 2.0f), glm::vec3(2.0f, 1.0f, 2.0f), 4u);
    navfix::AddBox(registry, glm::vec3(2.0f, 0.5f, 6.0f), glm::vec3(2.0f, 1.0f, 2.0f), 0u);
    navfix::AddSphere(registry, glm::vec3(6.0f, 0.5f, 6.0f), 0.9f, 2u);
    navfix::AddSphere(registry, glm::vec3(10.0f, 0.5f, 6.0f), 0.9f, 0u);
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };

    const std::string all = rowsPicture({ "............", ".##..##..##.", ".##..##..##.", "............", "............", ".##..##..##.",
                                          ".##..##..##.", "............", "............", "............", "............", "............" });
    CHECK_MSG(stamped(NavStampOptions{}) == all, "the default stamps all six, the layer-zero ones included:" + stamped(NavStampOptions{}));
    CHECK_MSG(stamped(layersOf(0xFFFFFFFFu)) == all, "and so does an all-ones mask given out loud");
    CHECK_MSG(stamped(layersOf(1u)) == rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............",
                                                     "............", "............", "............", "............", "............", "............" }),
              "layer 1: the one box on it");
    CHECK_MSG(stamped(layersOf(2u)) == rowsPicture({ "............", ".....##.....", ".....##.....", "............", "............", ".....##.....",
                                                     ".....##.....", "............", "............", "............", "............", "............" }),
              "layer 2: a box and a sphere, the two colliders on it");
    CHECK_MSG(stamped(layersOf(6u)) == rowsPicture({ "............", ".....##..##.", ".....##..##.", "............", "............", ".....##.....",
                                                     ".....##.....", "............", "............", "............", "............", "............" }),
              "layers 2 and 4: the bits are read as bits");
    CHECK_MSG(stamped(layersOf(0u)) == kNothing, "an empty mask stamps nothing");
    CHECK_MSG(stamped(layersOf(0xFFFFFFFEu)) == stamped(layersOf(6u)),
              "any mask short of all ones is read as bits, so layer zero (no bit) is excluded by it and by every other");
}

static void testAHeightWindowLetsAFloorAndABridgeShareCellsWithTheRoadBetween() {
    entt::registry registry;
    buildFloorAndBridge(registry);
    NavBounds bounds;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };

    CHECK_MSG(stamped(NavStampOptions{}) == kEverything, "without a window the floor slab walls every cell of the level");

    // A walker's span, feet at 0 and head at 2: the floor it stands ON (its top is exactly 0) is not in the way, nor is the
    // bridge it walks UNDER (its underside is 2.75); the crate and the head-high beam are.
    CHECK_MSG(stamped(heightWindow(0.0f, 2.0f)) ==
                  rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............", "............",
                                "............", "...##.......", "...##.......", "............", "............" }),
              "the crate and the beam, and neither the floor nor the bridge:" + stamped(heightWindow(0.0f, 2.0f)));

    // The same level, walked ON the bridge: a window around the deck.
    CHECK_MSG(stamped(heightWindow(2.5f, 4.5f)) ==
                  rowsPicture({ ".......##...", ".......##...", ".......##...", ".......##...", ".......##...", ".......##...", ".......##...",
                                ".......##...", ".......##...", ".......##...", ".......##...", ".......##..." }),
              "on the bridge, only the deck is solid");

    // Everything but the floor, as a window above it: a taller unit than the first sees the bridge too.
    CHECK_MSG(stamped(heightWindow(0.0f, 2.8f)) ==
                  rowsPicture({ ".......##...", ".##....##...", ".##....##...", ".......##...", ".......##...", ".......##...", ".......##...",
                                ".......##...", "...##..##...", "...##..##...", ".......##...", ".......##..." }),
              "a window that reaches 2.8 meets the deck's underside at 2.75");
}

static void testTheWindowIsOpenAtBothEndsAndNanOrInfinityIsNoWindow() {
    entt::registry registry;
    buildFloorAndBridge(registry);
    NavBounds bounds;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };

    // TOUCHING IS NOT OVERLAPPING. The beam spans [1, 2]: a window that ends exactly at 1 (the head stops where the beam
    // starts) misses it, one that ends a hair above meets it; a window that starts exactly at the floor's top (0) misses
    // the floor, one that starts a hair below meets it. Each is a flipped comparison away from the wrong answer.
    const std::string crateOnly = rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............",
                                                "............", "............", "............", "............", "............", "............" });
    CHECK_MSG(stamped(heightWindow(0.0f, 1.0f)) == crateOnly, "a window that ends where the beam begins misses it:" + stamped(heightWindow(0.0f, 1.0f)));
    CHECK_MSG(stamped(heightWindow(0.0f, 1.0001f)) ==
                  rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............", "............",
                                "............", "...##.......", "...##.......", "............", "............" }),
              "a hair higher meets it");
    CHECK_MSG(stamped(heightWindow(0.0f, 2.0f)) != kEverything, "a window that starts where the floor ends misses the floor");
    CHECK_MSG(stamped(heightWindow(-0.001f, 2.0f)) == kEverything, "a hair lower meets it, and the floor walls everything");

    // A window that ends exactly where the crate's top is (1) still contains the crate, which spans [0, 1]: the crate is
    // below the window's top by its whole height.
    CHECK_MSG(stamped(heightWindow(0.5f, 1.0f)) == crateOnly, "a window inside a collider's span meets it");

    // NaN excludes nothing, infinity is the default.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(stamped(heightWindow(nan, nan)) == kEverything, "NaN is no window, not an empty one");
    constexpr float inf = std::numeric_limits<float>::infinity();
    CHECK_MSG(stamped(heightWindow(nan, 2.0f)) == kEverything && stamped(heightWindow(0.0f, nan)) == stamped(heightWindow(0.0f, inf)),
              "and half a NaN window is no bound on that side");
    CHECK_MSG(stamped(heightWindow(-inf, inf)) == kEverything, "minus to plus infinity is the default");
    CHECK_MSG(stamped(heightWindow(-inf, 2.0f)) == kEverything, "an open bottom reaches the floor");
    CHECK_MSG(stamped(heightWindow(0.0f, inf)) ==
                  rowsPicture({ ".......##...", ".##....##...", ".##....##...", ".......##...", ".......##...", ".......##...", ".......##...",
                                ".......##...", "...##..##...", "...##..##...", ".......##...", ".......##..." }),
              "an open top, standing on the floor: everything above it, the floor itself excluded");
}

static void testAColliderAtInfiniteHeightIsStampedByTheDefaultAsItAlwaysWasAndAFiniteWindowSortsIt() {
    // THE DEFAULT IS THE OLD CALL TO THE CELL, and the old call read no height at all: a collider was stamped wherever it stood on the
    // axis the grid does not lie in, one whose position has blown up to infinity (or to NaN) included. The window is two comparisons,
    // `top <= minHeight` and `bottom >= maxHeight`, and with the defaults, minus and plus infinity, a collider AT minus or plus
    // infinity satisfies one of them: `-inf <= -inf`. A bound that is infinite is no bound, so it is not compared. (An entity at
    // infinity is a bug somewhere else; the stamp has no opinion, and a defaulted parameter must not have one either.)
    constexpr float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    entt::registry registry;
    navfix::AddBox(registry, glm::vec3(2.0f, 0.5f, 2.0f), glm::vec3(2.0f, 1.0f, 2.0f));   // an ordinary crate, height [0, 1]: cells 1-2 by 1-2
    navfix::AddBox(registry, glm::vec3(6.0f, inf, 6.0f), glm::vec3(2.0f, 1.0f, 2.0f));    // infinitely high: cells 5-6 by 5-6
    navfix::AddBox(registry, glm::vec3(9.0f, -inf, 9.0f), glm::vec3(2.0f, 1.0f, 2.0f));   // infinitely low: cells 8-9 by 8-9
    navfix::AddBox(registry, glm::vec3(6.0f, nan, 10.0f), glm::vec3(2.0f, 1.0f, 2.0f));   // at no height at all: cells 5-6 by 9-10
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };
    const std::string all = rowsPicture({ "............", ".##.........", ".##.........", "............", "............", ".....##.....",
                                          ".....##.....", "............", "........##..", ".....##.##..", ".....##.....", "............" });
    CHECK_MSG(stamped(NavStampOptions{}) == all, "the default stamps all four, wherever they stand:" + stamped(NavStampOptions{}));
    CHECK_MSG(stamped(heightWindow(-inf, inf)) == all, "and so does the same window written out");

    // A window with both ends finite sorts them: what is infinitely above or below it is outside it, and NaN is in no window's way.
    CHECK_MSG(stamped(heightWindow(0.0f, 2.0f)) ==
                  rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............", "............",
                                "............", "............", ".....##.....", ".....##.....", "............" }),
              "[0, 2]: the crate, and the box with no height (NaN excludes nothing); not the two at infinity:" + stamped(heightWindow(0.0f, 2.0f)));
    // One end infinite is open on that side only.
    CHECK_MSG(stamped(heightWindow(-inf, 2.0f)) ==
                  rowsPicture({ "............", ".##.........", ".##.........", "............", "............", "............", "............",
                                "............", "........##..", ".....##.##..", ".....##.....", "............" }),
              "(minus infinity, 2]: nothing is below it, so the box at minus infinity is in; the one at plus infinity is above it");
    CHECK_MSG(stamped(heightWindow(0.0f, inf)) ==
                  rowsPicture({ "............", ".##.........", ".##.........", "............", "............", ".....##.....", ".....##.....",
                                "............", "............", ".....##.....", ".....##.....", "............" }),
              "[0, plus infinity): the box at plus infinity is in, the one at minus infinity is below it");

    // And on the flat plane, where the height is z.
    entt::registry flat;
    navfix::AddBox(flat, glm::vec3(3.0f, -3.0f, inf), glm::vec3(2.0f, 2.0f, 2.0f));
    TransformSystem::UpdateWorldTransforms(flat);
    NavBounds sheet;
    sheet.plane = NavBounds::Plane::XY;
    const std::string there = rowsPicture({ "............", "............", "..##........", "..##........", "............", "............", "............",
                                            "............", "............", "............", "............", "............" });
    NavGrid byDefault = stampGrid();
    NavSystem::StampColliders(flat, sheet, byDefault);
    CHECK_MSG(wallPicture(byDefault) == there, "XY: a box at infinite z is stamped by the default:" + wallPicture(byDefault));
    NavGrid windowed = stampGrid();
    NavSystem::StampColliders(flat, sheet, windowed, heightWindow(0.0f, 2.0f));
    CHECK_MSG(wallPicture(windowed) == kNothing, "and sorted out by a window that is finite");
}

static void testTheHeightWindowIsZOnTheXYPlaneAndNotY() {
    entt::registry registry;
    navfix::AddBox(registry, glm::vec3(6.0f, -6.0f, -1.5f), glm::vec3(12.0f, 12.0f, 1.0f));   // the backdrop, z [-2, -1]
    navfix::AddBox(registry, glm::vec3(3.0f, -3.0f, 1.0f), glm::vec3(2.0f, 2.0f, 2.0f));      // the wall, z [0, 2]
    navfix::AddBox(registry, glm::vec3(8.0f, -8.0f, 3.0f), glm::vec3(2.0f, 2.0f, 2.0f));      // the foreground, z [2, 4]
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    bounds.plane = NavBounds::Plane::XY;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };

    CHECK_MSG(stamped(NavStampOptions{}) == kEverything, "no window: the backdrop walls it all");
    CHECK_MSG(stamped(heightWindow(0.0f, 2.0f)) ==
                  rowsPicture({ "............", "............", "..##........", "..##........", "............", "............", "............",
                                "............", "............", "............", "............", "............" }),
              "z in [0, 2]: the wall. Its world y is -3, outside any window on [0, 2], so y was not read as height:" +
                  stamped(heightWindow(0.0f, 2.0f)));
    CHECK_MSG(stamped(heightWindow(0.0f, 2.5f)) ==
                  rowsPicture({ "............", "............", "..##........", "..##........", "............", "............", "............",
                                ".......##...", ".......##...", "............", "............", "............" }),
              "z in [0, 2.5]: the wall and the foreground");
    CHECK_MSG(stamped(heightWindow(2.0f, 4.5f)) ==
                  rowsPicture({ "............", "............", "............", "............", "............", "............", "............",
                                ".......##...", ".......##...", "............", "............", "............" }),
              "z in [2, 4.5]: only the foreground (the wall's top is at 2)");
}

static void testCapsulesStampOnlyWhenAskedAndAsTheBoxAroundThem() {
    entt::registry registry;
    navfix::AddCapsule(registry, glm::vec3(3.0f, 1.0f, 3.0f), 0.6f, 2.0f);                                       // upright, height [0, 2]
    navfix::AddCapsule(registry, glm::vec3(8.0f, 0.6f, 3.0f), 0.6f, 4.0f, 1u, glm::vec3(0.0f, 0.0f, 1.57079633f));   // lying along x
    navfix::AddCapsule(registry, glm::vec3(8.0f, 1.0f, 8.0f), 0.6f, 2.0f, 2u);                                   // on layer 2
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };
    NavStampOptions asked;
    asked.capsules = true;

    CHECK_MSG(stamped(NavStampOptions{}) == kNothing, "capsules are characters: not stamped by default");
    CHECK_MSG(stamped(asked) ==
                  rowsPicture({ "............", "............", "..##..####..", "..##..####..", "............", "............", "............",
                                ".......##...", ".......##...", "............", "............", "............" }),
              "asked for: the upright one is its radius square, the lying one is its length long (its rotation is in the box):" +
                  stamped(asked));

    NavStampOptions onLayer = asked;
    onLayer.layerMask = 2u;
    CHECK_MSG(stamped(onLayer) == rowsPicture({ "............", "............", "............", "............", "............", "............", "............",
                                                ".......##...", ".......##...", "............", "............", "............" }),
              "the layer mask filters capsules too");

    NavStampOptions tall = asked;
    tall.minHeight = 1.5f;
    tall.maxHeight = 4.0f;
    CHECK_MSG(stamped(tall) == rowsPicture({ "............", "............", "..##........", "..##........", "............", "............", "............",
                                             ".......##...", ".......##...", "............", "............", "............" }),
              "the height window filters them too: the lying one tops out at 1.2 and is below it");
    tall.minHeight = 2.0f;
    CHECK_MSG(stamped(tall) == kNothing, "and one whose top is exactly the window's bottom is not in it");

    // A capsule shorter than its two caps is a sphere of its radius (its height is not allowed to shrink the box).
    entt::registry stubby;
    navfix::AddCapsule(stubby, glm::vec3(5.0f, 0.5f, 5.0f), 1.0f, 0.5f);
    TransformSystem::UpdateWorldTransforms(stubby);
    NavGrid grid = stampGrid();
    NavSystem::StampColliders(stubby, bounds, grid, asked);
    CHECK_MSG(wallCount(grid) == 4u, "radius 1 at a cell corner: two cells either way, as a sphere of that radius");

    // The same capsule lying along x (its axis turned a quarter turn): the half-length is the RADIUS here too, so it covers the same four cells and not
    // the sliver its quarter-height would make.
    entt::registry lying;
    navfix::AddCapsule(lying, glm::vec3(5.0f, 0.5f, 5.0f), 1.0f, 0.5f, 1u, glm::vec3(0.0f, 0.0f, 1.57079633f));
    TransformSystem::UpdateWorldTransforms(lying);
    NavGrid lyingGrid = stampGrid();
    NavSystem::StampColliders(lying, bounds, lyingGrid, asked);
    CHECK_MSG(wallCount(lyingGrid) == 4u, "lying along x: the same four cells (the axis is never shorter than the radius)");

    // And upright, the height it occupies is its diameter and not its 0.5: its box tops out at 1.5, so a window that starts at 1.4 still meets it.
    NavStampOptions high = asked;
    high.minHeight = 1.4f;
    NavGrid highGrid = stampGrid();
    NavSystem::StampColliders(stubby, bounds, highGrid, high);
    CHECK_MSG(wallCount(highGrid) == 4u, "a capsule shorter than its caps reaches a radius above its middle, as a sphere does");
}

static void testHullsStampOnlyWithACacheAndAsTheBoxAroundTheirMeshBounds() {
    entt::registry registry;
    navfix::AddCubeHull(registry, glm::vec3(3.0f, 0.5f, 3.0f), glm::vec3(2.0f, 1.0f, 2.0f));          // x 2..4, z 2..4, y [0, 1]
    const entt::entity meshed = registry.create();                                                       // no source of its own
    registry.emplace<TransformComponent>(meshed).position = glm::vec3(8.0f, 0.5f, 3.0f);
    registry.get<TransformComponent>(meshed).scale = glm::vec3(2.0f, 1.0f, 2.0f);
    registry.emplace<MeshComponent>(meshed).primitiveType = "Cube";
    registry.emplace<ConvexHullColliderComponent>(meshed);
    navfix::AddCubeHull(registry, glm::vec3(8.0f, 0.5f, 8.0f), glm::vec3(2.0f, 1.0f, 2.0f), 2u);       // on layer 2
    const entt::entity broken = navfix::AddCubeHull(registry, glm::vec3(3.0f, 0.5f, 10.0f), glm::vec3(2.0f));
    registry.get<ConvexHullColliderComponent>(broken).sourcePrimitive.clear();
    registry.get<ConvexHullColliderComponent>(broken).sourcePath = "assets/no/such/model.obj";           // cannot be built
    const entt::entity bare = navfix::AddCubeHull(registry, glm::vec3(8.0f, 0.5f, 10.0f), glm::vec3(2.0f));
    registry.get<ConvexHullColliderComponent>(bare).sourcePrimitive.clear();                             // no source, no mesh
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    ConvexHullCache cache;
    const auto stamped = [&](const NavStampOptions& options) {
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };

    CHECK_MSG(stamped(NavStampOptions{}) == kNothing, "no cache handed over: no hull is stamped (the grid owns none)");

    NavStampOptions asked;
    asked.hulls = &cache;
    CHECK_MSG(stamped(asked) == rowsPicture({ "............", "............", "..##...##...", "..##...##...", "............", "............", "............",
                                              ".......##...", ".......##...", "............", "............", "............" }),
              "with the cache: a hull is the box round its bounds, named by its own source or by the entity's mesh; one that"
              " cannot be built, and one with nothing to be the hull of, stamp nothing:" + stamped(asked));

    const ConvexDecomposition* cube = cache.Get("Cube", "");
    CHECK_MSG(cube && cube->valid() && cube->boundsMin() == glm::vec3(-0.5f) && cube->boundsMax() == glm::vec3(0.5f),
              "the Cube hull is the unit cube about its origin, which is what the footprint above assumes");

    NavStampOptions onLayer = asked;
    onLayer.layerMask = 2u;
    CHECK_MSG(wallCount([&] { NavGrid grid = stampGrid(); NavSystem::StampColliders(registry, bounds, grid, onLayer); return grid; }()) == 4u,
              "the layer mask filters hulls: the one on layer 2");

    CHECK_MSG(stamped(heightWindow(1.0f, 3.0f)) == kNothing, "(and with no cache, no window changes that)");
    NavStampOptions windowed = asked;
    windowed.minHeight = 1.0f;
    windowed.maxHeight = 3.0f;
    CHECK_MSG(stamped(windowed) == kNothing, "a hull spanning [0, 1] is not in a window that starts at 1");
    windowed.minHeight = 0.9f;
    CHECK_MSG(stamped(windowed) == stamped(asked), "and is in one that starts a hair under");
}

static void testTriggersAndInactiveEntitiesAreSkippedWhateverTheShapeAndTheOptions() {
    entt::registry registry;
    const entt::entity capsule = navfix::AddCapsule(registry, glm::vec3(3.0f, 1.0f, 3.0f), 0.6f, 2.0f);
    registry.get<CapsuleColliderComponent>(capsule).isTrigger = true;
    const entt::entity hull = navfix::AddCubeHull(registry, glm::vec3(8.0f, 0.5f, 3.0f), glm::vec3(2.0f, 1.0f, 2.0f));
    registry.get<ConvexHullColliderComponent>(hull).isTrigger = true;
    const entt::entity hiddenCapsule = navfix::AddCapsule(registry, glm::vec3(3.0f, 1.0f, 8.0f), 0.6f, 2.0f);
    const entt::entity hiddenHull = navfix::AddCubeHull(registry, glm::vec3(8.0f, 0.5f, 8.0f), glm::vec3(2.0f, 1.0f, 2.0f));
    const entt::entity hiddenBox = navfix::AddBox(registry, glm::vec3(6.0f, 0.5f, 6.0f), glm::vec3(2.0f, 1.0f, 2.0f));
    const entt::entity sphereTrigger = navfix::AddSphere(registry, glm::vec3(5.0f, 0.5f, 5.0f), 1.0f);
    registry.get<SphereColliderComponent>(sphereTrigger).isTrigger = true;
    const entt::entity hiddenSphere = navfix::AddSphere(registry, glm::vec3(10.0f, 0.5f, 10.0f), 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    ConvexHullCache cache;
    NavStampOptions everything;
    everything.capsules = true;
    everything.hulls = &cache;
    NavBounds bounds;

    NavGrid triggersOnly = stampGrid();
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, triggersOnly, everything) > 0u, "the four that are not triggers stamp");

    // Switch off the four that are not triggers and one trigger of each is left: nothing stamps.
    CHECK(Activation::SetActive(registry, hiddenCapsule, false));
    CHECK(Activation::SetActive(registry, hiddenHull, false));
    CHECK(Activation::SetActive(registry, hiddenBox, false));
    CHECK(Activation::SetActive(registry, hiddenSphere, false));
    NavGrid none = stampGrid();
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, none, everything), 0u);
    CHECK_MSG(wallPicture(none) == kNothing, "a trigger is walked into and an inactive entity is not in the world: capsule, hull, box and sphere alike");
    CHECK(Activation::SetActive(registry, hiddenCapsule, true));
    NavGrid back = stampGrid();
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, back, everything) == 4u, "switched back on, the capsule blocks its four cells");
}


// --- routes in world positions, and drawing them -----------------------------------------------------------------------------------------
//
// S24, step 6. FindRoute is the pipeline a game would write itself (CellAt, FindPath, Smooth, CellCenters), and these cases hold
// that it is nothing more: every list is what the pieces say, and every expected value below was worked out by nav_reference.py
// (the independent Python search and smoother), not read off the C++.

namespace {

bool sameRoute(const NavRoute& a, const NavRoute& b) {
    return a.found == b.found && a.cost == b.cost && a.cells == b.cells && a.smoothed == b.smoothed && a.waypoints == b.waypoints &&
           a.expanded == b.expanded && a.generated == b.generated;
}

bool routeIsEmpty(const NavRoute& route) {
    return !route.found && route.cost == NavGrid::kUnreachable && route.cells.empty() && route.smoothed.empty() && route.waypoints.empty();
}

// 12 by 8: a wall down column 5 from the top to row 5, the way round it along rows 6 and 7.
NavGrid routeLevel() {
    return FromPicture({ ".....#......", ".....#......", ".....#......", ".....#......", ".....#......", ".....#......", "............", "............" });
}

NavBounds routeBounds() {
    NavBounds bounds;
    bounds.origin = glm::vec3(-3.5f, 0.25f, 12.25f);
    bounds.cellSize = 0.75f;
    return bounds;
}

} // namespace

static void testARouteInWorldPositionsIsThePathSmoothedAndPlaced() {
    const NavGrid grid = routeLevel();
    const NavBounds bounds = routeBounds();
    // Off the middle of its cell and at another height: the cell is what counts, and the height along the plane's normal is ignored.
    const glm::vec3 from = bounds.CellCenter(1, 1) + glm::vec3(0.2f, 9.0f, -0.1f);
    const glm::vec3 to = bounds.CellCenter(10, 1) + glm::vec3(-0.15f, -4.0f, 0.2f);

    const NavRoute route = NavSystem::FindRoute(grid, bounds, from, to);
    CHECK_MSG(route.found, "a route round the wall is found");
    CHECK_EQ(route.cost, 148u);
    CHECK_MSG(route.smoothed == (std::vector<Cell>{ { 1, 1 }, { 4, 6 }, { 6, 6 }, { 10, 1 } }), "pulled taut it is four places: " + cellsText(route.smoothed));
    CHECK_EQ(route.cells.size(), size_t{ 13 });
    CHECK_MSG(route.expanded == 37 && route.generated == 80, "and the search's own counts are the route's: " + std::to_string(route.expanded) + " expanded, " + std::to_string(route.generated) + " generated");

    // It is the pipeline and nothing more.
    const NavGrid::Path path = grid.FindPath(Cell{ 1, 1 }, Cell{ 10, 1 });
    CHECK_MSG(route.cells == path.cells && route.cost == path.cost && route.expanded == path.expanded && route.generated == path.generated, "the cells and counts are FindPath's");
    CHECK_MSG(route.smoothed == grid.Smooth(path.cells), "the smoothed cells are Smooth's");
    CHECK_MSG(route.waypoints == bounds.CellCenters(route.smoothed), "and the waypoints are the smoothed cells' middles");
    CHECK_EQ(route.waypoints.size(), size_t{ 4 });
    if (route.waypoints.size() == 4) {
        CHECK_MSG(route.waypoints.front() == bounds.CellCenter(1, 1) && route.waypoints.back() == bounds.CellCenter(10, 1),
                  "the first waypoint is the start cell's middle and the last the goal cell's, not the positions asked for");
        CHECK_MSG(route.waypoints.front() != from && route.waypoints.back() != to, "(the positions were not on the middles)");
    }

    // The way back is its own search, with the same price on ground that is all one cost, and the smoothed cells in the other order.
    const NavRoute back = NavSystem::FindRoute(grid, bounds, to, from);
    CHECK_MSG(back.found && back.cost == 148u && back.smoothed == (std::vector<Cell>{ { 10, 1 }, { 6, 6 }, { 4, 6 }, { 1, 1 } }),
              "the way back: " + cellsText(back.smoothed));

    // Scratch a caller holds changes nothing, however often it is used.
    NavGrid::PathBuffers buffers;
    CHECK_MSG(sameRoute(NavSystem::FindRoute(grid, bounds, from, to, &buffers), route), "with the caller's buffers: the same route");
    CHECK_MSG(sameRoute(NavSystem::FindRoute(grid, bounds, to, from, &buffers), back), "and the other way, on the same buffers");
    CHECK_MSG(sameRoute(NavSystem::FindRoute(grid, bounds, from, to, &buffers), route), "and the first again");

    // It reads the costs and leaves the grid and its field alone.
    NavGrid fielded = routeLevel();
    fielded.Build({ Cell{ 10, 1 } });
    const uint64_t hashBefore = fielded.Hash();
    CHECK_MSG(NavSystem::FindRoute(fielded, bounds, from, to).found && fielded.FieldIsCurrent() && fielded.Hash() == hashBefore, "a route leaves the field and the grid's hash as they were");

    // A start that is the goal's cell is a route of one place and no cost.
    const NavRoute here = NavSystem::FindRoute(grid, bounds, from, from);
    CHECK_MSG(here.found && here.cost == 0 && here.cells == (std::vector<Cell>{ { 1, 1 } }) && here.smoothed == here.cells && here.waypoints.size() == 1, "from a cell to itself: one place, no cost");
}

static void testARouteOnTheXYPlaneIsTheSameRouteLaidOutDownTheScreen() {
    const NavGrid grid = routeLevel();
    NavBounds sheet;
    sheet.plane = NavBounds::Plane::XY;
    sheet.origin = glm::vec3(2.0f, 5.0f, 0.0f);
    sheet.cellSize = 0.5f;
    // The third coordinate is the plane's normal, and is ignored as the height is on the ground.
    const glm::vec3 from = sheet.CellCenter(1, 1) + glm::vec3(0.1f, 0.05f, 7.0f);
    const glm::vec3 to = sheet.CellCenter(10, 1) + glm::vec3(-0.1f, -0.05f, -3.0f);
    const NavRoute route = NavSystem::FindRoute(grid, sheet, from, to);
    CHECK_MSG(route.found && route.cost == 148u && route.smoothed == (std::vector<Cell>{ { 1, 1 }, { 4, 6 }, { 6, 6 }, { 10, 1 } }), "the same cells as on the ground: " + cellsText(route.smoothed));
    CHECK_MSG(route.waypoints == sheet.CellCenters(route.smoothed), "placed on the sheet");
    if (route.waypoints.size() == 4) {
        CHECK_MSG(route.waypoints[1].y < route.waypoints[0].y, "row 4 to 6 is further DOWN the screen than row 1: y falls as the row rises");
        CHECK_MSG(route.waypoints[0].z == sheet.origin.z, "and every waypoint lies in the sheet's plane");
    }
}

static void testARouteIsNotFoundWhereThePathIsNotAndSaysNothingMore() {
    const NavGrid grid = routeLevel();
    const NavBounds bounds = routeBounds();
    const glm::vec3 inside = bounds.CellCenter(1, 1);
    const glm::vec3 beyond = bounds.CellCenter(12, 3);                 // one column past the right edge
    const glm::vec3 before = bounds.origin + glm::vec3(-0.01f, 0.0f, 0.1f);
    const glm::vec3 below = bounds.CellCenter(3, 8);                   // one row past the far edge
    for (const glm::vec3& outside : { beyond, before, below }) {
        const NavRoute there = NavSystem::FindRoute(grid, bounds, inside, outside);
        const NavRoute from = NavSystem::FindRoute(grid, bounds, outside, inside);
        CHECK_MSG(routeIsEmpty(there) && routeIsEmpty(from), "a position outside the grid, as the goal or as the start, is not found and holds nothing");
        CHECK_MSG(there.expanded == 0 && there.generated == 0 && from.expanded == 0 && from.generated == 0, "and no search began");
    }

    const NavRoute onAWall = NavSystem::FindRoute(grid, bounds, inside, bounds.CellCenter(5, 2));
    const NavRoute fromAWall = NavSystem::FindRoute(grid, bounds, bounds.CellCenter(5, 2), inside);
    CHECK_MSG(routeIsEmpty(onAWall) && routeIsEmpty(fromAWall), "a goal on a wall and a start on one are not found");

    // A goal shut in by walls: the search ran and found nothing, and says what it did.
    const NavGrid shut = FromPicture({ ".....", ".###.", ".#.#.", ".###.", "....." });
    const NavRoute sealed = NavSystem::FindRoute(shut, bounds, bounds.CellCenter(0, 0), bounds.CellCenter(2, 2));
    CHECK_MSG(routeIsEmpty(sealed), "a goal walled off from the start is not found");
    const NavGrid::Path sealedPath = shut.FindPath(Cell{ 0, 0 }, Cell{ 2, 2 });
    CHECK_MSG(sealed.expanded == sealedPath.expanded && sealed.generated == sealedPath.generated && sealed.expanded > 0, "and the counts are what the search did before it gave up: " + std::to_string(sealed.expanded));

    NavGrid unsized;
    CHECK_MSG(routeIsEmpty(NavSystem::FindRoute(unsized, bounds, inside, inside)), "an unsized grid holds no cell for either end");
}

static void testDrawPathDrawsLinesBetweenCellMiddlesAndARingOnTheEnd() {
    const NavBounds bounds = routeBounds();
    const std::vector<Cell> cells{ { 1, 1 }, { 4, 6 }, { 6, 6 }, { 10, 1 } };
    const glm::vec4 colour(0.2f, 0.9f, 0.4f, 1.0f);

    WorldShapes shapes;
    NavSystem::DrawPath(bounds, cells, shapes, colour);
    CHECK_MSG(shapes.LineCount() == 3 + 12, "three lines between four places and a ring of twelve segments: " + std::to_string(shapes.LineCount()));
    const auto& vertices = shapes.Vertices();
    CHECK_EQ(vertices.size(), size_t{ 30 });
    if (vertices.size() != 30) return;
    for (size_t i = 0; i < 3; ++i) {
        CHECK_MSG(vertices[i * 2].position == bounds.CellCenter(cells[i].x, cells[i].y) && vertices[i * 2 + 1].position == bounds.CellCenter(cells[i + 1].x, cells[i + 1].y),
                  "line " + std::to_string(i) + " runs from one cell's middle to the next's, in order");
    }
    const glm::vec3 end = bounds.CellCenter(10, 1);
    const float radius = bounds.cellSize / 3.0f;
    bool onTheRing = true, inThePlane = true, coloured = true;
    for (size_t i = 6; i < vertices.size(); ++i) {
        onTheRing = onTheRing && std::abs(glm::length(vertices[i].position - end) - radius) < 1e-5f;
        inThePlane = inThePlane && vertices[i].position.y == end.y;
        coloured = coloured && vertices[i].color == colour;
    }
    for (size_t i = 0; i < 6; ++i) coloured = coloured && vertices[i].color == colour;
    CHECK_MSG(onTheRing, "the ring is a third of a cell across and round the LAST cell's middle");
    CHECK_MSG(inThePlane, "it lies in the ground plane (the height of the cell's middle)");
    CHECK_MSG(coloured, "and everything is the colour asked for");

    WorldShapes asDefault;
    NavSystem::DrawPath(bounds, cells, asDefault);
    CHECK_MSG(asDefault.LineCount() == 15 && asDefault.Vertices()[0].color == glm::vec4(1.0f, 0.85f, 0.2f, 0.95f), "the default colour is the amber one");

    // The size of the thing drawn follows the list: nothing, the ring alone, a line and the ring.
    WorldShapes none, one, two;
    NavSystem::DrawPath(bounds, {}, none, colour);
    NavSystem::DrawPath(bounds, { Cell{ 3, 3 } }, one, colour);
    NavSystem::DrawPath(bounds, { Cell{ 3, 3 }, Cell{ 4, 3 } }, two, colour);
    CHECK_MSG(none.LineCount() == 0 && one.LineCount() == 12 && two.LineCount() == 13, "no cells draw nothing, one cell the ring, two a line and the ring: " +
              std::to_string(none.LineCount()) + ", " + std::to_string(one.LineCount()) + ", " + std::to_string(two.LineCount()));

    // The two lists of a route, drawn in two colours over each other.
    WorldShapes both;
    const NavRoute route = NavSystem::FindRoute(routeLevel(), bounds, bounds.CellCenter(1, 1), bounds.CellCenter(10, 1));
    NavSystem::DrawPath(bounds, route.cells, both, glm::vec4(1, 0, 0, 1));
    NavSystem::DrawPath(bounds, route.smoothed, both, glm::vec4(0, 1, 0, 1));
    CHECK_MSG(both.LineCount() == (route.cells.size() - 1 + 12) + (route.smoothed.size() - 1 + 12), "a route's cells and its smoothed cells draw as one list each: " + std::to_string(both.LineCount()));

    // On the sheet the ring lies in the sheet.
    NavBounds sheet;
    sheet.plane = NavBounds::Plane::XY;
    sheet.cellSize = 2.0f;
    WorldShapes flat;
    NavSystem::DrawPath(sheet, { Cell{ 1, 1 }, Cell{ 2, 4 } }, flat, colour);
    const glm::vec3 flatEnd = sheet.CellCenter(2, 4);
    bool flatRing = flat.Vertices().size() == 26;
    for (size_t i = 2; i < flat.Vertices().size() && flatRing; ++i) {
        flatRing = flat.Vertices()[i].position.z == flatEnd.z && std::abs(glm::length(flat.Vertices()[i].position - flatEnd) - sheet.cellSize / 3.0f) < 1e-5f;
    }
    CHECK_MSG(flatRing, "XY: a line, and a ring in the sheet's plane (z unchanged) round the last middle");
}

static void testACapsulesLocalCentreMovesItsFootprintAndItsHeightAndTheEntitysScaleMovesTheCentre() {
    // A capsule is the box around it, and the box is where the collider's CENTRE is, not where the entity is: a character whose
    // pivot is at its feet has a centre a metre up (the height window reads it), and a capsule offset along x is somewhere else on
    // the grid. The capsules above all had a centre of zero, which is a case a footprint that ignored the centre passes.
    entt::registry registry;
    const entt::entity offset = navfix::AddCapsule(registry, glm::vec3(8.0f, 1.0f, 8.0f), 0.6f, 2.0f);
    registry.get<CapsuleColliderComponent>(offset).center = glm::vec3(2.0f, 0.0f, 0.0f);   // world x 10: cells 9-10 (9.4 to 10.6), rows 7-8
    const entt::entity scaled = navfix::AddCapsule(registry, glm::vec3(4.0f, 1.0f, 4.0f), 0.4f, 2.0f);
    registry.get<TransformComponent>(scaled).scale = glm::vec3(2.0f, 1.0f, 2.0f);
    registry.get<CapsuleColliderComponent>(scaled).center = glm::vec3(1.5f, 0.0f, 0.0f);
    // the centre is carried by the scale (4 + 1.5 * 2 = 7), so is the radius (0.4 * 2 = 0.8): x 6.2 to 7.8, cells 6-7; z 3.2 to 4.8, rows 3-4
    const entt::entity raised = navfix::AddCapsule(registry, glm::vec3(2.0f, 0.0f, 10.0f), 0.5f, 2.0f);
    registry.get<CapsuleColliderComponent>(raised).center = glm::vec3(0.0f, 3.0f, 0.0f);   // height [2, 4]; cells 1-2, rows 9-10
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    const auto stamped = [&](NavStampOptions options) {
        options.capsules = true;
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, bounds, grid, options);
        return wallPicture(grid);
    };
    CHECK_MSG(stamped(NavStampOptions{}) ==
                  rowsPicture({ "............", "............", "............", "......##....", "......##....", "............", "............",
                                ".........##.", ".........##.", ".##.........", ".##.........", "............" }),
              "each at its centre: the offset one two cells right of its pivot, the scaled one where scale puts its centre and its radius:" +
                  stamped(NavStampOptions{}));
    CHECK_MSG(stamped(heightWindow(3.0f, 5.0f)) ==
                  rowsPicture({ "............", "............", "............", "............", "............", "............", "............",
                                "............", "............", ".##.........", ".##.........", "............" }),
              "and the height window is read at the centre's height: only the raised one reaches [3, 5]");
    CHECK_MSG(stamped(heightWindow(0.0f, 2.0f)) ==
                  rowsPicture({ "............", "............", "............", "......##....", "......##....", "............", "............",
                                ".........##.", ".........##.", "............", "............", "............" }),
              "and the raised one, whose underside is at 2, is out of [0, 2] and the other two are not");
}

static void testAHullIsTheBoxAroundItsLocalBoundsWhereverTheMeshSitsAboutItsOrigin() {
    // The hull of a mesh is rarely about its origin: a level piece modelled in a corner, a crate whose pivot is at its foot. The
    // footprint is the box round the bounds, carried through the entity's matrix, which puts the box's centre at the bounds'
    // CENTRE and its half-extent at HALF their span. The unit cube about the origin has a centre of zero and a half of one half,
    // so a footprint that dropped the centre or took the corner for the half passes every hull above.
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "supersonic_test_nav_corner_cube.obj";
    {
        std::ofstream out(path);
        out << "v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nv 0 0 2\nv 2 0 2\nv 2 2 2\nv 0 2 2\n"
               "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\n";
    }
    ConvexHullCache cache;
    const ConvexDecomposition* corner = cache.Get("", path.string());
    CHECK_MSG(corner && corner->valid() && corner->boundsMin() == glm::vec3(0.0f) && corner->boundsMax() == glm::vec3(2.0f),
              "the mesh is the cube from the origin to (2, 2, 2): its bounds are not about the origin");

    entt::registry registry;
    const entt::entity plain = navfix::AddCubeHull(registry, glm::vec3(4.0f, 0.0f, 4.0f), glm::vec3(1.0f));
    registry.get<ConvexHullColliderComponent>(plain).sourcePrimitive.clear();
    registry.get<ConvexHullColliderComponent>(plain).sourcePath = path.string();
    const entt::entity stretched = navfix::AddCubeHull(registry, glm::vec3(4.0f, 0.0f, 9.0f), glm::vec3(1.5f, 1.0f, 1.0f));
    registry.get<ConvexHullColliderComponent>(stretched).sourcePrimitive.clear();
    registry.get<ConvexHullColliderComponent>(stretched).sourcePath = path.string();
    TransformSystem::UpdateWorldTransforms(registry);
    NavBounds bounds;

    NavStampOptions asked;
    asked.hulls = &cache;
    NavGrid grid = stampGrid();
    NavSystem::StampColliders(registry, bounds, grid, asked);
    // the first: bounds x 4 to 6, z 4 to 6 (cells 4-5, rows 4-5); the second: the centre is carried by the scale (x 4 + 1 * 1.5 = 5.5)
    // and so is the span (3), x 4 to 7 (cells 4-6), z 9 to 11 (rows 9-10)
    CHECK_MSG(wallPicture(grid) == rowsPicture({ "............", "............", "............", "............", "....##......", "....##......",
                                                 "............", "............", "............", "....###.....", "....###.....", "............" }),
              "at the box round the bounds, which sits at the bounds' centre and not at the origin:" + wallPicture(grid));

    // And the height window reads the same box: the hull spans [0, 2] up, so a window from 1.9 meets it and one from 2 does not.
    asked.minHeight = 1.9f;
    NavGrid inWindow = stampGrid();
    NavSystem::StampColliders(registry, bounds, inWindow, asked);
    asked.minHeight = 2.0f;
    NavGrid above = stampGrid();
    NavSystem::StampColliders(registry, bounds, above, asked);
    CHECK_MSG(wallCount(inWindow) == 4u + 6u && wallCount(above) == 0u, "the window is read at the hull's own height");
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

// --- stamping a triangle mesh (the gap found at integration) ----------------------------------------------------
//
// A level whose walls are ONE MESH (MeshColliderComponent, HP11) left the grid open. A mesh is a SURFACE, so the rule differs from
// the box rule in two ways, both forced by it: a wall has no thickness (no cell CENTRE is ever inside its footprint), so a cell is
// blocked when the footprint CROSSES it (cells are [left, right) by [top, bottom), so a wall lying on a grid line blocks the column
// that line opens); and the ground a unit walks on is part of the same mesh, so a triangle that faces up and is no steeper than the
// limit never blocks. Everything else in the height window does, cut to the window.

namespace {

// One mesh from faces written as loops of points, counter-clockwise seen from the front (the OBJ convention), as an entity with a
// MeshColliderComponent at the origin of an otherwise empty registry. The file lives in the temp folder under a name of its own.
struct MeshLevel {
    std::vector<std::vector<glm::vec3>> faces;

    MeshLevel& quad(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d) {
        faces.push_back({ a, b, c, d });
        return *this;
    }
    // Ground over [0, width] by [0, depth] at height 0, facing up.
    MeshLevel& floor(float width, float depth) {
        return quad({ 0, 0, 0 }, { 0, 0, depth }, { width, 0, depth }, { width, 0, 0 });
    }
    // A vertical face from (ax, az) to (bx, bz), between the heights `low` and `high`.
    MeshLevel& wall(float ax, float az, float bx, float bz, float low = 0.0f, float high = 2.0f) {
        return quad({ ax, low, az }, { bx, low, bz }, { bx, high, bz }, { ax, high, az });
    }
    // Every file written, so that main() can remove them: a suite leaves nothing in the temp folder.
    static std::vector<std::filesystem::path>& written() {
        static std::vector<std::filesystem::path> paths;
        return paths;
    }
    std::filesystem::path write(const std::string& name) const {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / ("supersonic_test_nav_" + name + ".obj");
        written().push_back(path);
        std::ofstream out(path);
        for (const auto& face : faces) {
            for (const glm::vec3& point : face) out << "v " << point.x << ' ' << point.y << ' ' << point.z << '\n';
        }
        uint32_t next = 1;
        for (const auto& face : faces) {
            out << 'f';
            for (size_t i = 0; i < face.size(); ++i) out << ' ' << next++;
            out << '\n';
        }
        return path;
    }
};

entt::entity addMesh(entt::registry& registry, const MeshLevel& level, const std::string& name) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshColliderComponent>(entity).sourcePath = level.write(name).string();
    return entity;
}

std::string meshPicture(const MeshLevel& level, const std::string& name, const NavStampOptions& options = NavStampOptions{}) {
    entt::registry registry;
    addMesh(registry, level, name);
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid grid = stampGrid();
    NavSystem::StampColliders(registry, NavBounds{}, grid, options);
    return wallPicture(grid);
}

} // namespace

static void testAMeshesFloorIsWalkedOnAndItsFacesThatAreNotGroundBlock() {
    CHECK_MSG(meshPicture(MeshLevel{}.floor(12, 12), "floor") == kNothing, "a floor the grid stands on walls nothing");
    CHECK_MSG(meshPicture(MeshLevel{}.floor(12, 12), "floorw", heightWindow(0.0f, 2.0f)) == kNothing, "with a walker's window too");

    // The control: the same quad wound the other way faces DOWN, which is a ceiling and not ground, so it blocks every cell it
    // covers. The floor rule reads which way the triangle faces and not only that it is flat.
    const MeshLevel ceiling = MeshLevel{}.quad({ 0, 0, 0 }, { 12, 0, 0 }, { 12, 0, 12 }, { 0, 0, 12 });
    CHECK_MSG(meshPicture(ceiling, "ceiling") == kEverything, "a single-sided face looking down is not ground");

    // Double-sided, the same face is ground from above, whatever its winding.
    entt::registry registry;
    const entt::entity entity = addMesh(registry, ceiling, "doublesided");
    registry.get<MeshColliderComponent>(entity).doubleSided = true;
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid grid = stampGrid();
    CHECK_EQ(NavSystem::StampColliders(registry, NavBounds{}, grid), 0u);
}

// A rotation leaves a wall on a grid line a rounding off it (cos of a quarter turn is not zero in a float), which must not move it into the
// column beside or block both.
static void testARotatedMeshesWallOnAGridLineBlocksTheSameColumn() {
    constexpr float kQuarter = 1.5707963267948966f;
    const float centre = 6.0f;
    for (const float line : { 1.0f, 3.0f, 6.0f, 8.0f, 11.0f }) {
        for (const bool alongX : { false, true }) {
            const glm::vec2 a = alongX ? glm::vec2(2.0f, line) : glm::vec2(line, 2.0f);
            const glm::vec2 b = alongX ? glm::vec2(8.0f, line) : glm::vec2(line, 8.0f);
            const std::string plain = meshPicture(MeshLevel{}.wall(a.x, a.y, b.x, b.y), "plainline");
            CHECK(plain != kNothing);
            for (int turns = 1; turns <= 3; ++turns) {
                // Written so that turning it `turns` quarters about its centre puts it back: the inverse turn, with exact quarter values.
                const auto local = [turns, centre](glm::vec2 point) {
                    glm::vec2 at = point - glm::vec2(centre);
                    for (int i = 0; i < turns; ++i) at = { -at.y, at.x };
                    return at;
                };
                const glm::vec2 la = local(a);
                const glm::vec2 lb = local(b);
                entt::registry registry;
                const entt::entity entity = addMesh(registry, MeshLevel{}.wall(la.x, la.y, lb.x, lb.y), "turnedline");
                TransformComponent& transform = registry.get<TransformComponent>(entity);
                transform.position = { centre, 0.0f, centre };
                transform.rotation.y = kQuarter * static_cast<float>(turns);
                TransformSystem::UpdateWorldTransforms(registry);
                NavGrid grid = stampGrid();
                NavSystem::StampColliders(registry, NavBounds{}, grid);
                CHECK_MSG(wallPicture(grid) == plain, "line " + std::to_string(line) + (alongX ? " along x" : " along z") + " turned " +
                                                          std::to_string(turns) + " quarters:" + wallPicture(grid) + "not" + plain);
            }
        }
    }
}

static void testAMeshesWallBlocksTheColumnItStandsInAndOneColumnOnly() {
    // A wall along x = 5.5 from z = 2 to z = 8 over a floor: cells 2 to 7 of column 5 (a cell is [z, z+1), and the wall ends at
    // z = 8, which opens cell 8 and does not enter it).
    const std::string column5 = rowsPicture({ "............", "............", ".....#......", ".....#......", ".....#......", ".....#......",
                                              ".....#......", ".....#......", "............", "............", "............", "............" });
    const std::string got = meshPicture(MeshLevel{}.floor(12, 12).wall(5.5f, 2.0f, 5.5f, 8.0f), "wall");
    CHECK_MSG(got == column5, "a wall of no thickness blocks the column it stands in:" + got);

    // On the grid line x = 6 it is the column that line opens, and only that one, whichever way the wall faces.
    const std::string column6 = rowsPicture({ "............", "............", "......#.....", "......#.....", "......#.....", "......#.....",
                                              "......#.....", "......#.....", "............", "............", "............", "............" });
    const std::string onLine = meshPicture(MeshLevel{}.wall(6.0f, 2.0f, 6.0f, 8.0f), "online");
    CHECK_MSG(onLine == column6, "a wall on a grid line:" + onLine);
    const std::string reversed = meshPicture(MeshLevel{}.wall(6.0f, 8.0f, 6.0f, 2.0f), "onlinereversed");
    CHECK_MSG(reversed == column6, "and facing the other way:" + reversed);

    // A wall along x: the row, and the columns it spans.
    const std::string along = meshPicture(MeshLevel{}.wall(2.0f, 3.5f, 6.0f, 3.5f), "along");
    CHECK_MSG(along == rowsPicture({ "............", "............", "............", "..####......", "............", "............",
                                     "............", "............", "............", "............", "............", "............" }),
              "a wall along x:" + along);

    // The count is the number of cells newly blocked, and stamping again blocks nothing new.
    entt::registry registry;
    addMesh(registry, MeshLevel{}.wall(5.5f, 2.0f, 5.5f, 8.0f), "count");
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid grid = stampGrid();
    CHECK_EQ(NavSystem::StampColliders(registry, NavBounds{}, grid), 6u);
    CHECK_EQ(NavSystem::StampColliders(registry, NavBounds{}, grid), 0u);
}

static void testAMeshWallAcrossTheWholeGridCannotBeSteppedThroughDiagonally() {
    // A diagonal wall from one corner of the grid to the other: the cells on it are blocked, the cells beside it that it only
    // touches at a corner are not, and with no corner cutting that is enough that nothing gets across.
    entt::registry registry;
    addMesh(registry, MeshLevel{}.floor(12, 12).wall(0.0f, 0.0f, 12.0f, 12.0f), "diagonal");
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid grid = stampGrid();
    NavSystem::StampColliders(registry, NavBounds{}, grid);
    CHECK_EQ(wallCount(grid), size_t{ 12 });
    for (uint32_t i = 0; i < 12; ++i) CHECK_MSG(grid.Blocked(i, i), "cell (" + std::to_string(i) + ", " + std::to_string(i) + ")");
    CHECK_MSG(!grid.FindPath({ 0, 11 }, { 11, 0 }).found, "no path crosses the wall");

    // The control: the floor alone leaves the same two cells connected.
    entt::registry open2;
    addMesh(open2, MeshLevel{}.floor(12, 12), "diagonalcontrol");
    TransformSystem::UpdateWorldTransforms(open2);
    NavGrid openGrid = stampGrid();
    NavSystem::StampColliders(open2, NavBounds{}, openGrid);
    CHECK(openGrid.FindPath({ 0, 11 }, { 11, 0 }).found);

    // And a wall a little off the diagonal cannot be crossed either, whatever cells it happens to pass through.
    entt::registry skew;
    addMesh(skew, MeshLevel{}.wall(0.25f, 0.0f, 11.75f, 12.0f), "skew");
    TransformSystem::UpdateWorldTransforms(skew);
    NavGrid skewGrid = stampGrid();
    NavSystem::StampColliders(skew, NavBounds{}, skewGrid);
    CHECK_MSG(!skewGrid.FindPath({ 0, 11 }, { 11, 0 }).found, "no path crosses a skew wall:" + wallPicture(skewGrid));
}

static void testAMeshRampBlocksOnlyWhenItIsSteeperThanTheLimit() {
    // A ramp two metres wide in z from 2 to 6, rising from x = 2 by `rise` over two metres.
    const auto ramp = [](float rise) {
        return MeshLevel{}.floor(12, 12).quad({ 2, 0, 2 }, { 2, 0, 6 }, { 4, rise, 6 }, { 4, rise, 2 });
    };
    const std::string footprint = rowsPicture({ "............", "............", "..##........", "..##........", "..##........", "..##........",
                                                "............", "............", "............", "............", "............", "............" });
    CHECK_MSG(meshPicture(ramp(1.1547f), "ramp30") == kNothing, "30 degrees is walked up");
    CHECK_MSG(meshPicture(ramp(3.4641f), "ramp60") == footprint, "60 degrees is a wall:" + meshPicture(ramp(3.4641f), "ramp60b"));

    // The default is the character controller's 46 degrees (1036 thousandths), so an exact 45 degree tile is ground; the limit is
    // the rise over the run in thousandths, exactly at it walkable, one thousandth under it not.
    CHECK_EQ(NavStampOptions{}.meshSlopeLimitThousandths, 1036u);
    CHECK_MSG(meshPicture(ramp(2.0f), "ramp45") == kNothing, "45 degrees by default");
    NavStampOptions at;
    at.meshSlopeLimitThousandths = 1000;
    CHECK_MSG(meshPicture(ramp(2.0f), "ramp45at", at) == kNothing, "exactly at the limit");
    NavStampOptions under;
    under.meshSlopeLimitThousandths = 999;
    CHECK_MSG(meshPicture(ramp(2.0f), "ramp45under", under) == footprint, "a thousandth under it:" + meshPicture(ramp(2.0f), "ramp45under2", under));

    // A vertical face is steep under any limit, the largest included.
    NavStampOptions any;
    any.meshSlopeLimitThousandths = 0xFFFFFFFFu;
    CHECK_MSG(meshPicture(MeshLevel{}.wall(6.0f, 2.0f, 6.0f, 3.0f), "vertical", any) !=
                  kNothing, "a wall is a wall under the largest limit");
}

static void testAMeshHasTheHeightBandOfTheOtherShapesAndItsFacesAreCutToIt() {
    const NavStampOptions window = heightWindow(0.0f, 2.0f);
    const MeshLevel above = MeshLevel{}.wall(5.5f, 2.0f, 5.5f, 4.0f, 3.0f, 5.0f);
    CHECK_MSG(meshPicture(above, "above", window) == kNothing, "a wall over the walker's head is not in the way");
    CHECK_MSG(meshPicture(above, "abovefree") != kNothing, "with no window it is");
    const MeshLevel below = MeshLevel{}.wall(5.5f, 2.0f, 5.5f, 4.0f, -1.0f, 0.0f);
    CHECK_MSG(meshPicture(below, "below", window) == kNothing, "a face that ends at the walker's feet is not in the way");
    CHECK_MSG(meshPicture(below, "belowfree") != kNothing, "with no window it is");

    // A steep slope from height 0 at x = 2 to 10 at x = 4 (five up for one along), and a window from 0 to 1: only the part under
    // one metre is in the way, x from 2 to 2.2, so one column and not two.
    const MeshLevel slope = MeshLevel{}.quad({ 2, 0, 2 }, { 2, 0, 4 }, { 4, 10, 4 }, { 4, 10, 2 });
    CHECK_MSG(meshPicture(slope, "clipped", heightWindow(0.0f, 1.0f)) ==
                  rowsPicture({ "............", "............", "..#.........", "..#.........", "............", "............",
                                "............", "............", "............", "............", "............", "............" }),
              "cut to the window:" + meshPicture(slope, "clipped2", heightWindow(0.0f, 1.0f)));
    CHECK_MSG(meshPicture(slope, "uncut") == rowsPicture({ "............", "............", "..##........", "..##........", "............", "............",
                                                           "............", "............", "............", "............", "............", "............" }),
              "and without one the whole footprint:" + meshPicture(slope, "uncut2"));
}

static void testAClosedCrateMeshBlocksItsSidesAndWithoutAWindowItsBaseToo() {
    // The entity's own mesh (a unit cube) scaled to 3 x 2 x 3 and stood on the floor: x and z from 4.5 to 7.5, height 0 to 2. Its
    // vertical faces cross columns 4 and 7 and rows 4 and 7; the top is ground (it faces up) and the base faces down.
    const auto crate = [](const NavStampOptions& options) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        auto& transform = registry.emplace<TransformComponent>(entity);
        transform.position = glm::vec3(6.0f, 1.0f, 6.0f);
        transform.scale = glm::vec3(3.0f, 2.0f, 3.0f);
        registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
        registry.emplace<MeshColliderComponent>(entity);
        TransformSystem::UpdateWorldTransforms(registry);
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, NavBounds{}, grid, options);
        return wallPicture(grid);
    };
    const std::string ring = rowsPicture({ "............", "............", "............", "............", "....####....", "....#..#....",
                                           "....#..#....", "....####....", "............", "............", "............", "............" });
    CHECK_MSG(crate(heightWindow(0.0f, 2.0f)) == ring,
              "the sides, and the cells inside the ring stay open though no path reaches them:" + crate(heightWindow(0.0f, 2.0f)));
    const std::string solid = rowsPicture({ "............", "............", "............", "............", "....####....", "....####....",
                                            "....####....", "....####....", "............", "............", "............", "............" });
    CHECK_MSG(crate(NavStampOptions{}) == solid, "with no window the base, which faces down, blocks the middle too:" + crate(NavStampOptions{}));
}

static void testAMeshColliderKeepsTheRulesOfTheOtherShapesAndTheOnePhysicsHasOfIt() {
    const MeshLevel wall = MeshLevel{}.wall(5.5f, 2.0f, 5.5f, 8.0f);
    const auto stampedWith = [&](const auto& change, const NavStampOptions& options = NavStampOptions{}) {
        entt::registry registry;
        const entt::entity entity = addMesh(registry, wall, "rules");
        change(registry, entity);
        TransformSystem::UpdateWorldTransforms(registry);
        NavGrid grid = stampGrid();
        NavSystem::StampColliders(registry, NavBounds{}, grid, options);
        return wallCount(grid);
    };
    const auto none = [](entt::registry&, entt::entity) {};
    CHECK_EQ(stampedWith(none), size_t{ 6 });
    CHECK_MSG(stampedWith([](entt::registry& r, entt::entity e) { r.get<MeshColliderComponent>(e).isTrigger = true; }) == 0u, "a trigger");
    CHECK_MSG(stampedWith([](entt::registry& r, entt::entity e) { Activation::SetActive(r, e, false); }) == 0u, "switched off");
    CHECK_MSG(stampedWith([](entt::registry& r, entt::entity e) { r.get<MeshColliderComponent>(e).layer = 2u; }, layersOf(1u)) == 0u,
              "on a layer the mask leaves out");
    CHECK_EQ(stampedWith([](entt::registry& r, entt::entity e) { r.get<MeshColliderComponent>(e).layer = 2u; }, layersOf(2u)), size_t{ 6 });
    // The solver collides an entity with another collider as that and not as a mesh, so the stamp does too: the box (one metre in
    // the middle of cell (10, 10)) is what is blocked.
    CHECK_EQ(stampedWith([](entt::registry& r, entt::entity e) {
                 r.get<TransformComponent>(e).position = glm::vec3(0.0f);
                 auto& box = r.emplace<BoxColliderComponent>(e);
                 box.center = glm::vec3(10.5f, 0.5f, 10.5f);
                 box.size = glm::vec3(1.0f);
             }),
             size_t{ 1 });
    // A mesh that cannot be built (no file) stamps nothing and is not an error.
    CHECK_EQ(stampedWith([](entt::registry& r, entt::entity e) {
                 r.get<MeshColliderComponent>(e).sourcePath = "tests/fixtures/there_is_no_such_mesh.obj";
             }),
             size_t{ 0 });
    // A mirrored entity keeps its faces' fronts: the floor stays ground.
    entt::registry mirrored;
    const entt::entity floor = addMesh(mirrored, MeshLevel{}.floor(12, 12), "mirrored");
    mirrored.get<TransformComponent>(floor).scale = glm::vec3(-1.0f, 1.0f, 1.0f);
    mirrored.get<TransformComponent>(floor).position = glm::vec3(12.0f, 0.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(mirrored);
    NavGrid grid = stampGrid();
    CHECK_EQ(NavSystem::StampColliders(mirrored, NavBounds{}, grid), 0u);
}

static void testAMeshOnTheXYPlaneHasZForUp() {
    // A level drawn in the screen plane: its floor lies in XY facing +z, its walls stand up in z. Rows count down the screen.
    NavBounds sheet;
    sheet.plane = NavBounds::Plane::XY;
    entt::registry registry;
    addMesh(registry,
            MeshLevel{}
                .quad({ 0, 0, 0 }, { 0, -12, 0 }, { 12, -12, 0 }, { 12, 0, 0 })
                .quad({ 5.5f, -2, 0 }, { 5.5f, -8, 0 }, { 5.5f, -8, 2 }, { 5.5f, -2, 2 }),
            "sheet");
    TransformSystem::UpdateWorldTransforms(registry);
    NavGrid grid = stampGrid();
    NavSystem::StampColliders(registry, sheet, grid);
    const std::string got = wallPicture(grid);
    CHECK_MSG(got == rowsPicture({ "............", "............", ".....#......", ".....#......", ".....#......", ".....#......",
                                   ".....#......", ".....#......", "............", "............", "............", "............" }),
              "the floor is ground in z, the wall blocks its column:" + got);
}

int main() {
    testTheHashSeesAWallMoveAndACostChange();
    testTheHashSeesTheGoalsAndWhetherTheFieldStillMatchesThem();

    testAFreshGridIsOpenGroundAndOutsideIsWall();
    testResizeRefusesWhatItCannotHoldAndKeepsWhatItHad();
    testWritingACostStalesTheField();

    testDistancesAreTenPerStepAndFourteenPerDiagonal();
    testACostlyCellIsWalkedAroundRatherThanThrough();
    testAWallIsRoutedAroundAndTheFlowAgreesWithTheField();
    testAWalledOffRegionIsUnreachableRatherThanFar();
    testNoDiagonalThroughTheSeamBetweenTwoWalls();
    testAGoalOnAWallIsRefusedRatherThanFloodedFrom();
    testAGoalOutsideTheGridIsIgnoredAndTheRestStillWork();
    testSeveralGoalsAreOneSearchToTheNearest();
    testATieIsBrokenByTheNeighbourOrderAndTheOrderIsFixed();
    testTheWholeFieldIsPinnedSoAnyChangeOfAnswerIsVisible();
    testADistanceThatWouldNotFitIsUnreachableRatherThanWrapped();
    testEveryDistanceIsConsistentWithItsNeighbours();

    testCellCentresAreHalfACellInFromTheCorner();
    testTheTwoPlanesDisagreeAboutWhichWayIsForward();
    testCellAtIsTheInverseOfCellCentreAndRefusesTheOutside();

    testABoxColliderBlocksTheCellsItCovers();
    testATriggerIsWalkedIntoRatherThanAround();
    testACapsuleIsAUnitAndDoesNotBlockTheGround();
    testAColliderOutsideTheGridStampsNothing();
    testAColliderStraddlingTheOriginIsClampedRatherThanWrapped();
    testStampingAnUnsizedGridIsRefusedRatherThanReadOffItsEnd();
    testAScaledColliderBlocksMoreThanAnUnscaledOne();

    testTheSplitMixGeneratorIsThePublishedOne();
    testAStarCostsWhatTheFieldSaysOnEveryPairOfEveryHandBuiltGrid();
    testAStarCostsWhatTheFieldSaysOnEveryPairOfSeededGrids();
    testAStarCostsWhatTheFieldSaysOnSampledPairsOfLargerGrids();
    testARouteCostsWhatLeavingItsCellsCostsSoOneWayIsNotTheOther();
    testAPathNeedsAnOpenStartAndGoalInsideTheGrid();
    testAStartThatIsTheGoalIsOneCellAndCostsNothing();
    testAPathDoesNotCutTheSeamBetweenTwoWallsOrClipOneWallsCorner();
    testAPathGoesRoundMudWhenRoundIsCheaperAndThroughItWhenItIsNot();
    testTheOverflowGuardRefusesWhatCannotBePricedAndTakesTheLastThatFits();
    testARouteThatCostsExactlyTheLargestDistanceIsFoundAndOneMoreIsRefused();
    testTheSearchStopsAtTheGoalAndTheHeuristicEarnsItsKeep();
    testASearchAtTheCellCapFindsItsWayAndTouchesAlmostNothing();
    testThePathPicturesArePinnedSoAnyChangeOfTieBreakIsVisible();
    testBuffersReusedAcrossSearchesAndGridsGiveTheAnswersOfFreshOnes();
    testAStepOffEveryCostThereIsIsPricedInFullAndTheSearchAgreesWithTheField();
    testAStarCostsWhatTheFieldSaysOnGridsWhoseMudSpansEveryMagnitude();
    testARouteWhoseOpenEntriesPassTwoToTheThirtySecondIsFoundAndTheEntriesAreNotExpanded();
    testTheSearchNumberWrapsAndClearsTheStampsSoNothingOfTheLastRoundIsRead();
    testALineAcrossAMillionCellsOfTheDearestGroundIsPricedAndSmoothedInSixtyFourBits();
    testASearchReadsTheCostsAndLeavesTheFieldAlone();

    testLineOfSightIsExactlyWhatTheSegmentTouchesOnEveryPairAndEveryWall();
    testLineOfSightOnRandomGridsAgreesWithTheGeometryAndIsSymmetric();
    testALineThroughACornerTouchesBothSideCellsAndOneThroughAnEdgeTouchesBoth();
    testLineOfSightNeedsOpenEndsInsideTheGridAndZeroesThePriceWhenRefused();
    testTheDigitalLinePriceIsThePathsPriceAndIsAsymmetricLikeIt();
    testSmoothingKeepsOnlyTheCornersThatMatterOnTheThreePinnedScenes();
    testASmoothedPathNeverCrossesDearerGroundThanTheWayItWentRound();
    testAShortcutIsPricedByTheDigitalLineSoItsSegmentCanClipADearerCellAndThatIsTheDocumentedLimit();
    testSmoothingWalksTheSpiralAndTheStaircaseOfWalls();
    testSmoothingOnSeededPathsKeepsItsPromises();
    testSmoothingLeavesWhatItCannotReadAsItCame();
    testCellCentersAreTheWorldPlacesToWalkTo();

    testTheDefaultOptionsStampExactlyWhatTheThreeArgumentCallAlwaysDid();
    testALayerMaskStampsOnlyTheCollidersOnTheLayersItNames();
    testAHeightWindowLetsAFloorAndABridgeShareCellsWithTheRoadBetween();
    testTheWindowIsOpenAtBothEndsAndNanOrInfinityIsNoWindow();
    testAColliderAtInfiniteHeightIsStampedByTheDefaultAsItAlwaysWasAndAFiniteWindowSortsIt();
    testTheHeightWindowIsZOnTheXYPlaneAndNotY();
    testCapsulesStampOnlyWhenAskedAndAsTheBoxAroundThem();
    testHullsStampOnlyWithACacheAndAsTheBoxAroundTheirMeshBounds();
    testACapsulesLocalCentreMovesItsFootprintAndItsHeightAndTheEntitysScaleMovesTheCentre();
    testAHullIsTheBoxAroundItsLocalBoundsWhereverTheMeshSitsAboutItsOrigin();
    testTriggersAndInactiveEntitiesAreSkippedWhateverTheShapeAndTheOptions();

    testAMeshesFloorIsWalkedOnAndItsFacesThatAreNotGroundBlock();
    testARotatedMeshesWallOnAGridLineBlocksTheSameColumn();
    testAMeshesWallBlocksTheColumnItStandsInAndOneColumnOnly();
    testAMeshWallAcrossTheWholeGridCannotBeSteppedThroughDiagonally();
    testAMeshRampBlocksOnlyWhenItIsSteeperThanTheLimit();
    testAMeshHasTheHeightBandOfTheOtherShapesAndItsFacesAreCutToIt();
    testAClosedCrateMeshBlocksItsSidesAndWithoutAWindowItsBaseToo();
    testAMeshColliderKeepsTheRulesOfTheOtherShapesAndTheOnePhysicsHasOfIt();
    testAMeshOnTheXYPlaneHasZForUp();

    testARouteInWorldPositionsIsThePathSmoothedAndPlaced();
    testARouteOnTheXYPlaneIsTheSameRouteLaidOutDownTheScreen();
    testARouteIsNotFoundWhereThePathIsNotAndSaysNothingMore();
    testDrawPathDrawsLinesBetweenCellMiddlesAndARingOnTheEnd();

    for (const std::filesystem::path& path : MeshLevel::written()) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    // The floor is the count the suite measures (GCC 13.3, Release; the same in every configuration, since nothing here depends on the machine, a
    // device or a sanitizer): it was 80 and a whole group of cases could fall out of main() with the suite still green. S24 raised it with its cases: the
    // search and its oracle, smoothing, the stamp options (373 after step 4) and the route and its drawing (416), and the mutation pass of
    // docs/planning/2026-12-21-s24-mutants/README.md added the cases a mutant had survived (the exact largest distance, a stubby lying capsule, a sphere
    // that is a trigger or is switched off, a cell size of zero): 428. The review pass of the same day added the cases its findings asked for: a
    // collider at an infinite height under the default window, a capsule's local centre, a hull off its origin, a step off every cost from 2 to
    // 65,535, grids whose mud spans every magnitude, a route whose open entries pass 2^32, a row of a million cells, the wrap of the search
    // number, the limit of the digital line's price and a gap in the list Smooth is given: 482. The triangle meshes' cases (ground and faces, the
    // column a wall stands in, a diagonal no unit can cross, the slope limit, the cut to the height band, a closed crate, the rules of the other
    // shapes and the XY plane) made it 532. Nothing here depends on the machine, a device or a locale, so the count is the same in every
    // configuration (measured: GCC 13.3, Release).
    return test::summary("test_nav", 525);
}
