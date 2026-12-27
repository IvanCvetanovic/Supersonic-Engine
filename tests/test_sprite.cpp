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

#include "core/Activation.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/ModelLoader.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StateHash.hpp"
#include "core/TilemapSystem.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>
#include "core/SceneSerializer.hpp"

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

// --- S15: the world nine-slice -------------------------------------------------
//
// The geometry is pure (Bake), so most of this is hand-computed numbers: a 32x32 texture with an 8 pixel border at 16 pixels to the unit has a corner of half a
// unit, and a box of 4 x 2 about its middle has its cut lines at x = -2, -1.5, 1.5, 2 and y = 1, 0.5, -0.5, -1 (y up), u = 0, 0.25, 0.75, 1 and v = 0, 0.25, 0.75, 1
// (v zero along the TOP of the image).

namespace {

NineSliceComponent frame(float w, float h, float border = 8.0f) {
    NineSliceComponent slice;
    slice.size = {w, h};
    slice.border = {border, border, border, border};
    slice.pixelsPerUnit = 16.0f;
    slice.pivot = {0.5f, 0.5f};
    return slice;
}

// One patch of a baked mesh, by its place in the picture: row 0 is the top. The vertices are in GenerateQuad's order, BL BR TR TL.
struct Patch {
    glm::vec3 bl, br, tr, tl;
    glm::vec2 uvBl, uvBr, uvTr, uvTl;
};

Patch patchAt(const MeshData& mesh, size_t index) {
    Patch patch{};
    if ((index + 1) * 4 > mesh.vertices.size()) return patch;
    const auto* v = &mesh.vertices[index * 4];
    patch.bl = v[0].pos; patch.br = v[1].pos; patch.tr = v[2].pos; patch.tl = v[3].pos;
    patch.uvBl = v[0].texCoord; patch.uvBr = v[1].texCoord; patch.uvTr = v[2].texCoord; patch.uvTl = v[3].texCoord;
    return patch;
}

// Never indexes past the end: a bake that returned nothing leaves an empty mesh, and a test that then read vertex 0 would crash instead of failing on its own message.
Vertex vertexAt(const MeshData& mesh, size_t index) { return index < mesh.vertices.size() ? mesh.vertices[index] : Vertex{}; }
uint32_t indexAt(const MeshData& mesh, size_t index) { return index < mesh.indices.size() ? mesh.indices[index] : 0xFFFFFFFFu; }

bool vec3Near(const glm::vec3& a, const glm::vec3& b) {
    return test::nearly(a.x, b.x, 1e-5f) && test::nearly(a.y, b.y, 1e-5f) && test::nearly(a.z, b.z, 1e-5f);
}
bool vec2Near(const glm::vec2& a, const glm::vec2& b) {
    return test::nearly(a.x, b.x, 1e-5f) && test::nearly(a.y, b.y, 1e-5f);
}

bool allFinite(const MeshData& mesh) {
    for (const auto& v : mesh.vertices) {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z) ||
            !std::isfinite(v.texCoord.x) || !std::isfinite(v.texCoord.y)) return false;
    }
    return true;
}

} // namespace

// S15, tiled: the same box with the edges and the middle repeated.
static void testATiledNineSliceRepeatsItsMiddle() {
    NineSliceComponent slice = frame(4.0f, 2.0f);   // 32x32 picture, 8 of border, 16 pixels a unit: a corner is half a unit, the middle tile 1 by 1
    MeshData plain;
    CHECK(NineSliceSystem::Bake(slice, 32, 32, plain));
    const uint64_t before = NineSliceSystem::ContentHash(slice, 32, 32);
    slice.tiled = true;
    CHECK(NineSliceSystem::ContentHash(slice, 32, 32) != before);
    MeshData mesh;
    NineSliceSystem::BakeReport report;
    CHECK(NineSliceSystem::Bake(slice, 32, 32, mesh, &report));
    CHECK_MSG(report.patches == 4 + 3 + 3 + 1 + 1 + 3 && !report.stretched && !report.tileCapped, "three tiles across and one down");
    CHECK(mesh.vertices.size() == report.patches * 4 && mesh.indices.size() == report.patches * 6);
    CHECK(vec3Near(mesh.boundsMin, plain.boundsMin) && vec3Near(mesh.boundsMax, plain.boundsMax));
    for (const Vertex& v : mesh.vertices) {
        // Every cut is on a border line of the picture or at its edge: the box is a whole number of tiles.
        CHECK(test::nearly(std::fmod(v.texCoord.x, 0.25f), 0.0f, 1e-5f) && test::nearly(std::fmod(v.texCoord.y, 0.25f), 0.0f, 1e-5f));
    }

    // No border: the whole picture, repeated. A 32-pixel picture at 16 a unit is 2 by 2 units.
    NineSliceComponent ground = frame(5.0f, 2.0f, 0.0f);
    ground.tiled = true;
    CHECK(NineSliceSystem::Bake(ground, 32, 32, mesh, &report));
    CHECK(report.patches == 3 && !report.stretched);
    CHECK_MSG(vec2Near(patchAt(mesh, 2).uvBr, glm::vec2(0.5f, 1.0f)), "the third tile is half a picture");

    // Too many tiles is the stretched frame, and says so.
    NineSliceComponent huge = frame(100000.0f, 100000.0f);
    huge.tiled = true;
    CHECK(NineSliceSystem::Bake(huge, 32, 32, mesh, &report));
    CHECK(report.patches == 9 && report.tileCapped);

    // Saved only when set, and read back.
    entt::registry registry;
    const entt::entity e = registry.create();
    registry.emplace<NineSliceComponent>(e, frame(4.0f, 2.0f));
    const std::string without = SceneSerializer::SerializeToString(registry);
    CHECK(without.find("\"Tiled\"") == std::string::npos);
    registry.get<NineSliceComponent>(e).tiled = true;
    const std::string with = SceneSerializer::SerializeToString(registry);
    CHECK(with.find("\"Tiled\": true") != std::string::npos);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, with).ok);
    for (auto [entity, read] : loaded.view<NineSliceComponent>().each()) CHECK(read.tiled);
    CHECK(loaded.view<NineSliceComponent>().size() == 1);
}

static void testANineSliceBakesNinePatchesAtHandComputedPlaces() {
    MeshData mesh;
    NineSliceSystem::BakeReport report;
    CHECK_MSG(NineSliceSystem::Bake(frame(4.0f, 2.0f), 32, 32, mesh, &report), "a box with room for its corners bakes");
    CHECK_MSG(report.patches == 9 && !report.stretched, "nine patches, none of them a fallback");
    CHECK_MSG(mesh.vertices.size() == 36 && mesh.indices.size() == 54, "four vertices and six indices a patch");

    const Patch topLeft = patchAt(mesh, 0);
    CHECK_MSG(vec3Near(topLeft.bl, {-2.0f, 0.5f, 0.0f}) && vec3Near(topLeft.br, {-1.5f, 0.5f, 0.0f}) &&
                  vec3Near(topLeft.tr, {-1.5f, 1.0f, 0.0f}) && vec3Near(topLeft.tl, {-2.0f, 1.0f, 0.0f}),
              "the top-left corner is half a unit square in the top-left of the box, y up");
    CHECK_MSG(vec2Near(topLeft.uvBl, {0.0f, 0.25f}) && vec2Near(topLeft.uvBr, {0.25f, 0.25f}) &&
                  vec2Near(topLeft.uvTr, {0.25f, 0.0f}) && vec2Near(topLeft.uvTl, {0.0f, 0.0f}),
              "and it shows the top-left 8 x 8 pixels of the image (v zero along the top)");

    const Patch centre = patchAt(mesh, 4);
    CHECK_MSG(vec3Near(centre.bl, {-1.5f, -0.5f, 0.0f}) && vec3Near(centre.tr, {1.5f, 0.5f, 0.0f}),
              "the middle is what is left between the corners");
    CHECK_MSG(vec2Near(centre.uvBl, {0.25f, 0.75f}) && vec2Near(centre.uvTr, {0.75f, 0.25f}),
              "and shows the middle of the image");

    const Patch bottomRight = patchAt(mesh, 8);
    CHECK_MSG(vec3Near(bottomRight.bl, {1.5f, -1.0f, 0.0f}) && vec3Near(bottomRight.tr, {2.0f, -0.5f, 0.0f}),
              "the bottom-right corner is in the bottom-right");
    CHECK_MSG(vec2Near(bottomRight.uvBl, {0.75f, 1.0f}) && vec2Near(bottomRight.uvTr, {1.0f, 0.75f}),
              "and shows the bottom-right of the image");

    const Patch topEdge = patchAt(mesh, 1);
    CHECK_MSG(vec3Near(topEdge.bl, {-1.5f, 0.5f, 0.0f}) && vec3Near(topEdge.tr, {1.5f, 1.0f, 0.0f}),
              "the top edge runs between the two top corners");

    bool upright = true, white = true;
    for (const auto& v : mesh.vertices) {
        upright = upright && v.normal == glm::vec3(0.0f, 0.0f, 1.0f);
        white = white && v.color == glm::vec3(1.0f);
    }
    CHECK_MSG(upright && white, "every vertex faces +Z and is white, as the tilemap's are");

    CHECK_MSG(indexAt(mesh, 0) == 0 && indexAt(mesh, 1) == 1 && indexAt(mesh, 2) == 2 &&
                  indexAt(mesh, 3) == 2 && indexAt(mesh, 4) == 3 && indexAt(mesh, 5) == 0 &&
                  indexAt(mesh, 6) == 4 && indexAt(mesh, 53) == 32,
              "GenerateQuad's winding, four vertices on");
    CHECK_MSG(vec3Near(mesh.boundsMin, {-2.0f, -1.0f, 0.0f}) && vec3Near(mesh.boundsMax, {2.0f, 1.0f, 0.0f}),
              "the bounds are the box");
}

static void testTheCornersKeepTheirSizeWhateverTheBox() {
    const float boxes[][2] = {{2.0f, 2.0f}, {4.0f, 2.0f}, {10.0f, 3.5f}, {3.3f, 7.7f}, {1.25f, 40.0f}};
    int cornersRight = 0, middlesRight = 0;
    for (const auto& box : boxes) {
        MeshData mesh;
        CHECK(NineSliceSystem::Bake(frame(box[0], box[1]), 32, 32, mesh));
        const Patch corner = patchAt(mesh, 0);
        const Patch bottomRight = patchAt(mesh, 8);
        const Patch centre = patchAt(mesh, 4);
        if (test::nearly(corner.br.x - corner.bl.x, 0.5f, 1e-5f) && test::nearly(corner.tl.y - corner.bl.y, 0.5f, 1e-5f) &&
            test::nearly(bottomRight.br.x - bottomRight.bl.x, 0.5f, 1e-5f) &&
            test::nearly(bottomRight.tl.y - bottomRight.bl.y, 0.5f, 1e-5f)) ++cornersRight;
        if (test::nearly(centre.br.x - centre.bl.x, box[0] - 1.0f, 1e-4f) && test::nearly(centre.tl.y - centre.bl.y, box[1] - 1.0f, 1e-4f)) ++middlesRight;
    }
    CHECK_MSG(cornersRight == 5, "a corner is half a unit square in a box of every size: that is the point of the component");
    CHECK_MSG(middlesRight == 5, "and the middle takes up the difference");
}

static void testTheBorderIsInTexturePixelsAndTheScaleIsPixelsPerUnit() {
    // A 64 pixel texture at 32 pixels to the unit with a 16 pixel border: a corner of half a unit, a quarter of the picture.
    NineSliceComponent slice = frame(3.0f, 3.0f, 16.0f);
    slice.pixelsPerUnit = 32.0f;
    MeshData mesh;
    CHECK(NineSliceSystem::Bake(slice, 64, 64, mesh));
    const Patch corner = patchAt(mesh, 0);
    CHECK_MSG(test::nearly(corner.br.x - corner.bl.x, 0.5f, 1e-5f), "16 pixels at 32 to the unit is half a unit");
    CHECK_MSG(vec2Near(corner.uvTr, {0.25f, 0.0f}), "and a quarter of a 64 pixel texture");

    // Four different borders on a non-square texture: each edge uses ITS OWN number and ITS OWN axis of the texture.
    NineSliceComponent uneven = frame(6.0f, 6.0f);
    uneven.border = {4.0f, 8.0f, 12.0f, 16.0f};   // left, top, right, bottom
    uneven.pixelsPerUnit = 16.0f;
    MeshData unevenMesh;
    CHECK(NineSliceSystem::Bake(uneven, 64, 32, unevenMesh));
    const Patch topLeft = patchAt(unevenMesh, 0);
    const Patch bottomRight = patchAt(unevenMesh, 8);
    CHECK_MSG(test::nearly(topLeft.br.x - topLeft.bl.x, 4.0f / 16.0f, 1e-5f) && test::nearly(topLeft.tl.y - topLeft.bl.y, 8.0f / 16.0f, 1e-5f),
              "the top-left corner is left wide and top high");
    CHECK_MSG(test::nearly(bottomRight.br.x - bottomRight.bl.x, 12.0f / 16.0f, 1e-5f) && test::nearly(bottomRight.tl.y - bottomRight.bl.y, 16.0f / 16.0f, 1e-5f),
              "the bottom-right is right wide and bottom high");
    CHECK_MSG(vec2Near(topLeft.uvTr, {4.0f / 64.0f, 0.0f}) && vec2Near(topLeft.uvBl, {0.0f, 8.0f / 32.0f}),
              "a horizontal border is divided by the texture's WIDTH and a vertical one by its HEIGHT");
    CHECK_MSG(vec2Near(bottomRight.uvBl, {1.0f - 12.0f / 64.0f, 1.0f}) && vec2Near(bottomRight.uvTr, {1.0f, 1.0f - 16.0f / 32.0f}),
              "and the far edges count back from 1");
}

static void testAdjacentPatchesShareTheirEdgesExactly() {
    // Fractional box, odd pivot: a seam that was two independently rounded numbers would show as a crack on the GPU's rasteriser.
    NineSliceComponent slice = frame(3.3f, 7.7f);
    slice.pivot = {0.3f, 0.7f};
    MeshData mesh;
    CHECK(NineSliceSystem::Bake(slice, 32, 32, mesh));
    int sharedX = 0, sharedY = 0, sharedU = 0, sharedV = 0;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const Patch here = patchAt(mesh, static_cast<size_t>(row * 3 + column));
            if (column < 2) {
                const Patch right = patchAt(mesh, static_cast<size_t>(row * 3 + column + 1));
                if (here.br.x == right.bl.x && here.tr.x == right.tl.x) ++sharedX;
                if (here.br.y == right.bl.y && here.tr.y == right.tl.y) ++sharedY;
                if (here.uvBr.x == right.uvBl.x && here.uvTr.x == right.uvTl.x) ++sharedU;
            }
            if (row < 2) {
                const Patch below = patchAt(mesh, static_cast<size_t>((row + 1) * 3 + column));
                if (here.bl.y == below.tl.y && here.br.y == below.tr.y) ++sharedY;
                if (here.bl.x == below.tl.x && here.br.x == below.tr.x) ++sharedX;
                if (here.uvBl.y == below.uvTl.y && here.uvBr.y == below.uvTr.y) ++sharedV;
            }
        }
    }
    CHECK_MSG(sharedX == 12 && sharedY == 12, "every one of the twelve seams is the same two x numbers and the same two y numbers on both sides, bit for bit");
    CHECK_MSG(sharedU == 6 && sharedV == 6, "and the same texture coordinates");
}

static void testThePivotMovesTheBoxAndNothingElse() {
    struct Case { glm::vec2 pivot; glm::vec3 min; glm::vec3 max; };
    const Case cases[] = {
        {{0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {4.0f, 2.0f, 0.0f}},
        {{1.0f, 1.0f}, {-4.0f, -2.0f, 0.0f}, {0.0f, 0.0f, 0.0f}},
        {{0.5f, 0.0f}, {-2.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 0.0f}},
        {{0.25f, 0.75f}, {-1.0f, -1.5f, 0.0f}, {3.0f, 0.5f, 0.0f}},
    };
    int right = 0;
    MeshData reference;
    CHECK(NineSliceSystem::Bake(frame(4.0f, 2.0f), 32, 32, reference));
    for (const auto& c : cases) {
        NineSliceComponent slice = frame(4.0f, 2.0f);
        slice.pivot = c.pivot;
        MeshData mesh;
        CHECK(NineSliceSystem::Bake(slice, 32, 32, mesh));
        if (vec3Near(mesh.boundsMin, c.min) && vec3Near(mesh.boundsMax, c.max) && mesh.vertices.size() == reference.vertices.size()) ++right;
    }
    CHECK_MSG(right == 4, "the origin sits at the pivot: (0,0) is the bottom-left corner, (1,1) the top-right, and the box is as big as it was");
    NineSliceComponent moved = frame(4.0f, 2.0f);
    moved.pivot = {0.0f, 1.0f};
    MeshData mesh;
    CHECK(NineSliceSystem::Bake(moved, 32, 32, mesh));
    CHECK_MSG(vec2Near(vertexAt(mesh, 0).texCoord, vertexAt(reference, 0).texCoord) && vec2Near(vertexAt(mesh, 20).texCoord, vertexAt(reference, 20).texCoord),
              "and the picture on it is the same picture");
}

static void testAnEdgeWithNoBorderIsAStripAndNotAnEmptyPatch() {
    MeshData mesh;
    NineSliceSystem::BakeReport report;

    NineSliceComponent sides = frame(4.0f, 2.0f);
    sides.border = {8.0f, 0.0f, 8.0f, 0.0f};
    CHECK(NineSliceSystem::Bake(sides, 32, 32, mesh, &report));
    CHECK_MSG(report.patches == 3 && mesh.vertices.size() == 12 && !report.stretched, "left and right only: a row of three");

    NineSliceComponent topAndBottom = frame(4.0f, 2.0f);
    topAndBottom.border = {0.0f, 8.0f, 0.0f, 8.0f};
    CHECK(NineSliceSystem::Bake(topAndBottom, 32, 32, mesh, &report));
    CHECK_MSG(report.patches == 3 && !report.stretched, "top and bottom only: a column of three");

    NineSliceComponent oneSide = frame(4.0f, 2.0f);
    oneSide.border = {8.0f, 0.0f, 0.0f, 0.0f};
    CHECK(NineSliceSystem::Bake(oneSide, 32, 32, mesh, &report));
    CHECK_MSG(report.patches == 2 && !report.stretched, "a left border alone: a cap and a body");
    const Patch cap = patchAt(mesh, 0);
    CHECK_MSG(vec3Near(cap.bl, {-2.0f, -1.0f, 0.0f}) && vec3Near(cap.tr, {-1.5f, 1.0f, 0.0f}), "the cap is the full height of the box");
}

static void testABoxTooSmallForItsCornersIsOneStretchedQuad() {
    MeshData mesh;
    NineSliceSystem::BakeReport report;

    // Corners of half a unit each: a box of exactly one unit has no middle, and the naive arithmetic overlaps its own patches.
    CHECK(NineSliceSystem::Bake(frame(1.0f, 4.0f), 32, 32, mesh, &report));
    CHECK_MSG(report.stretched && report.patches == 1 && mesh.vertices.size() == 4, "a box exactly as wide as its two corners is one quad, and says why");
    CHECK_MSG(vec3Near(vertexAt(mesh, 0).pos, {-0.5f, -2.0f, 0.0f}) && vec3Near(vertexAt(mesh, 2).pos, {0.5f, 2.0f, 0.0f}), "over the whole box");
    CHECK_MSG(vec2Near(vertexAt(mesh, 0).texCoord, {0.0f, 1.0f}) && vec2Near(vertexAt(mesh, 2).texCoord, {1.0f, 0.0f}), "showing the whole picture");

    CHECK(NineSliceSystem::Bake(frame(0.2f, 0.2f), 32, 32, mesh, &report));
    CHECK_MSG(report.stretched && report.patches == 1, "a box smaller than a corner too");

    CHECK(NineSliceSystem::Bake(frame(1.01f, 1.01f), 32, 32, mesh, &report));
    CHECK_MSG(!report.stretched && report.patches == 9, "and one that has any middle at all is nine patches");

    // A border wider than the texture it is cut from is a typo, and gives crossed uv edges.
    NineSliceComponent wide = frame(8.0f, 8.0f);
    wide.border = {20.0f, 8.0f, 20.0f, 8.0f};
    CHECK(NineSliceSystem::Bake(wide, 32, 32, mesh, &report));
    CHECK_MSG(report.stretched && report.patches == 1, "borders that together are wider than the texture are one stretched quad");
}

static void testNoBorderOrNoTextureSizeIsAPlainQuadAndNotAComplaint() {
    MeshData mesh;
    NineSliceSystem::BakeReport report;

    NineSliceComponent none = frame(4.0f, 2.0f, 0.0f);
    CHECK(NineSliceSystem::Bake(none, 32, 32, mesh, &report));
    CHECK_MSG(report.patches == 1 && !report.stretched && mesh.vertices.size() == 4, "no border at all is a quad, and asked for nothing it could not do");

    CHECK(NineSliceSystem::Bake(frame(4.0f, 2.0f), 0, 0, mesh, &report));
    CHECK_MSG(report.patches == 1 && !report.stretched, "a texture whose size is not known yet (not loaded) is a plain quad too");
    CHECK_MSG(vec2Near(vertexAt(mesh, 0).texCoord, {0.0f, 1.0f}) && vec2Near(vertexAt(mesh, 2).texCoord, {1.0f, 0.0f}), "with the whole picture on it");
    CHECK(NineSliceSystem::Bake(frame(4.0f, 2.0f), 32, 0, mesh, &report));
    CHECK_MSG(report.patches == 1, "and a height of zero alone is unknown enough");
}

static void testABoxWithNothingToDrawBakesToNothing() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const glm::vec2 bad[] = {{0.0f, 2.0f}, {2.0f, 0.0f}, {-1.0f, 2.0f}, {2.0f, -1.0f}, {nan, 2.0f}, {2.0f, nan}, {inf, 2.0f}, {2.0f, inf}, {0.0f, 0.0f}};
    int refused = 0, empty = 0;
    for (const auto& size : bad) {
        MeshData mesh;
        mesh.vertices.resize(4);   // stale contents must be cleared, not kept
        NineSliceComponent slice = frame(1.0f, 1.0f);
        slice.size = size;
        if (!NineSliceSystem::Bake(slice, 32, 32, mesh)) ++refused;
        if (mesh.vertices.empty() && mesh.indices.empty()) ++empty;
    }
    CHECK_MSG(refused == 9, "a size that is not finite and positive on both axes is false");
    CHECK_MSG(empty == 9, "with an empty mesh behind it, which must never reach an upload");
}

static void testNumbersThatCannotBeHonouredNeverReachTheVertices() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    int finite = 0, total = 0;
    const auto probe = [&](NineSliceComponent slice) {
        MeshData mesh;
        NineSliceSystem::BakeReport report;
        const bool baked = NineSliceSystem::Bake(slice, 32, 32, mesh, &report);
        ++total;
        if (baked && allFinite(mesh) && !mesh.vertices.empty()) ++finite;
    };
    NineSliceComponent a = frame(4.0f, 2.0f); a.pixelsPerUnit = 0.0f; probe(a);
    NineSliceComponent b = frame(4.0f, 2.0f); b.pixelsPerUnit = -16.0f; probe(b);
    NineSliceComponent c = frame(4.0f, 2.0f); c.pixelsPerUnit = nan; probe(c);
    NineSliceComponent d = frame(4.0f, 2.0f); d.pixelsPerUnit = inf; probe(d);
    NineSliceComponent e = frame(4.0f, 2.0f); e.border.left = nan; probe(e);
    NineSliceComponent f = frame(4.0f, 2.0f); f.border.bottom = inf; probe(f);
    NineSliceComponent g = frame(4.0f, 2.0f); g.pivot = {nan, 0.5f}; probe(g);
    NineSliceComponent h = frame(4.0f, 2.0f); h.pivot = {0.5f, inf}; probe(h);
    CHECK_MSG(finite == total && total == 8, "a bad pixels-per-unit, border or pivot gives a mesh whose every number is finite: a NaN vertex would poison the bounds, the cull and the shadow cache");

    NineSliceComponent badUnit = frame(4.0f, 2.0f);
    badUnit.pixelsPerUnit = 0.0f;
    MeshData mesh;
    NineSliceSystem::BakeReport report;
    CHECK(NineSliceSystem::Bake(badUnit, 32, 32, mesh, &report));
    CHECK_MSG(report.stretched && report.patches == 1, "a border that cannot be turned into units is the stretched quad, which says so");
    NineSliceComponent badPivot = frame(4.0f, 2.0f);
    badPivot.pivot = {nan, 0.5f};
    CHECK(NineSliceSystem::Bake(badPivot, 32, 32, mesh, &report));
    CHECK_MSG(vec3Near(mesh.boundsMin, {-2.0f, -1.0f, 0.0f}), "and a pivot that is not a number is the middle, on that axis");
}

static void testNumbersThatAreFiniteButOverflowTheBoxNeverReachTheVertices() {
    // The codec accepts any FINITE number, and pivot * size, or the distance of a cut line from a far-off origin, can still leave a float's range: a bake that put
    // the infinity into a vertex would poison the bounds the cull and the shadow cache read. It is nothing to draw, as a size that is not a number is.
    const auto everyNumberFinite = [](const MeshData& mesh) {
        for (const auto& v : mesh.vertices) {
            if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z) || !std::isfinite(v.texCoord.x) || !std::isfinite(v.texCoord.y) ||
                !std::isfinite(v.tangent.x) || !std::isfinite(v.tangent.y) || !std::isfinite(v.tangent.z) || !std::isfinite(v.tangent.w)) return false;
        }
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(mesh.boundsMin[axis]) || !std::isfinite(mesh.boundsMax[axis])) return false;
        }
        return true;
    };

    struct Case {
        const char* what;
        NineSliceComponent slice;
    };
    NineSliceComponent hugeBoth = frame(1.0e30f, 1.0e30f, 0.0f);
    hugeBoth.pivot = {1.0e30f, 1.0e30f};
    NineSliceComponent hugePivot = frame(100.0f, 100.0f, 0.0f);
    hugePivot.pivot = {3.0e38f, 0.5f};
    NineSliceComponent hugeNegativePivot = frame(1.0e30f, 1.0e30f, 0.0f);
    hugeNegativePivot.pivot = {-1.0e30f, 0.5f};
    NineSliceComponent hugePivotWithBorders = frame(100.0f, 100.0f);
    hugePivotWithBorders.pivot = {0.5f, 3.0e38f};
    // Every position here is finite (a box of 3e38 about its middle reaches 1.5e38) and the TANGENT is not: the edge a tangent is built from is the box's whole width,
    // and squaring it to normalise overflows, so only a check of the tangents refuses these.
    const NineSliceComponent hugeBox = frame(3.0e38f, 3.0e38f, 0.0f);
    const NineSliceComponent hugeBoxWithBorders = frame(3.0e38f, 3.0e38f);
    const Case cases[] = {
        {"a box and a pivot of 1e30 on the plain path", hugeBoth},
        {"a pivot of 3e38 on the plain path", hugePivot},
        {"a pivot of -1e30 against a box of 1e30", hugeNegativePivot},
        {"a pivot of 3e38 on the nine-patch path", hugePivotWithBorders},
        {"a box of 3e38, whose positions are finite and whose tangent is not, on the plain path", hugeBox},
        {"a box of 3e38 with borders, the same, on the nine-patch path", hugeBoxWithBorders},
    };
    for (const Case& c : cases) {
        MeshData mesh;
        NineSliceSystem::BakeReport report;
        const bool baked = NineSliceSystem::Bake(c.slice, 32, 32, mesh, &report);
        CHECK_MSG(!baked, std::string(c.what) + " is nothing to draw: the box is past what a float holds");
        CHECK_MSG(mesh.vertices.empty() && mesh.indices.empty() && report.patches == 0 && !report.stretched,
                  std::string(c.what) + " leaves the mesh and the report empty, so no upload sees it");
        CHECK_MSG(everyNumberFinite(mesh), std::string(c.what) + ": whatever the mesh holds is finite");
    }

    // Not an over-reach: a box of 1e30 about its middle is far off but representable, and is drawn.
    MeshData far;
    NineSliceComponent huge = frame(1.0e30f, 1.0e30f, 0.0f);
    CHECK_MSG(NineSliceSystem::Bake(huge, 32, 32, far) && everyNumberFinite(far) && far.vertices.size() == 4,
              "a box of 1e30 about its middle is a representable box and still bakes, its every number finite");
}

static void testTheFinitePredicateLooksAtEveryNumberAMeshHandsTheGpu() {
    // For every input Bake can be given, a position that is not finite makes a tangent that is not (computeTangents turns an infinite edge into NaN) and the uvs stay
    // inside the picture, so the checks of the positions, the uvs and the bounds are seen by no bake. Each is held here on a mesh built to hold one bad number, in the
    // LAST vertex (a walk that stopped at the first would pass) and on the bounds' every corner.
    MeshData good;
    CHECK_MSG(NineSliceSystem::Bake(frame(4.0f, 3.0f), 32, 32, good) && good.vertices.size() == 36 && NineSliceSystem::MeshIsFinite(good),
              "a baked nine-patch is finite");
    CHECK_MSG(NineSliceSystem::MeshIsFinite(MeshData{}), "an empty mesh holds no number that is not finite");

    struct Field {
        const char* name;
        float& (*at)(MeshData&);
    };
    const Field fields[] = {
        {"a position's x", [](MeshData& m) -> float& { return m.vertices.back().pos.x; }},
        {"a position's y", [](MeshData& m) -> float& { return m.vertices.back().pos.y; }},
        {"a position's z", [](MeshData& m) -> float& { return m.vertices.back().pos.z; }},
        {"a uv's u", [](MeshData& m) -> float& { return m.vertices.back().texCoord.x; }},
        {"a uv's v", [](MeshData& m) -> float& { return m.vertices.back().texCoord.y; }},
        {"a tangent's x", [](MeshData& m) -> float& { return m.vertices.back().tangent.x; }},
        {"a tangent's y", [](MeshData& m) -> float& { return m.vertices.back().tangent.y; }},
        {"a tangent's z", [](MeshData& m) -> float& { return m.vertices.back().tangent.z; }},
        {"a tangent's handedness", [](MeshData& m) -> float& { return m.vertices.back().tangent.w; }},
        {"the bounds' minimum x", [](MeshData& m) -> float& { return m.boundsMin.x; }},
        {"the bounds' minimum y", [](MeshData& m) -> float& { return m.boundsMin.y; }},
        {"the bounds' minimum z", [](MeshData& m) -> float& { return m.boundsMin.z; }},
        {"the bounds' maximum x", [](MeshData& m) -> float& { return m.boundsMax.x; }},
        {"the bounds' maximum y", [](MeshData& m) -> float& { return m.boundsMax.y; }},
        {"the bounds' maximum z", [](MeshData& m) -> float& { return m.boundsMax.z; }},
    };
    for (const Field& f : fields) {
        MeshData nan = good;
        f.at(nan) = std::numeric_limits<float>::quiet_NaN();
        CHECK_MSG(!NineSliceSystem::MeshIsFinite(nan), std::string(f.name) + " that is NaN is not a finite mesh");
        MeshData inf = good;
        f.at(inf) = std::numeric_limits<float>::infinity();
        CHECK_MSG(!NineSliceSystem::MeshIsFinite(inf), std::string(f.name) + " that is infinite is not a finite mesh");
    }
}

static void testABakeIsTheSameBitsEveryTime() {
    NineSliceComponent slice = frame(3.3f, 7.7f);
    slice.pivot = {0.3f, 0.7f};
    MeshData a, b;
    CHECK(NineSliceSystem::Bake(slice, 48, 32, a));
    CHECK(NineSliceSystem::Bake(slice, 48, 32, b));
    CHECK_MSG(a.vertices.size() == b.vertices.size() &&
                  std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(a.vertices[0])) == 0 &&
                  a.indices == b.indices,
              "two bakes of one component are the same bytes, so a replace is a replace and nothing else");
}

static void testTheContentHashSeesEverythingTheBakeReadsAndNothingElse() {
    const NineSliceComponent base = frame(4.0f, 2.0f);
    const uint64_t reference = NineSliceSystem::ContentHash(base, 32, 32);
    CHECK_MSG(reference != 0, "never zero: zero is what a fresh component's bakedHash holds");
    CHECK_MSG(NineSliceSystem::ContentHash(base, 32, 32) == reference, "and the same twice");

    const auto changed = [&](const NineSliceComponent& other, uint32_t w = 32, uint32_t h = 32) {
        return NineSliceSystem::ContentHash(other, w, h) != reference;
    };
    int seen = 0;
    NineSliceComponent s = base; s.size.x = 4.5f; seen += changed(s);
    s = base; s.size.y = 2.5f; seen += changed(s);
    s = base; s.border.left = 7.0f; seen += changed(s);
    s = base; s.border.top = 7.0f; seen += changed(s);
    s = base; s.border.right = 7.0f; seen += changed(s);
    s = base; s.border.bottom = 7.0f; seen += changed(s);
    s = base; s.pixelsPerUnit = 8.0f; seen += changed(s);
    s = base; s.pivot.x = 0.0f; seen += changed(s);
    s = base; s.pivot.y = 0.0f; seen += changed(s);
    seen += changed(base, 33, 32);
    seen += changed(base, 32, 33);
    CHECK_MSG(seen == 11, "each of the nine numbers it bakes from and the texture's two sides moves the hash: a number it did not see would be an edit that never redraws");

    s = base; s.bakedHash = 99; s.meshID = 12;
    CHECK_MSG(NineSliceSystem::ContentHash(s, 32, 32) == reference, "and the renderer's scratch is not part of it, or it would never settle");

    // Swapped borders are different art, and a sum or an xor of the four would call them the same.
    NineSliceComponent swapped = base;
    swapped.border = {4.0f, 8.0f, 8.0f, 4.0f};
    NineSliceComponent other = base;
    other.border = {8.0f, 4.0f, 4.0f, 8.0f};
    CHECK_MSG(NineSliceSystem::ContentHash(swapped, 32, 32) != NineSliceSystem::ContentHash(other, 32, 32), "borders in a different order are a different hash");
    NineSliceComponent wide = base; wide.size = {2.0f, 4.0f};
    NineSliceComponent tall = base; tall.size = {4.0f, 2.0f};
    CHECK_MSG(NineSliceSystem::ContentHash(wide, 32, 32) != NineSliceSystem::ContentHash(tall, 32, 32), "and so is a transposed size");
    CHECK_MSG(NineSliceSystem::ContentHash(base, 32, 16) != NineSliceSystem::ContentHash(base, 16, 32), "and a transposed texture");
}

static void testTheMeshKeyIsTheEntitysIndexAndNotATilemapsKey() {
    entt::registry registry;
    const entt::entity first = registry.create();
    const entt::entity second = registry.create();
    CHECK_MSG(NineSliceSystem::MeshKey(first) != NineSliceSystem::MeshKey(second), "two entities, two keys");
    CHECK_MSG(NineSliceSystem::MeshKey(first).rfind("nineslice:", 0) == 0, "with a prefix of its own");
    CHECK_MSG(NineSliceSystem::MeshKey(first) != TilemapSystem::MeshKey(first), "which is never the key a tilemap on the same entity would use");
    registry.destroy(first);
    const entt::entity recycled = registry.create();
    CHECK_MSG(NineSliceSystem::MeshKey(recycled) == NineSliceSystem::MeshKey(first), "a recycled index is the same key, as the tilemap's is: the registry never grows a slot per entity ever made");
}

static void testTheScaleToolGrowsTheBoxAndNotTheScale() {
    const glm::vec2 size{2.0f, 3.0f};
    const glm::vec2 grown = NineSliceSystem::SizeAfterScale(size, {1.0f, 1.0f, 1.0f}, {2.0f, 3.0f, 1.0f});
    CHECK_MSG(test::nearly(grown.x, 4.0f) && test::nearly(grown.y, 9.0f), "a scale of 2 by 3 makes the box twice as wide and three times as high");
    const glm::vec2 fromTwo = NineSliceSystem::SizeAfterScale(size, {2.0f, 2.0f, 1.0f}, {3.0f, 1.0f, 1.0f});
    CHECK_MSG(test::nearly(fromTwo.x, 3.0f) && test::nearly(fromTwo.y, 1.5f), "it is the RATIO of the two scales, so an entity already scaled keeps its proportions");
    const glm::vec2 same = NineSliceSystem::SizeAfterScale(size, {2.0f, 2.0f, 2.0f}, {2.0f, 2.0f, 2.0f});
    CHECK_MSG(same == size, "no change in scale is no change in size");
    const glm::vec2 flipped = NineSliceSystem::SizeAfterScale(size, {1.0f, 1.0f, 1.0f}, {-2.0f, 1.0f, 1.0f});
    CHECK_MSG(test::nearly(flipped.x, 4.0f) && test::nearly(flipped.y, 3.0f), "a flipped scale grows the box by its length, and the box is never negative");
    const glm::vec2 shrunk = NineSliceSystem::SizeAfterScale(size, {-2.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f});
    CHECK_MSG(test::nearly(shrunk.x, 1.0f), "from a flipped scale too");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK_MSG(NineSliceSystem::SizeAfterScale(size, {0.0f, 1.0f, 1.0f}, {2.0f, 2.0f, 1.0f}) == glm::vec2(2.0f, 6.0f), "an axis whose old scale was zero has no ratio and keeps its size; the other is scaled");
    CHECK_MSG(NineSliceSystem::SizeAfterScale(size, {1.0f, 1.0f, 1.0f}, {0.0f, 2.0f, 1.0f}) == glm::vec2(2.0f, 6.0f), "so does one dragged to zero: the box does not collapse for good");
    CHECK_MSG(NineSliceSystem::SizeAfterScale(size, {nan, 1.0f, 1.0f}, {2.0f, 1.0f, 1.0f}) == size, "a scale that is not a number keeps the size");
    CHECK_MSG(NineSliceSystem::SizeAfterScale(size, {1.0f, 1.0f, 1.0f}, {inf, nan, 1.0f}) == size, "on either side of the ratio");
}

// ImGuizmo hands back the scale CUMULATIVE since the mouse went down, not the step of the frame, and the inspector puts the entity's scale back every
// frame, so the "before" of every frame of a drag is the lengths the entity started with and the "after" is that times the factor so far.
static void testADragOfTheScaleToolGrowsTheBoxFromWhereItBeganAndDoesNotCompound() {
    NineSliceSystem::ScaleDrag drag;
    const entt::entity a = static_cast<entt::entity>(1);
    const entt::entity b = static_cast<entt::entity>(2);
    const glm::vec3 one(1.0f);

    glm::vec2 size(4.0f, 2.0f);
    const float factors[] = {1.5f, 1.25f, 2.0f};   // the mouse goes out, comes back a little and goes out again: the box follows the LAST factor
    std::vector<glm::vec2> seen;
    for (const float factor : factors) {
        size = drag.Frame(a, size, one, glm::vec3(factor, factor, 1.0f));
        seen.push_back(size);
    }
    CHECK_MSG(seen[0] == glm::vec2(6.0f, 3.0f) && seen[1] == glm::vec2(5.0f, 2.5f) && seen[2] == glm::vec2(8.0f, 4.0f),
              "each frame is the size the drag began with times that frame's factor, not the last frame's size times it: " + std::to_string(seen[2].x) + " x " + std::to_string(seen[2].y));
    CHECK_MSG(drag.active && drag.entity == a && drag.startSize == glm::vec2(4.0f, 2.0f), "and the drag remembers where it began");

    // An entity that already had a scale: the lengths before are its own and the ratio is still after over before.
    NineSliceSystem::ScaleDrag scaled;
    glm::vec2 grown(4.0f, 2.0f);
    grown = scaled.Frame(a, grown, glm::vec3(2.0f, 2.0f, 2.0f), glm::vec3(3.0f, 4.0f, 9.0f));
    grown = scaled.Frame(a, grown, glm::vec3(2.0f, 2.0f, 2.0f), glm::vec3(3.0f, 4.0f, 9.0f));
    CHECK_MSG(grown == glm::vec2(6.0f, 4.0f), "from a scale of two a factor of one and a half and two is the same box every frame, and z is not the box's");

    // The factor coming back to exactly one is the box it began with.
    size = drag.Frame(a, size, one, one);
    CHECK_MSG(size == glm::vec2(4.0f, 2.0f), "a drag brought back to its start is the box it started with");

    // A scale through zero keeps the start's size on that axis and the drag goes on from where it began.
    size = drag.Frame(a, size, one, glm::vec3(0.0f, 3.0f, 1.0f));
    CHECK_MSG(size == glm::vec2(4.0f, 6.0f), "an axis dragged to zero keeps the size the drag began with, the other grows");
    size = drag.Frame(a, size, one, glm::vec3(2.0f, 3.0f, 1.0f));
    CHECK_MSG(size == glm::vec2(8.0f, 6.0f), "and is not collapsed for good when the factor comes back");

    // The tool let go: the next drag begins from the size the box has then.
    drag.End();
    CHECK_MSG(!drag.active && drag.entity == entt::null, "End leaves no drag behind");
    size = drag.Frame(a, size, one, glm::vec3(2.0f, 1.0f, 1.0f));
    CHECK_MSG(size == glm::vec2(16.0f, 6.0f) && drag.startSize == glm::vec2(8.0f, 6.0f), "a second drag begins at the size the first one left, not at the first one's start");

    // Another entity taking the tool mid-drag starts a drag of its own and does not inherit the first one's size.
    const glm::vec2 other = drag.Frame(b, glm::vec2(1.0f, 1.0f), one, glm::vec3(3.0f, 3.0f, 1.0f));
    CHECK_MSG(other == glm::vec2(3.0f, 3.0f) && drag.entity == b && drag.startSize == glm::vec2(1.0f, 1.0f), "a drag on another entity begins afresh");
    const glm::vec2 back = drag.Frame(a, glm::vec2(7.0f, 7.0f), one, glm::vec3(2.0f, 2.0f, 1.0f));
    CHECK_MSG(back == glm::vec2(14.0f, 14.0f) && drag.entity == a, "and so does going back to the first without letting go");
}

// A plain quad (no border, a texture of no known size, a box too small for its corners) is bounded and given a tangent like every other quad the
// engine makes: ModelLoader::GenerateQuad's comment says what went wrong when it was not (a sprite that vanished when its centre left the view).
static void testEveryShapeABakeCanTakeIsBoundedAndHasATangentLikeAGeneratedQuad() {
    MeshData reference;
    CHECK(ModelLoader::GenerateQuad(4.0f, 2.0f, reference));
    const glm::vec4 want = reference.vertices.empty() ? glm::vec4(0.0f) : reference.vertices[0].tangent;
    CHECK_MSG(glm::length(glm::vec3(want)) > 0.99f && (want.w == 1.0f || want.w == -1.0f), "the control: a generated quad has a unit tangent and a handedness");

    const auto tangentsRight = [&](const MeshData& mesh) {
        if (mesh.vertices.empty()) return false;
        for (const auto& v : mesh.vertices) {
            if (!(test::nearly(v.tangent.x, want.x, 1e-5f) && test::nearly(v.tangent.y, want.y, 1e-5f) && test::nearly(v.tangent.z, want.z, 1e-5f) && v.tangent.w == want.w)) return false;
        }
        return true;
    };

    struct Case { const char* what; NineSliceComponent slice; uint32_t w, h; };
    NineSliceComponent plain = frame(4.0f, 2.0f, 0.0f);
    NineSliceComponent nopic = frame(4.0f, 2.0f);
    NineSliceComponent tiny = frame(0.5f, 0.5f);
    NineSliceComponent patched = frame(4.0f, 2.0f);
    for (NineSliceComponent* slice : {&plain, &nopic, &tiny, &patched}) slice->pivot = {0.25f, 0.75f};
    const Case cases[] = {
        {"no border", plain, 32, 32},
        {"no texture size", nopic, 0, 0},
        {"a box too small for its corners", tiny, 32, 32},
        {"nine patches", patched, 32, 32},
    };
    for (const auto& c : cases) {
        MeshData mesh;
        CHECK(NineSliceSystem::Bake(c.slice, c.w, c.h, mesh));
        const glm::vec2 size = c.slice.size;
        const glm::vec3 min(-0.25f * size.x, -0.75f * size.y, 0.0f);
        const glm::vec3 max(0.75f * size.x, 0.25f * size.y, 0.0f);
        CHECK_MSG(vec3Near(mesh.boundsMin, min) && vec3Near(mesh.boundsMax, max),
                  std::string(c.what) + ": the bounds are the box about its pivot, not the (0,0,0) point a mesh starts with");
        CHECK_MSG(tangentsRight(mesh), std::string(c.what) + ": every vertex has the tangent a generated quad has");
    }
}

namespace {

struct FakeMeshes {
    std::map<std::string, uint32_t> lookup;
    uint32_t nextId{11};
    std::vector<std::string> calls;
    size_t lastQuads{0};

    uint32_t Find(const std::string& key) const {
        const auto it = lookup.find(key);
        return it == lookup.end() ? NineSliceComponent::kNoMesh : it->second;
    }
    uint32_t Upload(const std::string& key, const MeshData& data) {
        lastQuads = data.indices.size() / 6;
        calls.push_back("upload " + key + " " + std::to_string(lastQuads));
        const uint32_t id = nextId++;
        lookup[key] = id;
        return id;
    }
    bool Replace(uint32_t id, const MeshData& data) {
        lastQuads = data.indices.size() / 6;
        calls.push_back("replace " + std::to_string(id) + " " + std::to_string(lastQuads));
        return true;
    }
    // No Invalidate on purpose, as in the tilemap's fake: the registry never recycles an id, so a sync that dropped a mesh would not compile here.
    std::string call(size_t index) const { return index < calls.size() ? calls[index] : "(no such call)"; }
};

struct FakeTextures {
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> sizes;
    // A registry whose "no" still writes into its outputs (the contract says a false answer's numbers mean nothing).
    bool scribbleOnNo{false};
    bool PixelSize(uint32_t id, uint32_t& width, uint32_t& height) const {
        const auto it = sizes.find(id);
        if (it == sizes.end()) {
            if (scribbleOnNo) {
                width = 64;
                height = 64;
            }
            return false;
        }
        width = it->second.first;
        height = it->second.second;
        return true;
    }
};

entt::entity makeSlice(entt::registry& registry, const NineSliceComponent& slice, uint32_t albedoId = 5) {
    const entt::entity entity = registry.create();
    registry.emplace<NineSliceComponent>(entity, slice);
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    renderable.albedoTextureID = albedoId;
    return entity;
}

} // namespace

static void testASliceIsBakedAndUploadedOnceAndThenLeftAlone() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    const entt::entity entity = makeSlice(registry, frame(4.0f, 2.0f));

    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_EQ(meshes.calls.size(), size_t{1});
    CHECK_MSG(meshes.call(0) == "upload " + NineSliceSystem::MeshKey(entity) + " 9", "first sight uploads one nine-patch mesh under the entity's key: " + meshes.call(0));
    const auto& renderable = registry.get<RenderableComponent>(entity);
    CHECK_MSG(renderable.meshID == 11u && registry.get<NineSliceComponent>(entity).meshID == 11u, "the id lands on the renderable and on the component");
    CHECK_MSG(renderable.localBoundsMin == glm::vec3(-2.0f, -1.0f, 0.0f) && renderable.localBoundsMax == glm::vec3(2.0f, 1.0f, 0.0f), "and the renderable's bounds are the box's, written by the sync itself");
    CHECK_MSG(registry.get<NineSliceComponent>(entity).bakedHash != 0, "the hash it baked is remembered");

    NineSliceSystem::Sync(registry, meshes, textures);
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 1, "two more frames with nothing changed do nothing to the registry");

    // The renderable removed and added again holds the cube's id; the slice still hashes as baked and must hand its mesh back.
    registry.get<RenderableComponent>(entity).meshID = 0;
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(registry.get<RenderableComponent>(entity).meshID == 11u && meshes.calls.size() == 1, "a renderable that lost its id gets it back without a rebake");
}

static void testEveryEditThatChangesThePictureReplacesTheSameMesh() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    const entt::entity entity = makeSlice(registry, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    meshes.calls.clear();

    auto& slice = registry.get<NineSliceComponent>(entity);
    int replaced = 0;
    const auto edit = [&](const char* what, auto change) {
        change(slice);
        NineSliceSystem::Sync(registry, meshes, textures);
        if (meshes.calls.size() == 1 && meshes.call(0).rfind("replace 11 ", 0) == 0) ++replaced;
        else std::printf("  (edit that did not replace: %s -> %s)\n", what, meshes.call(0).c_str());
        meshes.calls.clear();
    };
    edit("size", [](NineSliceComponent& s) { s.size = {6.0f, 3.0f}; });
    edit("border", [](NineSliceComponent& s) { s.border.left = 4.0f; });
    edit("pixelsPerUnit", [](NineSliceComponent& s) { s.pixelsPerUnit = 32.0f; });
    edit("pivot", [](NineSliceComponent& s) { s.pivot = {0.0f, 0.0f}; });
    CHECK_MSG(replaced == 4, "a size, a border, a unit and a pivot each REPLACE the one mesh (id 11), never upload a second");

    textures.sizes[5] = {64, 64};
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 1 && meshes.call(0).rfind("replace 11", 0) == 0, "and so does the texture being re-imported at another size");
    CHECK_MSG(registry.get<RenderableComponent>(entity).localBoundsMin == glm::vec3(0.0f, 0.0f, 0.0f) &&
                  registry.get<RenderableComponent>(entity).localBoundsMax == glm::vec3(6.0f, 3.0f, 0.0f),
              "with the bounds of the box as it now is");
}

static void testATextureThatIsNotThereYetIsAPlainQuadUntilItIs() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;   // nothing known about id 5 yet
    const entt::entity entity = makeSlice(registry, frame(4.0f, 2.0f));

    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.call(0) == "upload " + NineSliceSystem::MeshKey(entity) + " 1", "an albedo whose size is unknown is one quad: " + meshes.call(0));
    textures.sizes[5] = {32, 32};
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 2 && meshes.call(1) == "replace 11 9", "and when the texture's size arrives the same mesh becomes nine patches: " + meshes.call(1));
}

static void testAnAnswerOfNoIsNoSizeWhateverTheRegistryWroteBesideIt() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;   // id 5 is not known, and the registry says so while leaving 64 x 64 in the outputs
    textures.scribbleOnNo = true;
    const entt::entity entity = makeSlice(registry, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.call(0) == "upload " + NineSliceSystem::MeshKey(entity) + " 1", "a texture that is not known is one quad, whatever numbers came back with the no: " + meshes.call(0));
    const NineSliceComponent& slice = registry.get<NineSliceComponent>(entity);
    CHECK_MSG(slice.bakedHash == NineSliceSystem::ContentHash(slice, 0, 0), "and what it remembers is the hash of a size of nothing, so the real size rebakes it");
}

static void testASliceThatBakesToNothingDrawsNothingAndKeepsItsSlot() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    const entt::entity entity = makeSlice(registry, frame(0.0f, 2.0f));

    NineSliceSystem::Sync(registry, meshes, textures);
    const auto& renderable = registry.get<RenderableComponent>(entity);
    CHECK_MSG(meshes.calls.empty(), "a box with no width uploads nothing: the registry would answer an empty mesh with the fallback cube");
    CHECK_MSG(renderable.meshID == NineSliceComponent::kNoMesh && registry.get<NineSliceComponent>(entity).meshID == NineSliceComponent::kNoMesh, "and is handed the invalid id, which the draw loop skips");

    registry.get<NineSliceComponent>(entity).size = {4.0f, 2.0f};
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.call(0) == "upload " + NineSliceSystem::MeshKey(entity) + " 9" && registry.get<RenderableComponent>(entity).meshID == 11u, "and draws when it gets a size");

    registry.get<NineSliceComponent>(entity).size = {0.0f, 0.0f};
    NineSliceSystem::Sync(registry, meshes, textures);
    const RenderableComponent fresh;
    CHECK_MSG(registry.get<RenderableComponent>(entity).meshID == NineSliceComponent::kNoMesh, "a box emptied again draws nothing");
    CHECK_MSG(registry.get<RenderableComponent>(entity).localBoundsMin == fresh.localBoundsMin && registry.get<RenderableComponent>(entity).localBoundsMax == fresh.localBoundsMax,
              "and is no longer pickable across the box it used to fill");
    registry.get<NineSliceComponent>(entity).size = {2.0f, 2.0f};
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 2 && meshes.call(1).rfind("replace 11", 0) == 0, "and when it is given a size again it takes its old slot back rather than growing the registry");
    CHECK_MSG(registry.get<RenderableComponent>(entity).meshID == 11u && registry.get<NineSliceComponent>(entity).meshID == 11u, "and draws with it: the old slot's id is handed back to the renderable");
}

static void testSeveralSlicesAreSeveralMeshesAndASwitchedOffOneIsNotBaked() {
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    textures.sizes[6] = {64, 16};
    const entt::entity a = makeSlice(registry, frame(4.0f, 2.0f), 5);
    const entt::entity b = makeSlice(registry, frame(8.0f, 2.0f), 6);
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 2 && meshes.lookup.size() == 2, "two slices, two uploads under two keys");
    CHECK_MSG(registry.get<RenderableComponent>(a).meshID != registry.get<RenderableComponent>(b).meshID, "and two different meshes");

    const entt::entity off = makeSlice(registry, frame(4.0f, 2.0f), 5);
    Activation::SetActive(registry, off, false);
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 2 && registry.get<RenderableComponent>(off).meshID == RenderableComponent{}.meshID, "a switched-off slice is neither baked nor uploaded: it is not drawn");
    Activation::SetActive(registry, off, true);
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 3 && registry.get<RenderableComponent>(off).meshID != RenderableComponent{}.meshID, "and is, the frame it comes back");

    // No renderable: nothing to hand a mesh to, so nothing to bake.
    const entt::entity bare = registry.create();
    registry.emplace<NineSliceComponent>(bare, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 3, "a slice with no renderable is left alone");
}

static void testACopiedComponentIsBakedForItsOwnEntityAndNeverSharesTheMeshItWasCopiedFrom() {
    // The editor's duplicate, a prefab and undo all go through the codec, which does not write the renderer's scratch; only code that copies the component whole
    // reaches this (a game or a plugin doing registry.emplace<NineSliceComponent>(b, registry.get<NineSliceComponent>(a))). The copy carries the original's bakedHash and
    // meshID, so before the fix it matched its own hash, was handed the ORIGINAL's mesh, and followed every resize of it.
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    const entt::entity a = makeSlice(registry, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 1 && registry.get<RenderableComponent>(a).meshID == 11u, "the original is baked and holds the first mesh");

    const NineSliceComponent copied = registry.get<NineSliceComponent>(a);
    CHECK_MSG(copied.bakedHash != 0 && copied.meshID == 11u, "the copy is a faithful one, scratch and all (the premise of the case)");
    const entt::entity b = registry.create();
    registry.emplace<NineSliceComponent>(b, copied);
    registry.emplace<RenderableComponent>(b).albedoTextureID = 5;

    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 2 && meshes.call(1) == "upload " + NineSliceSystem::MeshKey(b) + " 9",
              "the copy is baked and uploaded under ITS key, as a slice seen for the first time: " + meshes.call(1));
    CHECK_MSG(registry.get<RenderableComponent>(b).meshID == 12u && registry.get<RenderableComponent>(a).meshID == 11u, "and the two hold two meshes");

    // The original is resized: the copy, whose own size did not move, is not drawn at the new width.
    registry.get<NineSliceComponent>(a).size = {10.0f, 2.0f};
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 3 && meshes.call(2) == "replace 11 9", "only the original's mesh is replaced: " + meshes.call(2));
    CHECK_MSG(registry.get<RenderableComponent>(b).meshID == 12u, "and the copy still draws its own");

    // A frame with nothing changed costs neither of them a call, as before.
    NineSliceSystem::Sync(registry, meshes, textures);
    CHECK_MSG(meshes.calls.size() == 3, "and a settled pair is left alone");
}

static void testALostSliceHandsTheRenderableBackToTheResourceLoopWithoutADevice() {
    // The device suite runs the real resolve loop over this (RenderSystem::SyncResources); this is the half that needs no device: what the listener leaves on the
    // renderable when the component goes, however it goes.
    entt::registry registry;
    FakeMeshes meshes;
    FakeTextures textures;
    textures.sizes[5] = {32, 32};
    const entt::entity removed = makeSlice(registry, frame(4.0f, 2.0f));
    const entt::entity destroyed = makeSlice(registry, frame(4.0f, 2.0f));
    const entt::entity kept = makeSlice(registry, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    for (const entt::entity e : {removed, destroyed, kept}) {
        registry.get<RenderableComponent>(e).resourceSignature = 77;
        CHECK_MSG(registry.get<RenderableComponent>(e).meshID != RenderableComponent{}.meshID, "each is baked and holds a mesh of its own");
    }

    registry.remove<NineSliceComponent>(removed);
    const auto& gone = registry.get<RenderableComponent>(removed);
    CHECK_MSG(gone.meshID == NineSliceComponent::kNoMesh && gone.resourceSignature == 0,
              "a removed component leaves the renderable with no mesh and nothing resolved, so the resource loop resolves it again");
    CHECK_MSG(registry.get<RenderableComponent>(kept).resourceSignature == 77 && registry.get<RenderableComponent>(kept).meshID != NineSliceComponent::kNoMesh,
              "and nothing of it reaches an entity that kept its slice");

    registry.destroy(destroyed);
    registry.clear();
    CHECK_MSG(registry.storage<NineSliceComponent>().empty(), "destroying an entity and clearing the registry with slices in them are survived");

    // A cleared registry still answers a removal: the listener lives on the registry, not on what was in it.
    const entt::entity again = makeSlice(registry, frame(4.0f, 2.0f));
    NineSliceSystem::Sync(registry, meshes, textures);
    NineSliceSystem::Sync(registry, meshes, textures);
    registry.get<RenderableComponent>(again).resourceSignature = 9;
    registry.remove<NineSliceComponent>(again);
    CHECK_MSG(registry.get<RenderableComponent>(again).resourceSignature == 0, "a cleared registry still answers a removal");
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
    // S15: the world nine-slice.
    testANineSliceBakesNinePatchesAtHandComputedPlaces();
    testATiledNineSliceRepeatsItsMiddle();
    testTheCornersKeepTheirSizeWhateverTheBox();
    testTheBorderIsInTexturePixelsAndTheScaleIsPixelsPerUnit();
    testAdjacentPatchesShareTheirEdgesExactly();
    testThePivotMovesTheBoxAndNothingElse();
    testAnEdgeWithNoBorderIsAStripAndNotAnEmptyPatch();
    testABoxTooSmallForItsCornersIsOneStretchedQuad();
    testNoBorderOrNoTextureSizeIsAPlainQuadAndNotAComplaint();
    testABoxWithNothingToDrawBakesToNothing();
    testNumbersThatCannotBeHonouredNeverReachTheVertices();
    testNumbersThatAreFiniteButOverflowTheBoxNeverReachTheVertices();
    testTheFinitePredicateLooksAtEveryNumberAMeshHandsTheGpu();
    testABakeIsTheSameBitsEveryTime();
    testTheContentHashSeesEverythingTheBakeReadsAndNothingElse();
    testTheMeshKeyIsTheEntitysIndexAndNotATilemapsKey();
    testTheScaleToolGrowsTheBoxAndNotTheScale();
    testADragOfTheScaleToolGrowsTheBoxFromWhereItBeganAndDoesNotCompound();
    testEveryShapeABakeCanTakeIsBoundedAndHasATangentLikeAGeneratedQuad();
    testASliceIsBakedAndUploadedOnceAndThenLeftAlone();
    testEveryEditThatChangesThePictureReplacesTheSameMesh();
    testATextureThatIsNotThereYetIsAPlainQuadUntilItIs();
    testAnAnswerOfNoIsNoSizeWhateverTheRegistryWroteBesideIt();
    testASliceThatBakesToNothingDrawsNothingAndKeepsItsSlot();
    testSeveralSlicesAreSeveralMeshesAndASwitchedOffOneIsNotBaked();
    testACopiedComponentIsBakedForItsOwnEntityAndNeverSharesTheMeshItWasCopiedFrom();
    testALostSliceHandsTheRenderableBackToTheResourceLoopWithoutADevice();
}

TEST_MAIN("test_sprite", 487)
