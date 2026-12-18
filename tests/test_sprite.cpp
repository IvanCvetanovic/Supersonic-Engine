// Regression tests for sprite flipbooks.
//
// The arithmetic here fails quietly and specifically. A cell index off by one
// shows a sliver of the neighbouring frame, which reads as a badly cut sheet. A
// row counted from the bottom plays the animation in the right ORDER from the
// wrong place, which reads as the artist exporting it upside down. Neither
// looks like a renderer bug and neither is visible in a still.
//
// And one failure that is not visual at all: the frame index is written by a
// tick and read by the next one, so it is simulation state. Left out of the
// state hash, a replay diverges on the frame a sprite is showing and reports
// SUCCESS - the falsely-true shape this engine has already shipped twice, once
// for a recycle counter and once for script state.

#include "TestHarness.hpp"

#include "core/ComponentCodec.hpp"
#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StateHash.hpp"

#include <cmath>
#include <limits>
#include <cstring>
#include <sstream>
#include <string>

using namespace Supersonic;

namespace {

SpriteAnimationComponent sheet(uint32_t columns, uint32_t rows, float fps) {
    SpriteAnimationComponent sprite;
    sprite.columns = columns;
    sprite.rows = rows;
    sprite.framesPerSecond = fps;
    return sprite;
}

// One tick at sixty hertz, which is what the simulation clock actually runs at.
constexpr float kTick = 1.0f / 60.0f;

} // namespace

// --- where a cell is -------------------------------------------------------

static void testTheFirstCellIsTheTopLeftCornerScaledToTheGrid() {
    glm::vec2 scale(0.0f), offset(1.0f);
    SpriteAnimationSystem::CellTransform(4, 4, 0, scale, offset);

    CHECK_NEAR(scale.x, 0.25f);
    CHECK_NEAR(scale.y, 0.25f);
    CHECK_NEAR(offset.x, 0.0f);
    CHECK_MSG(offset.y == 0.0f, "cell zero is the origin of the texture, not the middle of it");
}

static void testCellsRunAcrossBeforeTheyRunDown() {
    // The packing order of every sprite tool there is. Getting it transposed
    // plays a 4x4 sheet as four columns rather than four rows, which is a
    // legible animation of the wrong thing.
    glm::vec2 scale(0.0f), offset(0.0f);

    SpriteAnimationSystem::CellTransform(4, 4, 1, scale, offset);
    CHECK_MSG(std::fabs(offset.x - 0.25f) < 1e-5f, "cell 1 is one column across");
    CHECK_MSG(offset.y == 0.0f, "and still on the first row");

    SpriteAnimationSystem::CellTransform(4, 4, 4, scale, offset);
    CHECK_MSG(offset.x == 0.0f, "cell 4 has wrapped back to the first column");
    CHECK_MSG(std::fabs(offset.y - 0.25f) < 1e-5f, "and moved one row DOWN");
}

static void testARowIsCountedFromTheTop() {
    // Texture coordinates start at the top left, and so does every sheet. A
    // sheet counted from the bottom animates correctly and shows the wrong
    // cells, which nobody attributes to the engine.
    glm::vec2 scale(0.0f), offset(0.0f);
    SpriteAnimationSystem::CellTransform(1, 4, 3, scale, offset);

    CHECK_MSG(std::fabs(offset.y - 0.75f) < 1e-5f,
              "the last row of a four-row sheet begins three quarters down");
}

static void testANonSquareGridScalesEachAxisByItsOwnCount() {
    // The case a square sheet cannot catch: one divisor used for both axes
    // passes every 4x4 test and stretches an 8x2 strip.
    glm::vec2 scale(0.0f), offset(0.0f);
    SpriteAnimationSystem::CellTransform(8, 2, 9, scale, offset);

    CHECK_NEAR(scale.x, 0.125f);
    CHECK_NEAR(scale.y, 0.5f);
    CHECK_MSG(std::fabs(offset.x - 0.125f) < 1e-5f, "cell 9 is column 1");
    CHECK_MSG(std::fabs(offset.y - 0.5f) < 1e-5f, "of row 1");
}

static void testACellPastTheEndWrapsRatherThanLeavingTheSheet() {
    // Sampling past the edge hands the look of the animation to whatever clamp
    // mode the texture happens to carry.
    glm::vec2 wrapped(0.0f), first(0.0f), scale(0.0f);
    SpriteAnimationSystem::CellTransform(4, 4, 16, scale, wrapped);
    SpriteAnimationSystem::CellTransform(4, 4, 0, scale, first);

    CHECK_MSG(wrapped == first, "cell sixteen of a sixteen-cell sheet is cell zero");
}

static void testADegenerateGridIsTheWholeTexture() {
    // A division, otherwise. A sheet authored 0x0 is a typo, and the whole
    // texture is what a material that never asked for a transform gets.
    glm::vec2 scale(0.0f), offset(1.0f);
    SpriteAnimationSystem::CellTransform(0, 4, 2, scale, offset);

    CHECK_NEAR(scale.x, 1.0f);
    CHECK_NEAR(scale.y, 1.0f);
    CHECK_MSG(offset == glm::vec2(0.0f), "and it is the identity, not an arbitrary corner");
}

// --- when it advances ------------------------------------------------------

static void testAFrameLastsExactlyAsLongAsTheRateSays() {
    // Ten frames a second at a sixtieth of a second per tick is six ticks a
    // frame. Asserted on both sides of the boundary, because a comparison
    // written the wrong way round is off by exactly one tick and looks fine.
    SpriteAnimationComponent sprite = sheet(4, 4, 10.0f);

    for (int i = 0; i < 5; ++i) SpriteAnimationSystem::Advance(sprite, kTick);
    CHECK_MSG(sprite.frame == 0u, "five ticks is not yet a tenth of a second");

    SpriteAnimationSystem::Advance(sprite, kTick);
    CHECK_MSG(sprite.frame == 1u, "and the sixth one is");
}

static void testOneLongTickCrossesEveryFrameItShould() {
    // The accumulator is a while loop rather than a single decrement, so a tick
    // longer than a frame does not silently drop the ones it passed. A single
    // `if` here would cap a flipbook at one frame per tick, which only shows on
    // a slow sheet nobody tests or a fast rate nobody expects.
    SpriteAnimationComponent sprite = sheet(4, 4, 100.0f);

    SpriteAnimationSystem::Advance(sprite, 0.045f);   // four and a half frames
    CHECK_MSG(sprite.frame == 4u, "four whole frames elapsed in one step");
    CHECK_MSG(sprite.elapsed > 0.0f, "and the remainder is carried, not discarded");
}

static void testALoopingAnimationComesBackToItsFirstFrame() {
    SpriteAnimationComponent sprite = sheet(2, 2, 60.0f);
    sprite.loop = true;

    for (int i = 0; i < 4; ++i) SpriteAnimationSystem::Advance(sprite, kTick);

    CHECK_MSG(sprite.frame == 0u, "four frames of a four-cell loop is back at the start");
    CHECK_MSG(sprite.playing, "and it is still running");
}

static void testAOneShotStopsOnItsLastFrameRatherThanItsFirst() {
    // The bug everybody recognises and nobody can name: an explosion that ends
    // by showing its opening puff again. Stopping is not the same as wrapping.
    SpriteAnimationComponent sprite = sheet(2, 2, 60.0f);
    sprite.loop = false;

    for (int i = 0; i < 20; ++i) SpriteAnimationSystem::Advance(sprite, kTick);

    CHECK_MSG(sprite.frame == 3u, "it holds the last cell of the four");
    CHECK_MSG(!sprite.playing, "and reports that it has finished");
}

static void testAPausedFlipbookDoesNotMove() {
    SpriteAnimationComponent sprite = sheet(4, 4, 60.0f);
    sprite.playing = false;

    for (int i = 0; i < 30; ++i) SpriteAnimationSystem::Advance(sprite, kTick);

    CHECK_MSG(sprite.frame == 0u, "a paused animation stays on its frame");
    CHECK_MSG(sprite.elapsed == 0.0f, "and does not bank the time to spend on resuming");
}

static void testASingleCellAnimationDoesNotSpin() {
    // A 1x1 sheet is a still. Advancing it would burn the accumulator forever
    // rewriting the same cell, and a non-looping one would "finish".
    SpriteAnimationComponent sprite = sheet(1, 1, 60.0f);
    sprite.loop = false;

    for (int i = 0; i < 10; ++i) SpriteAnimationSystem::Advance(sprite, kTick);

    CHECK_MSG(sprite.frame == 0u, "there is nowhere for a one-cell animation to go");
    CHECK_MSG(sprite.playing, "and it has not 'finished' either");
}

static void testAZeroRateHoldsStillRatherThanDividingByIt() {
    SpriteAnimationComponent sprite = sheet(4, 4, 0.0f);
    for (int i = 0; i < 10; ++i) SpriteAnimationSystem::Advance(sprite, kTick);
    CHECK_MSG(sprite.frame == 0u, "no rate is no motion, not an infinite one");
}

// --- numbers a file can write that a clock cannot run on --------------------

// The original loop, verbatim, as the reference the real one has to agree with
// for every input a flipbook can really have. `frame` and `elapsed` are in the
// state hash, so "agrees" is bit for bit and not "close".
static void referenceAdvance(SpriteAnimationComponent& sprite, float fixedDelta) {
    if (!sprite.playing) return;
    if (fixedDelta <= 0.0f) return;
    if (sprite.framesPerSecond <= 0.0f) return;
    const uint32_t count = sprite.resolvedFrameCount();
    if (count == 0) return;
    if (count == 1) { sprite.frame = 0; return; }

    const float secondsPerFrame = 1.0f / sprite.framesPerSecond;
    sprite.elapsed += fixedDelta;
    while (sprite.elapsed >= secondsPerFrame) {
        sprite.elapsed -= secondsPerFrame;
        if (sprite.frame + 1 < count) { ++sprite.frame; continue; }
        if (sprite.loop) { sprite.frame = 0; continue; }
        sprite.playing = false;
        sprite.elapsed = 0.0f;
        return;
    }
}

static bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

static void testEveryRateAFlipbookCanHaveAdvancesAsItAlwaysDid() {
    // The property that lets the guards below exist: for every rate and tick a
    // flipbook really runs at, the new loop and the old one are the same
    // function. The grid keeps the frames crossed in one tick under about nine
    // hundred; past that is the regime the guard is for.
    const float rates[] = {0.5f, 1.0f, 7.5f, 10.0f, 12.0f, 24.0f, 30.0f, 60.0f, 100.0f, 240.0f, 1000.0f};
    const float ticks[] = {kTick, 1.0f / 120.0f, 0.045f, 0.5f, 1.0f};
    const uint32_t grids[][3] = {{1, 1, 0}, {2, 2, 0}, {4, 4, 0}, {8, 1, 3}, {3, 5, 7}, {4, 4, 100}};

    int compared = 0;
    for (const float fps : rates) {
        for (const float delta : ticks) {
            if (fps * delta > 900.0f) continue;
            for (const auto& g : grids) {
                for (const bool loop : {true, false}) {
                    SpriteAnimationComponent a = sheet(g[0], g[1], fps);
                    a.loop = loop;
                    a.frameCount = g[2];
                    SpriteAnimationComponent b = a;
                    for (int step = 0; step < 150; ++step) {
                        SpriteAnimationSystem::Advance(a, delta);
                        referenceAdvance(b, delta);
                        if (a.frame != b.frame || !sameBits(a.elapsed, b.elapsed) || a.playing != b.playing) {
                            CHECK_MSG(false, "diverged from the original loop at fps " +
                                                 std::to_string(fps) + " delta " + std::to_string(delta));
                            return;
                        }
                    }
                    ++compared;
                }
            }
        }
    }
    CHECK_MSG(compared > 400, "and the grid really compared a lot of cases");
}

static void testAGridPastThirtyTwoBitsDoesNotWrapItsCellCount() {
    // 65536 x 65536 is 2^32 cells: columns * rows in uint32_t was ZERO, and
    // `cell % 0` is an integer division by zero - a crash, from a sheet size a
    // scene can say. One row more wraps to a small wrong number instead.
    glm::vec2 scale(0.0f), offset(0.0f);
    SpriteAnimationSystem::CellTransform(65536, 65536, 5, scale, offset);
    CHECK_NEAR(scale.x, 1.0f / 65536.0f);
    CHECK_NEAR(offset.x, 5.0f / 65536.0f);
    CHECK_NEAR(offset.y, 0.0f);

    // 65537 x 65537 is 4295098369 cells, which wraps to 131073. The last cell a
    // uint32 can name is well inside the real grid, and sits where integer
    // arithmetic in 64 bits says it does.
    const uint64_t cell = 4294967295ull;
    SpriteAnimationSystem::CellTransform(65537, 65537, static_cast<uint32_t>(cell), scale, offset);
    CHECK_NEAR(offset.x, static_cast<float>(cell % 65537) / 65537.0f);
    CHECK_NEAR(offset.y, static_cast<float>(cell / 65537) / 65537.0f);
}

static void testASheetTooBigToCountStillResolvesItsFrames() {
    // The same product, in resolvedFrameCount: 2^32 cells came back as a grid of
    // zero, so the animation played nothing. It is clamped to what a frame count
    // can hold.
    SpriteAnimationComponent sprite = sheet(65536, 65536, 12.0f);
    CHECK_MSG(sprite.resolvedFrameCount() == 0xFFFFFFFFu,
              "a grid of more cells than a frame count can hold keeps all it can count");

    // An ordinary sheet is exactly what it was.
    SpriteAnimationComponent ordinary = sheet(4, 4, 12.0f);
    ordinary.firstFrame = 3;
    CHECK_EQ(static_cast<int>(ordinary.resolvedFrameCount()), 13);
}

static void testARateOfInfinityDoesNotHangTheTick() {
    // 1 / infinity is zero, and `while (elapsed >= 0)` never ends: a simulation
    // tick that never returns, from "FramesPerSecond": 1e999 in a scene.
    SpriteAnimationComponent sprite = sheet(4, 4, std::numeric_limits<float>::infinity());
    SpriteAnimationSystem::Advance(sprite, kTick);
    CHECK_MSG(sprite.frame < 16u, "the call returned, and left a frame that exists");

    SpriteAnimationComponent nan = sheet(4, 4, std::numeric_limits<float>::quiet_NaN());
    SpriteAnimationSystem::Advance(nan, kTick);
    CHECK_MSG(nan.frame < 16u, "and so did NaN");
}

static void testAVeryFastRateCrossesItsFramesInOneBoundedStep() {
    // A rate of 1e30 is 1.6e28 frames in one tick. The loop would have run them
    // one at a time. It lands where the arithmetic says, in bounded time, with
    // the invariants any flipbook has: a frame that exists, and a remainder that
    // is less than a frame.
    SpriteAnimationComponent looping = sheet(2, 2, 1e30f);
    SpriteAnimationSystem::Advance(looping, kTick);
    CHECK_MSG(looping.frame < 4u, "a looping sheet is on a frame it has");
    CHECK_MSG(looping.elapsed >= 0.0f && looping.elapsed < 1.0f / 1e30f * 1.0001f,
              "and carries less than one frame of time");
    CHECK(looping.playing);

    // A one-shot passes its last frame many times over, so it has stopped there.
    SpriteAnimationComponent once = sheet(2, 2, 1e30f);
    once.loop = false;
    SpriteAnimationSystem::Advance(once, kTick);
    CHECK_MSG(!once.playing, "a one-shot has finished");
    CHECK_EQ(static_cast<int>(once.frame), 3);
    CHECK_NEAR(once.elapsed, 0.0f);

    // Many ticks of it, each bounded.
    for (int i = 0; i < 1000; ++i) SpriteAnimationSystem::Advance(looping, kTick);
    CHECK(looping.frame < 4u);
}

static void testFrameCountZeroMeansEveryCellFromTheFirst() {
    SpriteAnimationComponent all = sheet(4, 4, 10.0f);
    CHECK_EQ(all.resolvedFrameCount(), 12u * 0u + 16u);

    SpriteAnimationComponent tail = sheet(4, 4, 10.0f);
    tail.firstFrame = 12;
    CHECK_MSG(tail.resolvedFrameCount() == 4u,
              "a run starting twelve cells in has four left, not sixteen");

    SpriteAnimationComponent named = sheet(4, 4, 10.0f);
    named.firstFrame = 4;
    named.frameCount = 4;
    CHECK_MSG(named.resolvedFrameCount() == 4u, "and an explicit count wins outright");
}

static void testASecondAnimationInTheSameSheetPlaysItsOwnCells() {
    // Several animations packed into one sheet is the ordinary case and the
    // reason firstFrame exists. A run that ignored it would play the walk cycle
    // whichever animation you asked for.
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 4;
    sprite.firstFrame = 8;
    sprite.frameCount = 4;
    sprite.framesPerSecond = 60.0f;
    registry.emplace<MaterialComponent>(entity);

    SpriteAnimationSystem::Update(registry, kTick);
    SpriteAnimationSystem::Apply(registry);

    // One tick at sixty is one frame: cell 9, which is row 2 column 1.
    const auto& material = registry.get<MaterialComponent>(entity);
    CHECK_MSG(std::fabs(material.uvOffset.x - 0.25f) < 1e-5f, "column 1");
    CHECK_MSG(std::fabs(material.uvOffset.y - 0.5f) < 1e-5f, "of row 2");
}

// --- what it writes --------------------------------------------------------

static void testTheSystemWritesTheMaterialItAnimates() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 1;
    sprite.framesPerSecond = 60.0f;
    auto& material = registry.emplace<MaterialComponent>(entity);
    material.uvScale = glm::vec2(1.0f);

    SpriteAnimationSystem::Update(registry, kTick);
    SpriteAnimationSystem::Apply(registry);

    CHECK_NEAR(registry.get<MaterialComponent>(entity).uvScale.x, 0.25f);
    CHECK_MSG(std::fabs(registry.get<MaterialComponent>(entity).uvOffset.x - 0.25f) < 1e-5f,
              "one tick at sixty frames a second is the second cell");
}

static void testAPausedSpriteStillSaysWhichCellItIsShowing() {
    // The cell is where the sprite IS, not something that happens when it
    // moves. Writing it only on advance leaves a scene loaded mid-animation
    // drawing its whole sheet until something happens to step it - and a paused
    // sprite drawing the wrong cell is the same bug held still.
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 1;
    sprite.frame = 2;
    sprite.playing = false;
    registry.emplace<MaterialComponent>(entity);

    SpriteAnimationSystem::Update(registry, kTick);
    SpriteAnimationSystem::Apply(registry);

    const auto& material = registry.get<MaterialComponent>(entity);
    CHECK_NEAR(material.uvScale.x, 0.25f);
    CHECK_MSG(std::fabs(material.uvOffset.x - 0.5f) < 1e-5f,
              "a paused sprite on cell two shows cell two");
}

static void testASpriteWithNoMaterialIsSkippedRatherThanCrashing() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<SpriteAnimationComponent>(entity).columns = 4;

    SpriteAnimationSystem::Update(registry, kTick);
    SpriteAnimationSystem::Apply(registry);
    CHECK_MSG(!registry.all_of<MaterialComponent>(entity),
              "the system pairs the two rather than inventing one");
}

// --- and it is in the oracle -----------------------------------------------

static void testTheStateHashSeesWhichFrameASpriteIsOn() {
    // THE ONE THAT MATTERS. The frame index is written by a tick and read by
    // the next, so it is state by the same test that admitted a script's
    // counter and a body's velocity. Left out, a replay whose sprites diverge
    // reports success - and it would keep reporting success until the
    // divergence reached something the hash could see, naming a tick thousands
    // after the one that caused it.
    entt::registry a;
    entt::registry b;
    for (entt::registry* registry : {&a, &b}) {
        const auto entity = registry->create();
        registry->emplace<TransformComponent>(entity);
        auto& sprite = registry->emplace<SpriteAnimationComponent>(entity);
        sprite.columns = 4;
        sprite.rows = 4;
    }

    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b),
              "two registries in the same state agree - the control for the case below");

    for (auto entity : b.view<SpriteAnimationComponent>()) {
        b.get<SpriteAnimationComponent>(entity).frame = 1;
    }

    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b),
              "one sprite one frame apart is a divergence the oracle must report");
}

static void testTheStateHashSeesTheAccumulatorAndTheStopToo() {
    // The two other things a tick writes. The accumulator diverging by one tick
    // is a divergence that has not reached the frame index YET, which is
    // exactly when it is cheap to find.
    entt::registry a;
    entt::registry b;
    for (entt::registry* registry : {&a, &b}) {
        const auto entity = registry->create();
        registry->emplace<TransformComponent>(entity);
        registry->emplace<SpriteAnimationComponent>(entity);
    }

    for (auto entity : b.view<SpriteAnimationComponent>()) {
        b.get<SpriteAnimationComponent>(entity).elapsed = 0.001f;
    }
    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b),
              "a sprite a fraction of a frame ahead has diverged");

    entt::registry c;
    {
        const auto entity = c.create();
        c.emplace<TransformComponent>(entity);
        c.emplace<SpriteAnimationComponent>(entity).playing = false;
    }
    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(c),
              "and so has one whose one-shot has finished when the other's has not");
}

static void testAuthoredFieldsAreNotHashed() {
    // The other half, and it is not a nicety. `columns`, `rows` and the rate
    // are authored: no tick can change them, and hashing them would make
    // retuning an animation in the inspector read as a simulation divergence.
    // The hash covers what a tick WRITES, which is the rule the header states.
    entt::registry a;
    entt::registry b;
    for (entt::registry* registry : {&a, &b}) {
        const auto entity = registry->create();
        registry->emplace<TransformComponent>(entity);
        auto& sprite = registry->emplace<SpriteAnimationComponent>(entity);
        sprite.columns = 4;
        sprite.rows = 4;
    }

    for (auto entity : b.view<SpriteAnimationComponent>()) {
        auto& sprite = b.get<SpriteAnimationComponent>(entity);
        sprite.columns = 8;
        sprite.framesPerSecond = 30.0f;
        sprite.loop = false;
    }

    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b),
              "an authored change is an edit, not a divergence");
}

// --- and it survives being saved -------------------------------------------

static void testTheAnimationSurvivesARoundTrip() {
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity, "Flame");
    source.emplace<TransformComponent>(entity);
    auto& sprite = source.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 8;
    sprite.rows = 2;
    sprite.firstFrame = 3;
    sprite.frameCount = 5;
    sprite.framesPerSecond = 24.0f;
    sprite.loop = false;
    sprite.playing = false;
    sprite.frame = 2;
    sprite.elapsed = 0.01f;

    std::ostringstream out;
    out << "{\n";
    ComponentCodec::Write(source, entity, out, "  ");
    out << "}\n";

    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse(out.str(), node, error),
              "the written component must be valid JSON: " + error);

    entt::registry loaded;
    const auto restored = loaded.create();
    ComponentCodec::Read(loaded, restored, node);

    CHECK_MSG(loaded.all_of<SpriteAnimationComponent>(restored), "the component came back");
    const auto& back = loaded.get<SpriteAnimationComponent>(restored);
    CHECK_EQ(back.columns, 8u);
    CHECK_EQ(back.rows, 2u);
    CHECK_EQ(back.firstFrame, 3u);
    CHECK_EQ(back.frameCount, 5u);
    CHECK_NEAR(back.framesPerSecond, 24.0f);
    CHECK_MSG(!back.loop, "loop is false and false is not the default");
    CHECK_MSG(!back.playing, "and so is playing");

    // Where it had got to comes back too, for the reason AnimatorComponent::time
    // does: otherwise stopping and starting play mode snaps every animation in
    // the level back to its opening cell.
    CHECK_EQ(back.frame, 2u);
    CHECK_MSG(std::fabs(back.elapsed - 0.01f) < 1e-5f, "and so does the part-frame");
}

static void testASceneWrittenBeforeThisExistedLoadsAsAStill() {
    // Columns and rows default to ONE, not zero. A key missing from an older
    // scene must never be the difference between a picture and a division.
    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse("{ \"SpriteAnimation\": { } }", node, error), error);

    entt::registry registry;
    const auto entity = registry.create();
    ComponentCodec::Read(registry, entity, node);

    const auto& sprite = registry.get<SpriteAnimationComponent>(entity);
    CHECK_EQ(sprite.columns, 1u);
    CHECK_EQ(sprite.rows, 1u);
    CHECK_MSG(sprite.resolvedFrameCount() == 1u, "which is a one-cell still, and drawable");
}

static void testTheCellIsWrittenWithNoTickAtAll() {
    // THE EDITOR CASE, and the reason the clock and the cell are two calls.
    //
    // The tick loop is gated on play mode. With the write folded into the tick,
    // a sprite in the editor drew its whole sheet - with the inspector beside
    // it reporting "Frame 0 of 16" - until Play was pressed. That is the
    // complaint the orthographic viewport was built to answer, reappearing
    // inside the feature meant to be authored through it.
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 4;
    sprite.frame = 6;
    auto& material = registry.emplace<MaterialComponent>(entity);
    material.uvScale = glm::vec2(1.0f);
    material.uvOffset = glm::vec2(0.0f);

    // No Update. This is exactly what edit mode runs.
    SpriteAnimationSystem::Apply(registry);

    CHECK_NEAR(material.uvScale.x, 0.25f);
    CHECK_MSG(std::fabs(material.uvOffset.x - 0.5f) < 1e-5f, "cell 6 is column 2");
    CHECK_MSG(std::fabs(material.uvOffset.y - 0.25f) < 1e-5f, "of row 1");
}

static void testApplyIsAWriteAndNotAClock() {
    // The other half of the split. Apply must not advance anything, or the
    // editor would animate at frame rate - which is the defect the whole
    // component is arranged to avoid, arriving through the door opened to fix
    // a different one.
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 4;
    sprite.framesPerSecond = 1000.0f;
    registry.emplace<MaterialComponent>(entity);

    for (int i = 0; i < 100; ++i) SpriteAnimationSystem::Apply(registry);

    CHECK_MSG(sprite.frame == 0u, "a hundred frames of drawing is not a hundred ticks");
    CHECK_MSG(sprite.elapsed == 0.0f, "and no time has passed");
}

static void testASpriteWithNoMaterialYetStillKeepsTime() {
    // Update walks every sprite rather than the pair Apply walks. A clock
    // stopped because nothing was drawing it would jump the moment a material
    // was attached, which is a bug that only appears in a scene assembled in
    // an unusual order.
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 1;
    sprite.framesPerSecond = 60.0f;

    SpriteAnimationSystem::Update(registry, kTick);
    CHECK_MSG(sprite.frame == 1u, "the clock runs whether or not anything is reading it");
}

// --- sprite events and finished (S18) --------------------------------------------------------------------------------------

// The sprite list, or an empty one when the registry has made none (a test that reaches for it must fail, not fault).
static const std::vector<AnimationEvent>& spriteList(const entt::registry& registry) {
    static const std::vector<AnimationEvent> none;
    const AnimationEvents* events = FindAnimationEvents(registry);
    return events != nullptr ? events->sprite : none;
}

static SpriteEventsComponent track(std::initializer_list<std::pair<uint32_t, const char*>> keys) {
    SpriteEventsComponent component;
    for (const auto& key : keys) component.events.push_back({key.first, key.second});
    return component;
}

static void testTheEventStepEndsWhereAdvanceEndsForEveryRateAndRunToTheBit() {
    // SpriteEvents::Advance is SpriteAnimationSystem::Advance's loop on a copy, recording the cells it enters. The claim that
    // makes the events replay-safe is that the copy and the original agree, so this runs both over a wide grid of rates, steps,
    // run lengths, loop modes and starting states and requires the same frame, the same carried time to the bit and the same
    // playing flag, tick after tick, including the rates past the step budget (where the copy marks itself truncated and is
    // not compared on the closed-form remainder).
    const float rates[] = {0.0f, 0.5f, 1.0f, 7.5f, 12.0f, 24.0f, 60.0f, 240.0f, 1000.0f, 61440.0f, 100000.0f, 1.0e9f};
    const float steps[] = {0.0f, kTick, 1.0f / 120.0f, 0.045f, 0.5f, 1.0f, 25.0f};
    const uint32_t grids[][3] = {{1, 1, 0}, {2, 2, 0}, {4, 4, 0}, {8, 1, 3}, {3, 5, 7}, {4, 4, 100}, {1, 1, 1}, {2, 1, 2}};
    int compared = 0;
    int truncated = 0;
    SpriteEvents::Step step;
    for (const float fps : rates) {
        for (const float delta : steps) {
            for (const auto& g : grids) {
                for (const bool loop : {true, false}) {
                    for (const bool startPlaying : {true, false}) {
                        SpriteAnimationComponent real = sheet(g[0], g[1], fps);
                        real.loop = loop;
                        real.frameCount = g[2];
                        real.playing = startPlaying;
                        real.frame = real.resolvedFrameCount() > 1 ? 1u : 0u;
                        real.elapsed = 0.003f;
                        for (int tick = 0; tick < 40; ++tick) {
                            SpriteEvents::Advance(real, delta, step);
                            const SpriteAnimationComponent before = real;
                            SpriteAnimationSystem::Advance(real, delta);
                            ++compared;
                            if (step.truncated) {
                                ++truncated;
                                break; // closed form: the real one finishes it, the events for it are not produced
                            }
                            if (step.after.frame != real.frame || !sameBits(step.after.elapsed, real.elapsed) || step.after.playing != real.playing) {
                                CHECK_MSG(false, "SpriteEvents::Advance diverged from SpriteAnimationSystem::Advance at fps " + std::to_string(fps) +
                                                     " delta " + std::to_string(delta) + " grid " + std::to_string(g[0]) + "x" + std::to_string(g[1]) +
                                                     "/" + std::to_string(g[2]) + " loop " + std::to_string(loop) + " tick " + std::to_string(tick));
                                return;
                            }
                            if (step.finished != (before.playing && !real.playing)) {
                                CHECK_MSG(false, "finished is exactly 'was playing, and is not' at fps " + std::to_string(fps) + " delta " + std::to_string(delta));
                                return;
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK_MSG(compared > 5000, "the grid really compared a lot of ticks: " + std::to_string(compared));
    CHECK_MSG(truncated > 20, "and reached the step budget in several of them: " + std::to_string(truncated));
}

static void testTheCellsAStepEntersAreTheArithmeticOfTheRun() {
    // An oracle that shares no code with the loop: from frame f the cells entered are f + 1, f + 2 ... (wrapping to 0 in a loop,
    // stopping at the last cell otherwise), and how many is how far the frame moved.
    SpriteEvents::Step step;
    {
        SpriteAnimationComponent sprite = sheet(4, 1, 12.0f); // 4 cells, 12 fps
        sprite.frame = 1;
        SpriteEvents::Advance(sprite, 0.26f, step); // three cells' worth of time (0.0833 each): 1 -> 2, 3, 0
        const std::vector<uint32_t> expect = {2, 3, 0};
        CHECK_MSG(step.entered == expect && !step.finished && step.after.frame == 0, "a loop of four from cell 1 enters 2, 3 and comes round to 0");
    }
    {
        SpriteAnimationComponent sprite = sheet(4, 1, 12.0f);
        sprite.loop = false;
        sprite.frame = 1;
        SpriteEvents::Advance(sprite, 0.26f, step);
        const std::vector<uint32_t> expect = {2, 3};
        CHECK_MSG(step.entered == expect && step.finished && !step.after.playing && step.after.frame == 3, "a one-shot enters 2 and 3, stops on 3 and says it finished");
    }
    {
        SpriteAnimationComponent sprite = sheet(4, 1, 12.0f);
        SpriteEvents::Advance(sprite, kTick, step); // 1/60 s is less than one cell at 12 fps
        CHECK_MSG(step.entered.empty() && !step.finished && step.after.frame == 0, "a tick shorter than a cell enters nothing");
        sprite.playing = false;
        SpriteEvents::Advance(sprite, 5.0f, step);
        CHECK_MSG(step.entered.empty() && !step.finished && step.after.frame == 0, "a stopped flipbook enters nothing, however long the step");
    }
    {
        SpriteAnimationComponent still = sheet(4, 4, 12.0f);
        still.frameCount = 1;
        SpriteEvents::Advance(still, 5.0f, step);
        CHECK_MSG(step.entered.empty() && !step.finished, "a single cell is a still");
    }
    // Over a long run the cells entered are one more than the last, every time, round the loop.
    SpriteAnimationComponent sprite = sheet(5, 1, 24.0f);
    uint32_t last = sprite.frame;
    bool consecutive = true;
    size_t entered = 0;
    for (int tick = 0; tick < 600; ++tick) {
        SpriteEvents::Advance(sprite, kTick, step);
        for (const uint32_t cell : step.entered) {
            consecutive = consecutive && cell == (last + 1) % 5;
            last = cell;
            ++entered;
        }
        sprite = step.after;
    }
    CHECK_MSG(consecutive, "every cell entered is the one after the last");
    CHECK_MSG(entered >= 235 && entered <= 245, "ten seconds at 24 fps enters about 240 cells: " + std::to_string(entered));
}

static void testAnEventFiresWhenItsCellIsEnteredAndNotWhenTheRunBegins() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 60.0f)); // a cell a tick
    registry.emplace<SpriteEventsComponent>(entity, track({{0, "restart"}, {2, "step"}, {2, "dust"}, {3, "land"}}));
    std::vector<std::string> fired;
    std::vector<uint32_t> ticksFired;
    for (int tick = 1; tick <= 9; ++tick) {
        SpriteEvents::Collect(registry, kTick);
        SpriteAnimationSystem::Update(registry, kTick);
        const AnimationEvents* events = FindAnimationEvents(registry);
        CHECK_MSG(events != nullptr, "the registry has its lists once a track exists");
        if (events == nullptr) return;
        for (const AnimationEvent& event : events->sprite) {
            CHECK_MSG(event.entity == entity && event.kind == AnimationEvent::SpriteFrame && event.nameId == EventQueue::NameId(event.name), "an event names its entity, its kind and its name's id");
            fired.push_back(event.name + "@" + std::to_string(event.frame));
            ticksFired.push_back(static_cast<uint32_t>(tick));
        }
    }
    // Cells entered per tick: tick 1 -> 1, 2 -> 2, 3 -> 3, 4 -> 0, 5 -> 1, 6 -> 2, 7 -> 3, 8 -> 0, 9 -> 1.
    const std::vector<std::string> expect = {"step@2", "dust@2", "land@3", "restart@0", "step@2", "dust@2", "land@3", "restart@0"};
    const std::vector<uint32_t> expectTicks = {2, 2, 3, 4, 6, 6, 7, 8};
    CHECK_MSG(fired == expect, "events fire in the tick their cell was entered, in list order within a cell, and cell 0's on coming round and not at the start");
    CHECK_MSG(ticksFired == expectTicks, "at the ticks the flipbook crossed them");
}

static void testTheListIsThisTicksAndAHeldTickHasNone() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 60.0f));
    registry.emplace<SpriteEventsComponent>(entity, track({{1, "a"}}));
    SpriteEvents::Collect(registry, kTick);
    SpriteAnimationSystem::Update(registry, kTick);
    CHECK_MSG(spriteList(registry).size() == 1, "tick one entered cell 1");
    SpriteEvents::Collect(registry, kTick);
    SpriteAnimationSystem::Update(registry, kTick);
    CHECK_MSG(spriteList(registry).empty(), "tick two did not: the list is this tick's, not the last one's as well");
    // A tick that did not run the sprites clears what the one before left.
    SpriteEvents::Collect(registry, kTick);
    SpriteAnimationSystem::Update(registry, kTick);
    SpriteEvents::Collect(registry, kTick);
    SpriteAnimationSystem::Update(registry, kTick);
    SpriteEvents::Collect(registry, kTick); // enters cell 1 again
    CHECK_MSG(spriteList(registry).size() == 1, "(it comes round)");
    SpriteEvents::Clear(registry);
    CHECK_MSG(spriteList(registry).empty(), "Clear, the held tick's call, empties the list");
}

static void testAFinishedRunIsReportedOnceAndAlsoReadsAsFinished() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity, sheet(3, 1, 60.0f));
    sprite.loop = false;
    registry.emplace<SpriteEventsComponent>(entity); // a track with no keys still reports the end
    int finishedEntries = 0;
    uint32_t finishedTick = 0;
    for (uint32_t tick = 1; tick <= 8; ++tick) {
        SpriteEvents::Collect(registry, kTick);
        SpriteAnimationSystem::Update(registry, kTick);
        for (const AnimationEvent& event : spriteList(registry)) {
            if (event.kind == AnimationEvent::SpriteFinished) {
                ++finishedEntries;
                finishedTick = tick;
                CHECK_MSG(event.entity == entity && event.frame == 2 && event.name.empty() && event.nameId == 0, "the finished entry names the entity and the last cell and no event name");
            }
        }
        CHECK_MSG(SpriteEvents::IsFinished(registry.get<SpriteAnimationComponent>(entity)) == (tick >= 3), "the stateless read is true from the tick the run stops on");
    }
    CHECK_MSG(finishedEntries == 1 && finishedTick == 3, "the entry is made once, on the tick the run stopped on its last cell (it shows it for one period first): " + std::to_string(finishedTick));

    SpriteAnimationComponent looping = sheet(3, 1, 60.0f);
    looping.frame = 2;
    looping.playing = false;
    CHECK_MSG(!SpriteEvents::IsFinished(looping), "a looping run that is paused on its last cell is not finished");
    looping.loop = false;
    CHECK_MSG(SpriteEvents::IsFinished(looping), "a non-looping one stopped there is");
    looping.playing = true;
    CHECK_MSG(!SpriteEvents::IsFinished(looping), "unless it is playing");
    SpriteAnimationComponent one = sheet(1, 1, 60.0f);
    one.loop = false;
    one.playing = false;
    CHECK_MSG(!SpriteEvents::IsFinished(one), "a single cell is a still, not a finished run");
}

static void testNoTrackNoListAndASwitchedOffSpriteSaysNothing() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 60.0f));
    SpriteEvents::Collect(registry, kTick);
    CHECK_MSG(FindAnimationEvents(registry) == nullptr, "an engine with no event track makes no list at all");
    SpriteEvents::Clear(registry);
    CHECK_MSG(FindAnimationEvents(registry) == nullptr, "and Clear does not make one");

    registry.emplace<SpriteEventsComponent>(entity, track({{1, "a"}, {2, "b"}}));
    Activation::SetActive(registry, entity, false);
    for (int tick = 0; tick < 4; ++tick) {
        SpriteEvents::Collect(registry, kTick);
        SpriteAnimationSystem::Update(registry, kTick);
    }
    CHECK_MSG(FindAnimationEvents(registry) != nullptr && spriteList(registry).empty() && registry.get<SpriteAnimationComponent>(entity).frame == 0,
              "a switched-off flipbook neither advances nor reports");
    Activation::SetActive(registry, entity, true);
    SpriteEvents::Collect(registry, kTick);
    CHECK_MSG(spriteList(registry).size() == 1, "and resumes where it was");
}

static void testCollectingLeavesTheFlipbookAloneAndTheHashBlind() {
    // The constraint that matters most to a game that has flipbooks and no events: running the pass first changes nothing
    // about what Update then does, tick after tick, and an authored track is not state (it is authored: the hash ignores it).
    entt::registry plain;
    entt::registry tracked;
    for (entt::registry* registry : {&plain, &tracked}) {
        for (int i = 0; i < 6; ++i) {
            const auto entity = registry->create();
            auto& sprite = registry->emplace<SpriteAnimationComponent>(entity, sheet(4, 2, 7.0f + 5.0f * static_cast<float>(i)));
            sprite.loop = i % 2 == 0;
            sprite.frameCount = static_cast<uint32_t>(3 + i);
        }
    }
    for (const auto entity : tracked.view<SpriteAnimationComponent>()) tracked.emplace<SpriteEventsComponent>(entity, track({{1, "one"}, {2, "two"}}));
    const uint64_t hashBefore = StateHash::Compute(plain);
    const uint64_t hashTrackedBefore = StateHash::Compute(tracked);
    CHECK_MSG(hashBefore == hashTrackedBefore, "an authored event track is not state: two worlds that differ only in their tracks hash alike");
    bool same = true;
    for (int tick = 0; tick < 600 && same; ++tick) {
        SpriteAnimationSystem::Update(plain, kTick);
        SpriteEvents::Collect(tracked, kTick);
        SpriteAnimationSystem::Update(tracked, kTick);
        same = StateHash::Compute(plain) == StateHash::Compute(tracked);
    }
    CHECK_MSG(same, "six flipbooks of different rates and run lengths hash alike for ten seconds with the pass running first as without it");
}

static void testEventsFollowFromTheHashedStateAloneSoAReplayFromACheckpointMakesThem() {
    // What a replay (or a game loaded from a checkpoint) has of a flipbook is the three fields the hash holds: its frame, its
    // carried time and whether it is playing. A world rebuilt from only those, partway through a run, must produce the very
    // events the original goes on to, tick for tick - events that depended on anything else would be unreproducible.
    auto build = [](entt::registry& registry, uint32_t frame, float elapsed, bool playing) {
        const auto entity = registry.create();
        auto& sprite = registry.emplace<SpriteAnimationComponent>(entity, sheet(6, 1, 14.0f));
        sprite.frameCount = 5;
        sprite.loop = false;
        sprite.frame = frame;
        sprite.elapsed = elapsed;
        sprite.playing = playing;
        registry.emplace<SpriteEventsComponent>(entity, track({{1, "a"}, {2, "b"}, {4, "c"}}));
        return entity;
    };
    auto names = [](const entt::registry& registry) {
        std::string joined;
        for (const AnimationEvent& event : spriteList(registry)) joined += (event.kind == AnimationEvent::SpriteFinished ? std::string("END") : event.name) + ",";
        return joined;
    };
    entt::registry original;
    const auto first = build(original, 0, 0.0f, true);
    for (int tick = 0; tick < 12; ++tick) {
        SpriteEvents::Collect(original, kTick);
        SpriteAnimationSystem::Update(original, kTick);
    }
    const SpriteAnimationComponent& at = original.get<SpriteAnimationComponent>(first);
    entt::registry rebuilt;
    build(rebuilt, at.frame, at.elapsed, at.playing);
    std::string fromOriginal;
    std::string fromRebuilt;
    for (int tick = 0; tick < 40; ++tick) {
        SpriteEvents::Collect(original, kTick);
        SpriteAnimationSystem::Update(original, kTick);
        SpriteEvents::Collect(rebuilt, kTick);
        SpriteAnimationSystem::Update(rebuilt, kTick);
        fromOriginal += std::to_string(tick) + ":" + names(original) + ";";
        fromRebuilt += std::to_string(tick) + ":" + names(rebuilt) + ";";
    }
    CHECK_MSG(fromOriginal == fromRebuilt, "the events from tick 12 on are the same from the original run and from a world rebuilt from the three hashed fields:\n  " + fromOriginal + "\n  " + fromRebuilt);
    CHECK_MSG(fromOriginal.find("c,") != std::string::npos && fromOriginal.find("END") != std::string::npos, "and the run really reached its last cell and its end in that window");
}

static void testTheListIsCappedAndCountsWhatItDropped() {
    entt::registry registry;
    for (int i = 0; i < 100; ++i) {
        const auto entity = registry.create();
        registry.emplace<SpriteAnimationComponent>(entity, sheet(2, 1, 60.0f));
        SpriteEventsComponent keys;
        for (int k = 0; k < 64; ++k) keys.events.push_back({1, "spam"});
        registry.emplace<SpriteEventsComponent>(entity, std::move(keys));
    }
    SpriteEvents::Collect(registry, kTick); // each of 100 sprites enters cell 1: 6,400 entries asked for
    const AnimationEvents* events = FindAnimationEvents(registry);
    CHECK_MSG(events != nullptr && events->sprite.size() == kMaxEventsPerList, "the list holds at most " + std::to_string(kMaxEventsPerList));
    CHECK_MSG(events != nullptr && events->dropped == 6400u - kMaxEventsPerList, "and counts the rest: " + std::to_string(events != nullptr ? events->dropped : 0u));
}

static void testTheEventTrackRoundTripsAndABadOneIsDropped() {
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity, "Walker");
    source.emplace<TransformComponent>(entity);
    source.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 12.0f));
    source.emplace<SpriteEventsComponent>(entity, track({{1, "step"}, {3, "step"}, {3, "say \"hi\"\n"}, {0, "reset"}}));

    std::ostringstream out;
    out << "{\n";
    ComponentCodec::Write(source, entity, out, "  ");
    out << "}\n";
    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse(out.str(), node, error), "the written track is valid JSON: " + error);
    entt::registry loaded;
    const auto restored = loaded.create();
    ComponentCodec::Read(loaded, restored, node);
    CHECK_MSG(loaded.all_of<SpriteEventsComponent>(restored), "the track came back");
    if (!loaded.all_of<SpriteEventsComponent>(restored)) return;
    const auto& back = loaded.get<SpriteEventsComponent>(restored).events;
    CHECK_MSG(back.size() == 4 && back[0].frame == 1 && back[0].name == "step" && back[2].frame == 3 && back[2].name == "say \"hi\"\n" && back[3].name == "reset",
              "keys, frames and names round-trip in the order they were authored, escapes included");

    // A sprite with no track writes no key at all: a scene written before this is byte for byte what it was.
    entt::registry bare;
    const auto flat = bare.create();
    bare.emplace<TransformComponent>(flat);
    bare.emplace<SpriteAnimationComponent>(flat, sheet(4, 1, 12.0f));
    std::ostringstream flatOut;
    ComponentCodec::Write(bare, flat, flatOut, "  ");
    CHECK_MSG(flatOut.str().find("SpriteEvents") == std::string::npos, "an entity with no track writes no SpriteEvents key");
    bare.emplace<SpriteEventsComponent>(flat);
    std::ostringstream emptyOut;
    ComponentCodec::Write(bare, flat, emptyOut, "  ");
    CHECK_MSG(emptyOut.str() == flatOut.str(), "and nor does an entity whose track is empty: byte identical");

    // Hostile input: not a list, entries that are not objects, with no name, with a number for a name, and too many.
    for (const char* text : {"{\"SpriteEvents\": 7}", "{\"SpriteEvents\": [1, \"x\", null, {}, {\"Frame\": 1}, {\"Frame\": 1, \"Name\": 5}, {\"Frame\": 1, \"Name\": \"\"}]}"}) {
        Json::Value hostile;
        CHECK_MSG(Json::Parse(text, hostile, error), "the hostile text parses: " + error);
        entt::registry registry;
        const auto e = registry.create();
        registry.emplace<SpriteEventsComponent>(e, track({{9, "kept?"}}));
        ComponentCodec::Read(registry, e, hostile);
        CHECK_MSG(!registry.all_of<SpriteEventsComponent>(e), std::string("nothing usable in ") + text + " leaves no component");
    }
    std::string many = "{\"SpriteEvents\": [";
    for (size_t i = 0; i < kMaxSpriteEventKeys + 20; ++i) many += std::string(i ? "," : "") + "{\"Frame\": " + std::to_string(i) + ", \"Name\": \"k\"}";
    many += "]}";
    Json::Value big;
    CHECK_MSG(Json::Parse(many, big, error), "a long track parses");
    entt::registry registry;
    const auto e = registry.create();
    ComponentCodec::Read(registry, e, big);
    CHECK_MSG(registry.all_of<SpriteEventsComponent>(e) && registry.get<SpriteEventsComponent>(e).events.size() == kMaxSpriteEventKeys, "the reader keeps at most " + std::to_string(kMaxSpriteEventKeys) + " keys");
}

// --- what the mutation pass found alive (S18 closing) -------------------------------------------------------------------
//
// The seams the dense comparison above does not reach: the budget's own boundary, a still that was left on another cell, a track removed with its events still listed, and
// the count of a step the budget cut short. Each was planted and not seen (docs/planning/2026-12-18-s18-mutants/).

static void testTheStepBudgetIsTheNumberAdvanceHasToTheStep() {
    // 1024 steps of 1/64 s exactly (all of them dyadic): the whole budget and not one past it. The copy takes every one, enters 1024 cells and ends where Advance ends.
    SpriteEvents::Step step;
    SpriteAnimationComponent run = sheet(2, 2, 64.0f);
    SpriteEvents::Advance(run, 16.0f, step);
    CHECK_MSG(!step.truncated, "1024 steps is the budget and not past it");
    CHECK_MSG(step.entered.size() == 1024u, "every step enters a cell: " + std::to_string(step.entered.size()));
    SpriteAnimationComponent real = run;
    SpriteAnimationSystem::Advance(real, 16.0f);
    CHECK_MSG(step.after.frame == real.frame && sameBits(step.after.elapsed, real.elapsed) && step.after.playing == real.playing, "and ends where Advance ends");

    // One step more is past it: the copy stops at the budget and says so, with 1024 cells entered.
    SpriteEvents::Advance(run, 16.0f + 1.0f / 64.0f, step);
    CHECK_MSG(step.truncated, "1025 steps is past the budget");
    CHECK_MSG(step.entered.size() == 1024u, "after exactly 1024 entered cells: " + std::to_string(step.entered.size()));
}

static void testAStillIsOnItsFirstCellWhateverItWasLeftOn() {
    // A one-cell run that was left on another cell (a scene can say so) is put back on cell 0 by Advance, and the copy says the same.
    SpriteAnimationComponent still = sheet(1, 1, 60.0f);
    still.frame = 3;
    SpriteAnimationComponent real = still;
    SpriteAnimationSystem::Advance(real, kTick);
    SpriteEvents::Step step;
    SpriteEvents::Advance(still, kTick, step);
    CHECK_MSG(real.frame == 0u, "Advance puts a still on cell 0");
    CHECK_MSG(step.after.frame == 0u && step.entered.empty() && !step.finished && !step.truncated, "and so does the copy, entering nothing");
}

static void testTheCopyKeepsNoFlagFromTheRunBeforeAndGivesUpWhereAdvanceDoes() {
    // One Step is reused for every sprite of a pass: the flag a budget cut raised for one is not the next one's.
    entt::registry registry;
    for (int i = 0; i < 2; ++i) {
        const auto slow = registry.create();
        registry.emplace<SpriteAnimationComponent>(slow, sheet(2, 1, 0.5f));
        registry.emplace<SpriteEventsComponent>(slow, track({{1, "x"}}));
        const auto fast = registry.create();
        registry.emplace<SpriteAnimationComponent>(fast, sheet(2, 1, 64.0f));
        registry.emplace<SpriteEventsComponent>(fast, track({{1, "x"}}));
    }
    SpriteEvents::Collect(registry, 17.0f); // 8 steps for a slow one, 1088 for a fast one, whichever the pass meets first
    const AnimationEvents* events = FindAnimationEvents(registry);
    CHECK_MSG(events != nullptr && events->dropped == 2u, "two fast sprites were cut and two slow ones were not: " + std::to_string(events != nullptr ? events->dropped : 99u));
    CHECK_MSG(events != nullptr && events->sprite.size() == 2u * 512u + 2u * 4u, "and every sprite's own events are listed: " + std::to_string(events != nullptr ? events->sprite.size() : 0u));

    // A run with no cells (a first frame past its own grid) and one whose period is no number do nothing, as in Advance.
    SpriteEvents::Step step;
    SpriteAnimationComponent none = sheet(0, 0, 60.0f);
    none.frame = 2;
    SpriteAnimationComponent realNone = none;
    SpriteAnimationSystem::Advance(realNone, kTick);
    SpriteEvents::Advance(none, kTick, step);
    CHECK_MSG(step.after.frame == realNone.frame && sameBits(step.after.elapsed, realNone.elapsed) && step.entered.empty() && !step.finished && !step.truncated, "a run of no cells enters nothing and keeps its time");
    for (const float rate : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        SpriteAnimationComponent odd = sheet(4, 4, rate);
        SpriteAnimationComponent realOdd = odd;
        SpriteAnimationSystem::Advance(realOdd, kTick);
        SpriteEvents::Advance(odd, kTick, step);
        CHECK_MSG(step.after.frame == realOdd.frame && sameBits(step.after.elapsed, realOdd.elapsed) && step.entered.empty() && !step.truncated,
                  "a period that is not a positive number has no cell to cross, here as in Advance (rate " + std::to_string(rate) + ")");
    }
}

static void testRemovingTheLastTrackEmptiesTheListAndABudgetCutIsCounted() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 60.0f));
    registry.emplace<SpriteEventsComponent>(entity, track({{1, "a"}}));
    SpriteEvents::Collect(registry, kTick);
    CHECK_MSG(spriteList(registry).size() == 1, "the track made an event");
    registry.remove<SpriteEventsComponent>(entity);
    SpriteEvents::Collect(registry, kTick);
    CHECK_MSG(FindAnimationEvents(registry) != nullptr && spriteList(registry).empty(), "with the last track gone the list is empty and not what it was");

    // A step the budget cut short is counted as one drop, whatever the list held: a loop of two cells at 64 a second over 17 seconds is 1088 steps.
    entt::registry hitch;
    const auto sprite = hitch.create();
    hitch.emplace<SpriteAnimationComponent>(sprite, sheet(2, 1, 64.0f));
    hitch.emplace<SpriteEventsComponent>(sprite, track({{1, "x"}}));
    SpriteEvents::Collect(hitch, 17.0f);
    const AnimationEvents* events = FindAnimationEvents(hitch);
    CHECK_MSG(events != nullptr && events->dropped == 1u, "a budget cut is counted once: " + std::to_string(events != nullptr ? events->dropped : 99u));
    CHECK_MSG(events != nullptr && events->sprite.size() == 512u, "the events of the 1024 steps that were taken are listed: " + std::to_string(events != nullptr ? events->sprite.size() : 0u));
}

// REVIEW PASS (S18): the list is walked in EnTT's view order, which is a property of how components were added and removed and not of the world. A script that acts on the
// n'th event (or draws a number for each) would act on another one in a world that holds the same entities made in another order: a scene read from a file in the order the
// file wrote them is not the live registry it was saved from (the same argument as ScriptEngine::Update's held write-back and S2's EntityIds::Before). The list is in the
// entities' stable id order, and one entity's own events in the order they fired.
static void testAnEntitysManyEventsKeepTheOrderTheyFiredInWhateverTheSortDoesWithEqualOnes() {
    // The sort keys on the ENTITY, so all of one entity's events compare equal and only a stable sort leaves them in the order they fired. Under about
    // sixteen elements std::sort is an insertion sort, which is stable by accident, so the first case (two events each) cannot tell the two apart: twenty
    // keys on one cell, on three entities made in different orders, can (the review pass's `r1-sprite-sort-unstable` mutant lived until this case).
    const std::vector<std::vector<int>> orders = {{0, 1, 2}, {2, 0, 1}, {1, 2, 0}};
    std::string expected;
    for (int id = 1; id <= 3; ++id) {
        for (int k = 0; k < 20; ++k) expected += std::to_string(id) + "k" + std::to_string(k) + ",";
    }
    for (const auto& order : orders) {
        entt::registry registry;
        EntityIds::Attach(registry);
        for (const int which : order) {
            const auto entity = registry.create();
            CHECK(EntityIds::AssignExact(registry, entity, static_cast<EntityIds::Id>(which + 1)));
            auto& sprite = registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 4.0f));
            sprite.frameCount = 4;
            sprite.loop = false;
            SpriteEventsComponent keys;
            for (int k = 0; k < 20; ++k) keys.events.push_back({1, "k" + std::to_string(k)});
            registry.emplace<SpriteEventsComponent>(entity, std::move(keys));
        }
        SpriteEvents::Collect(registry, 0.25f);
        std::string picture;
        for (const AnimationEvent& event : spriteList(registry)) picture += std::to_string(EntityIds::Of(registry, event.entity)) + event.name + ",";
        CHECK_MSG(picture == expected, "sixty events, each entity's twenty in the order they fired: " + picture);
    }
}

static void testTheListIsInTheOrderOfTheEntitiesIdsWhateverOrderTheyWereMadeIn() {
    // Three flipbooks, ids 1 to 3, each with its own events that fire on the same step; built in each of the six orders.
    const std::vector<std::vector<int>> orders = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    std::vector<std::string> pictures;
    for (const auto& order : orders) {
        entt::registry registry;
        EntityIds::Attach(registry);
        for (const int which : order) {
            const auto entity = registry.create();
            CHECK_MSG(EntityIds::AssignExact(registry, entity, static_cast<EntityIds::Id>(which + 1)), "the entity takes the id the test gives it");
            auto& sprite = registry.emplace<SpriteAnimationComponent>(entity, sheet(4, 1, 4.0f));
            sprite.frameCount = 4;
            sprite.loop = false;
            const std::string tag = std::to_string(which + 1);
            registry.emplace<SpriteEventsComponent>(entity, track({{1, ("a" + tag).c_str()}, {1, ("b" + tag).c_str()}}));
        }
        SpriteEvents::Collect(registry, 0.25f);   // one cell a step: every flipbook enters cell 1
        std::string picture;
        for (const AnimationEvent& event : spriteList(registry)) picture += EntityIds::Of(registry, event.entity) == EntityIds::kNone ? "?" : std::to_string(EntityIds::Of(registry, event.entity)) + event.name + ",";
        pictures.push_back(picture);
    }
    CHECK_MSG(pictures[0] == "1a1,1b1,2a2,2b2,3a3,3b3,", "entities in the order of their ids, each one's events in the order they fired: " + pictures[0]);
    for (size_t i = 1; i < pictures.size(); ++i) CHECK_MSG(pictures[i] == pictures[0], "creation order " + std::to_string(i) + " lists them as order 0 does: " + pictures[i] + " against " + pictures[0]);

    // An entity with no id comes after every one that has, and two of them are told apart by their handle, which is all there is of them.
    entt::registry mixed;
    EntityIds::Attach(mixed);
    const auto bare = mixed.create();
    mixed.emplace<SpriteAnimationComponent>(bare, sheet(4, 1, 4.0f)).frameCount = 4;
    mixed.emplace<SpriteEventsComponent>(bare, track({{1, "bare"}}));
    const auto numbered = mixed.create();
    EntityIds::AssignExact(mixed, numbered, 9);
    mixed.emplace<SpriteAnimationComponent>(numbered, sheet(4, 1, 4.0f)).frameCount = 4;
    mixed.emplace<SpriteEventsComponent>(numbered, track({{1, "numbered"}}));
    SpriteEvents::Collect(mixed, 0.25f);
    CHECK_MSG(spriteList(mixed).size() == 2 && spriteList(mixed)[0].name == "numbered" && spriteList(mixed)[1].name == "bare", "an entity with an id is listed before one with none");
}

static void runTests() {
    testTheFirstCellIsTheTopLeftCornerScaledToTheGrid();
    testCellsRunAcrossBeforeTheyRunDown();
    testARowIsCountedFromTheTop();
    testANonSquareGridScalesEachAxisByItsOwnCount();
    testACellPastTheEndWrapsRatherThanLeavingTheSheet();
    testADegenerateGridIsTheWholeTexture();

    testAFrameLastsExactlyAsLongAsTheRateSays();
    testOneLongTickCrossesEveryFrameItShould();
    testALoopingAnimationComesBackToItsFirstFrame();
    testAOneShotStopsOnItsLastFrameRatherThanItsFirst();
    testAPausedFlipbookDoesNotMove();
    testASingleCellAnimationDoesNotSpin();
    testAZeroRateHoldsStillRatherThanDividingByIt();
    testEveryRateAFlipbookCanHaveAdvancesAsItAlwaysDid();
    testAGridPastThirtyTwoBitsDoesNotWrapItsCellCount();
    testASheetTooBigToCountStillResolvesItsFrames();
    testARateOfInfinityDoesNotHangTheTick();
    testAVeryFastRateCrossesItsFramesInOneBoundedStep();
    testFrameCountZeroMeansEveryCellFromTheFirst();
    testASecondAnimationInTheSameSheetPlaysItsOwnCells();

    testTheSystemWritesTheMaterialItAnimates();
    testAPausedSpriteStillSaysWhichCellItIsShowing();
    testASpriteWithNoMaterialIsSkippedRatherThanCrashing();
    testTheCellIsWrittenWithNoTickAtAll();
    testApplyIsAWriteAndNotAClock();
    testASpriteWithNoMaterialYetStillKeepsTime();

    testTheStateHashSeesWhichFrameASpriteIsOn();
    testTheStateHashSeesTheAccumulatorAndTheStopToo();
    testAuthoredFieldsAreNotHashed();

    testTheAnimationSurvivesARoundTrip();
    testASceneWrittenBeforeThisExistedLoadsAsAStill();

    testTheEventStepEndsWhereAdvanceEndsForEveryRateAndRunToTheBit();
    testTheCellsAStepEntersAreTheArithmeticOfTheRun();
    testAnEventFiresWhenItsCellIsEnteredAndNotWhenTheRunBegins();
    testTheListIsThisTicksAndAHeldTickHasNone();
    testAFinishedRunIsReportedOnceAndAlsoReadsAsFinished();
    testNoTrackNoListAndASwitchedOffSpriteSaysNothing();
    testCollectingLeavesTheFlipbookAloneAndTheHashBlind();
    testEventsFollowFromTheHashedStateAloneSoAReplayFromACheckpointMakesThem();
    testTheListIsCappedAndCountsWhatItDropped();
    testTheListIsInTheOrderOfTheEntitiesIdsWhateverOrderTheyWereMadeIn();
    testAnEntitysManyEventsKeepTheOrderTheyFiredInWhateverTheSortDoesWithEqualOnes();
    testTheEventTrackRoundTripsAndABadOneIsDropped();

    testTheStepBudgetIsTheNumberAdvanceHasToTheStep();
    testAStillIsOnItsFirstCellWhateverItWasLeftOn();
    testTheCopyKeepsNoFlagFromTheRunBeforeAndGivesUpWhereAdvanceDoes();
    testRemovingTheLastTrackEmptiesTheListAndABudgetCutIsCounted();
}

TEST_MAIN("test_sprite", 203)
