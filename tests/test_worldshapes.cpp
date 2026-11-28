// The world-space shape buffer.
//
// The engine's other shape layer draws into an ImGui list over the finished
// image, which makes its circles screen circles and its sizes fractions of the
// screen. That is right for a 2D game with a fixed camera and cannot express
// three things a 3D game needs: world units, perspective, and depth.
//
// This suite covers the part that is arithmetic - the tessellation and the
// accumulation. What it deliberately does not cover is the pixels, which need a
// device.

#include "TestHarness.hpp"
#include "core/WorldShapes.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Supersonic;

namespace {

bool near3(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps &&
           std::fabs(a.z - b.z) <= eps;
}

void testALineIsTwoVerticesAndNothingElse() {
    WorldShapes shapes;
    CHECK_MSG(shapes.Empty(), "a fresh buffer is empty");

    shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f, 2.0f, 3.0f), glm::vec4(1.0f));

    CHECK_EQ(static_cast<int>(shapes.Vertices().size()), 2);
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 1);
    CHECK_MSG(near3(shapes.Vertices()[0].position, glm::vec3(0.0f)), "from");
    CHECK_MSG(near3(shapes.Vertices()[1].position, glm::vec3(1.0f, 2.0f, 3.0f)), "to");
}

void testACircleClosesExactlyRatherThanNearly() {
    // The last point IS the first point, reused rather than recomputed. Working
    // it out twice from an angle leaves a hairline gap that only shows at large
    // radii - and reads as a rendering fault rather than a missing segment.
    WorldShapes shapes;
    shapes.AddCircle(glm::vec3(10.0f, 0.0f, -4.0f), 3.0f, glm::vec4(1.0f), 8);

    CHECK_EQ(static_cast<int>(shapes.LineCount()), 8);

    const auto& v = shapes.Vertices();
    CHECK_MSG(v.front().position == v.back().position,
              "the ring closes on the exact same float, not on a near one");
}

void testEveryPointOfACircleIsOnTheCircle() {
    WorldShapes shapes;
    const glm::vec3 centre(5.0f, 2.0f, -1.0f);
    const float radius = 7.0f;
    shapes.AddCircle(centre, radius, glm::vec4(1.0f), 24);

    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        const float distance = glm::length(vertex.position - centre);
        CHECK_MSG(std::fabs(distance - radius) < 1e-3f, "every vertex is exactly one radius out");
    }
}

void testAGroundCircleStaysOnTheGround() {
    // The default normal is up, which is where nearly every one of these goes -
    // a range ring, a selection marker, an area of effect. A basis that seeded
    // its tangent with a fixed up vector would collapse for exactly this case,
    // because the cross product of up with up is zero.
    WorldShapes shapes;
    shapes.AddCircle(glm::vec3(0.0f, 4.0f, 0.0f), 2.0f, glm::vec4(1.0f), 16);

    CHECK_MSG(!shapes.Empty(), "the ground circle produced geometry at all");
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        CHECK_MSG(std::fabs(vertex.position.y - 4.0f) < 1e-4f,
                  "a circle on the ground plane keeps its height");
    }
}

void testACircleInAVerticalPlaneAlsoWorks() {
    // The other side of the same trap: a normal along x must not collapse
    // either, and it is what a wall decal or a portal ring needs.
    WorldShapes shapes;
    shapes.AddCircle(glm::vec3(0.0f), 1.0f, glm::vec4(1.0f), 16, glm::vec3(1.0f, 0.0f, 0.0f));

    CHECK_MSG(!shapes.Empty(), "a circle with a horizontal normal produced geometry");
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        CHECK_MSG(std::fabs(vertex.position.x) < 1e-4f, "and stays in the plane it was given");
        CHECK_MSG(std::fabs(glm::length(vertex.position) - 1.0f) < 1e-3f, "at the right radius");
    }
}

void testTooFewSegmentsBecomeARingRatherThanNothing() {
    // Two segments would be a line drawn twice and zero would be a silent
    // nothing. Three is the fewest that is a ring.
    WorldShapes shapes;
    shapes.AddCircle(glm::vec3(0.0f), 1.0f, glm::vec4(1.0f), 0);
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 3);

    WorldShapes negative;
    negative.AddCircle(glm::vec3(0.0f), 1.0f, glm::vec4(1.0f), -5);
    CHECK_EQ(static_cast<int>(negative.LineCount()), 3);
}

void testAGroundRectIsFourClosedEdgesAtOneHeight() {
    WorldShapes shapes;
    shapes.AddGroundRect(glm::vec3(-1.0f, 3.0f, -2.0f), glm::vec3(5.0f, 99.0f, 6.0f),
                         glm::vec4(1.0f));

    CHECK_EQ(static_cast<int>(shapes.LineCount()), 4);

    // The FIRST corner's height for all four, so a rectangle given corners at
    // different heights is still flat. A caller wanting a quadrilateral in
    // space wants four lines rather than this.
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        CHECK_MSG(std::fabs(vertex.position.y - 3.0f) < 1e-4f, "flat, at the first corner's height");
    }
}

void testABoxIsTwelveEdges() {
    WorldShapes shapes;
    shapes.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 12);
}

void testClearEmptiesTheBufferAndTheDropCount() {
    WorldShapes shapes;
    shapes.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_MSG(!shapes.Empty(), "something was added");

    shapes.Clear();
    CHECK_MSG(shapes.Empty(), "and cleared");
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 0);
}

void testThePaintIsCarriedPerVertex() {
    WorldShapes shapes;
    const glm::vec4 red(1.0f, 0.0f, 0.0f, 1.0f);
    const glm::vec4 green(0.0f, 1.0f, 0.0f, 0.5f);

    shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), red);
    shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), green);

    CHECK_MSG(shapes.Vertices()[0].color == red, "the first line kept its colour");
    CHECK_MSG(shapes.Vertices()[2].color == green, "and the second its own");
    CHECK_MSG(std::fabs(shapes.Vertices()[3].color.a - 0.5f) < 1e-4f,
              "alpha travels with it, so a fading ring can fade");
}

void testPastTheCeilingShapesAreDroppedRatherThanGrowingForever() {
    // An immediate-mode API invites a loop that forgot its bound. The useful
    // failure is a visibly truncated overlay at a steady frame rate, not an
    // allocation spike nobody attributes to anything.
    WorldShapes shapes;

    const size_t linesToOverflow = WorldShapes::kMaxVertices;   // twice what fits
    for (size_t i = 0; i < linesToOverflow; ++i) {
        shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }

    CHECK_MSG(shapes.Vertices().size() <= WorldShapes::kMaxVertices,
              "the buffer never grows past its ceiling");
    CHECK_MSG(shapes.DroppedVertices() > 0, "and says that it dropped work");

    // A SHAPE is dropped whole rather than half-drawn. A circle that ran out of
    // room mid-ring would leave a stray arc that looks like a real effect.
    CHECK_MSG(shapes.Vertices().size() % 2 == 0, "no half a line survives the ceiling");
}

void testAShapeThatDoesNotFitIsRefusedWholeRatherThanTruncated() {
    WorldShapes shapes;

    // Fill to just under the ceiling, leaving room for two lines.
    while (shapes.Vertices().size() + 4 <= WorldShapes::kMaxVertices) {
        shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    const size_t before = shapes.Vertices().size();

    // A box needs twelve lines and cannot fit. None of it should appear.
    shapes.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));

    CHECK_MSG(shapes.Vertices().size() == before,
              "a shape too big for the remaining room adds nothing at all");
    CHECK_MSG(shapes.DroppedVertices() >= 24, "and reports the whole shape as dropped");
}

void testReserveLinesAsksForAWholeShapesRoomAndCountsARefusal() {
    // For a shape drawn as many AddLine calls (a collider's hull, a heightfield's net), each of which checks only its own two
    // vertices: ReserveLines(n) says whether n MORE lines fit under the ceiling, both lists together, and when they do not counts
    // them as dropped (two vertices a line) and adds nothing. It holds nothing: it is a question with a side effect on the count
    // alone, so asking and then drawing is the caller's whole-or-nothing.
    WorldShapes shapes;
    CHECK_MSG(shapes.ReserveLines(10) && shapes.Empty() && shapes.DroppedVertices() == 0, "room in an empty buffer: yes, and nothing is added or counted");

    // Leave room for exactly five lines, the depth-tested list holding most of the rest and the overlay list some of it: both count.
    while (shapes.Vertices().size() + shapes.OverlayVertices().size() + 16 <= WorldShapes::kMaxVertices) {
        shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    for (int i = 0; i < 2; ++i) shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f), WorldShapePass::Overlay);
    CHECK_EQ(static_cast<int>(WorldShapes::kMaxVertices - (shapes.Vertices().size() + shapes.OverlayVertices().size())), 10);
    const size_t before = shapes.Vertices().size() + shapes.OverlayVertices().size();

    CHECK_MSG(shapes.ReserveLines(5) && shapes.DroppedVertices() == 0, "exactly the room that is left fits, and counts nothing");
    CHECK_MSG(shapes.ReserveLines(0), "no lines fit anywhere");
    CHECK_MSG(!shapes.ReserveLines(6), "one line more than the room does not fit");
    CHECK_EQ(static_cast<int>(shapes.DroppedVertices()), 12);
    CHECK_MSG(!shapes.ReserveLines(100) && shapes.DroppedVertices() == 12 + 200, "and every refusal adds the whole of what was asked for");
    CHECK_MSG(shapes.Vertices().size() + shapes.OverlayVertices().size() == before, "nothing was ever added by asking");

    // The room that was promised is there for the lines themselves.
    for (int i = 0; i < 5; ++i) shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_MSG(shapes.Vertices().size() + shapes.OverlayVertices().size() == WorldShapes::kMaxVertices && shapes.DroppedVertices() == 212,
              "five lines then fill the buffer to its ceiling with nothing further dropped");

    shapes.Clear();
    CHECK_MSG(shapes.ReserveLines(5) && shapes.DroppedVertices() == 0, "Clear gives the room back and the count with it");
}

void testClearAlsoResetsTheDropCount() {
    // DroppedVertices() is documented as "since the last Clear", and Clear() cleared the vertices only: a frame that
    // overflowed once reported the loss for the rest of the run, so an overlay that was whole again still said it was
    // incomplete. The existing case above is named for the drop count and checks neither of them.
    WorldShapes shapes;
    for (size_t i = 0; i < WorldShapes::kMaxVertices; ++i) {
        shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    CHECK_MSG(shapes.DroppedVertices() > 0, "the buffer overflowed, which the count says");

    shapes.Clear();
    CHECK_MSG(shapes.Empty(), "cleared");
    CHECK_EQ(static_cast<int>(shapes.DroppedVertices()), 0);

    // And a whole frame after it reports a whole frame: nothing dropped, so nothing said.
    shapes.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_EQ(static_cast<int>(shapes.DroppedVertices()), 0);
}


// ---- The primitives a physics debug view needs: sphere, capsule, oriented box, arc, arrow, cross ----

float distanceToSegment(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b) {
    const glm::vec3 ab = b - a;
    const float lengthSquared = glm::dot(ab, ab);
    const float t = lengthSquared > 0.0f ? std::clamp(glm::dot(p - a, ab) / lengthSquared, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

void testASphereIsThreeGreatCirclesOnThreeOrthogonalPlanes() {
    // A wireframe sphere is three rings, each in a plane through the centre, and a vertex that left its ring would be a
    // sphere that is not round.
    WorldShapes shapes;
    const glm::vec3 centre(1.0f, 2.0f, 3.0f);
    const float radius = 2.5f;
    shapes.AddSphere(centre, radius, glm::vec4(1.0f), 24);

    CHECK_EQ(static_cast<int>(shapes.LineCount()), 72);

    int onX = 0;
    int onY = 0;
    int onZ = 0;
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        const glm::vec3 offset = vertex.position - centre;
        CHECK_MSG(std::fabs(glm::length(offset) - radius) < 1e-3f, "every vertex is one radius from the centre");
        const bool inX = std::fabs(offset.x) < 1e-3f;
        const bool inY = std::fabs(offset.y) < 1e-3f;
        const bool inZ = std::fabs(offset.z) < 1e-3f;
        CHECK_MSG(inX || inY || inZ, "and lies on one of the three coordinate planes through the centre");
        onX += inX ? 1 : 0;
        onY += inY ? 1 : 0;
        onZ += inZ ? 1 : 0;
    }
    CHECK_MSG(onX >= 48 && onY >= 48 && onZ >= 48, "each plane holds a whole ring: 24 lines, 48 vertices");

    // Fewer than three segments is a ring rather than a line drawn twice, as AddCircle's is.
    WorldShapes coarse;
    coarse.AddSphere(centre, radius, glm::vec4(1.0f), 0);
    CHECK_EQ(static_cast<int>(coarse.LineCount()), 9);
}

void testACapsuleHasRingsAtItsEndsSidesAlongItsAxisAndCaps() {
    // Every point of a capsule's surface is one radius from the segment between the centres of its end spheres, so every
    // vertex of the drawing must be, whichever way the capsule leans.
    WorldShapes shapes;
    const glm::vec3 a(0.5f, -1.0f, 2.0f);
    const glm::vec3 b(2.5f, 0.5f, 0.5f);
    const float radius = 0.75f;
    const int segments = 24;
    shapes.AddCapsule(a, b, radius, glm::vec4(1.0f), segments);

    const glm::vec3 axis = glm::normalize(b - a);
    const float length = glm::length(b - a);
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        CHECK_MSG(std::fabs(distanceToSegment(vertex.position, a, b) - radius) < 1e-3f,
                  "every vertex is exactly one radius from the capsule's axis segment");
    }

    // The end rings: a whole ring in the plane through each end, perpendicular to the axis.
    int ringAtA = 0;
    int ringAtB = 0;
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        if (std::fabs(glm::dot(vertex.position - a, axis)) < 1e-3f) ++ringAtA;
        if (std::fabs(glm::dot(vertex.position - b, axis)) < 1e-3f) ++ringAtB;
    }
    CHECK_MSG(ringAtA >= 2 * segments, "a ring of 24 lines sits in the plane through a");
    CHECK_MSG(ringAtB >= 2 * segments, "and one through b");

    // Four sides, each parallel to b - a and as long as it, from one ring to the other.
    int sides = 0;
    const auto& v = shapes.Vertices();
    for (size_t i = 0; i + 1 < v.size(); i += 2) {
        const glm::vec3 line = v[i + 1].position - v[i].position;
        if (std::fabs(glm::length(line) - length) < 1e-3f && glm::length(glm::cross(line, axis)) < 1e-3f) ++sides;
    }
    CHECK_EQ(sides, 4);

    // A capsule with no straight section is a sphere, drawn as three rings (nothing of it is degenerate).
    WorldShapes ball;
    ball.AddCapsule(a, a, radius, glm::vec4(1.0f), segments);
    CHECK_EQ(static_cast<int>(ball.LineCount()), 72);
    for (const WorldShapes::Vertex& vertex : ball.Vertices()) {
        CHECK_MSG(std::fabs(glm::length(vertex.position - a) - radius) < 1e-3f, "a zero-length capsule is a sphere");
    }
}

void testAnOrientedBoxKeepsScaleAndRotation() {
    // The axis-aligned box cannot say a rotated collider: this one takes the centre and the three half-extent vectors, so
    // a corner is the centre plus or minus each column, and rotation and scale both survive.
    const float angle = 0.5235988f;   // 30 degrees about Y
    const glm::mat3 rotation(glm::vec3(std::cos(angle), 0.0f, -std::sin(angle)), glm::vec3(0.0f, 1.0f, 0.0f),
                             glm::vec3(std::sin(angle), 0.0f, std::cos(angle)));
    glm::mat3 axes = rotation;
    axes[0] *= 1.0f;
    axes[1] *= 2.0f;
    axes[2] *= 0.5f;
    const glm::vec3 centre(1.0f, 2.0f, 3.0f);

    WorldShapes shapes;
    shapes.AddOrientedBox(centre, axes, glm::vec4(1.0f));
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 12);

    std::vector<glm::vec3> corners;
    for (int sx = -1; sx <= 1; sx += 2) {
        for (int sy = -1; sy <= 1; sy += 2) {
            for (int sz = -1; sz <= 1; sz += 2) {
                corners.push_back(centre + axes[0] * static_cast<float>(sx) + axes[1] * static_cast<float>(sy) +
                                  axes[2] * static_cast<float>(sz));
            }
        }
    }
    std::vector<int> uses(corners.size(), 0);
    for (const WorldShapes::Vertex& vertex : shapes.Vertices()) {
        bool found = false;
        for (size_t i = 0; i < corners.size(); ++i) {
            if (near3(vertex.position, corners[i])) {
                ++uses[i];
                found = true;
            }
        }
        CHECK_MSG(found, "every vertex is one of the eight corners: centre plus or minus each column");
    }
    for (const int count : uses) CHECK_MSG(count == 3, "and each corner is where three edges meet");

    // Each edge is as long as twice the column it runs along: the scale is in the picture.
    const auto& v = shapes.Vertices();
    int along[3] = {0, 0, 0};
    for (size_t i = 0; i + 1 < v.size(); i += 2) {
        const glm::vec3 edge = v[i + 1].position - v[i].position;
        for (int k = 0; k < 3; ++k) {
            if (glm::length(glm::cross(edge, axes[k])) < 1e-3f && std::fabs(glm::length(edge) - 2.0f * glm::length(axes[k])) < 1e-3f) {
                ++along[k];
            }
        }
    }
    CHECK_MSG(along[0] == 4 && along[1] == 4 && along[2] == 4, "four edges along each axis, each twice its column");
}

void testAnArcStartsAndEndsWhereItWasAsked() {
    // A hinge limit is an arc between two angles, measured from a direction about a normal: if its end points were off by
    // anything the drawn stop would not be the stop the solver holds.
    const glm::vec3 centre(0.0f, 1.0f, 0.0f);
    const float radius = 2.0f;
    const float from = 0.5f;
    const float to = 2.0f;
    WorldShapes shapes;
    shapes.AddArc(centre, radius, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), from, to,
                  glm::vec4(1.0f), 16);

    CHECK_EQ(static_cast<int>(shapes.LineCount()), 16);
    const auto& v = shapes.Vertices();
    const glm::vec3 first = v.front().position - centre;
    const glm::vec3 last = v.back().position - centre;
    CHECK_MSG(std::fabs(std::atan2(first.y, first.x) - from) < 1e-4f, "the arc starts at fromRad from startDir");
    CHECK_MSG(std::fabs(std::atan2(last.y, last.x) - to) < 1e-4f, "and ends at toRad");
    for (const WorldShapes::Vertex& vertex : v) {
        const glm::vec3 offset = vertex.position - centre;
        CHECK_MSG(std::fabs(glm::length(offset) - radius) < 1e-3f && std::fabs(offset.z) < 1e-4f,
                  "every vertex is on the circle, in the plane of the normal");
    }
    for (size_t i = 1; i + 1 < v.size(); i += 2) {
        CHECK_MSG(near3(v[i].position, v[i + 1].position, 1e-6f), "an open polyline: each line starts where the last ended");
    }

    // Right-handed about the normal: a quarter turn from +x about +z is +y, and about -z it is -y.
    WorldShapes quarter;
    quarter.AddArc(glm::vec3(0.0f), 1.0f, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.0f,
                   1.5707963f, glm::vec4(1.0f), 4);
    CHECK_MSG(near3(quarter.Vertices().back().position, glm::vec3(0.0f, 1.0f, 0.0f), 1e-4f), "about +z, +x turns to +y");
    WorldShapes flipped;
    flipped.AddArc(glm::vec3(0.0f), 1.0f, glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.0f,
                   1.5707963f, glm::vec4(1.0f), 4);
    CHECK_MSG(near3(flipped.Vertices().back().position, glm::vec3(0.0f, -1.0f, 0.0f), 1e-4f), "about -z, to -y");

    // The same arc backwards starts where the first one ended.
    WorldShapes backwards;
    backwards.AddArc(centre, radius, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), to, from,
                     glm::vec4(1.0f), 16);
    CHECK_MSG(near3(backwards.Vertices().front().position, v.back().position, 1e-4f), "a reversed arc is the same arc");

    // A start direction along the normal has no plane to be measured in: a direction is chosen rather than a NaN drawn.
    WorldShapes degenerate;
    degenerate.AddArc(glm::vec3(0.0f), 1.0f, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, 1.0f), 0.0f,
                      1.0f, glm::vec4(1.0f), 8);
    CHECK_EQ(static_cast<int>(degenerate.LineCount()), 8);
    for (const WorldShapes::Vertex& vertex : degenerate.Vertices()) {
        CHECK_MSG(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) && std::isfinite(vertex.position.z),
                  "a start direction along the normal still draws finite points");
    }
}

void testAnArrowIsAShaftAndAHeadAndNothingWhenItHasNoLength() {
    WorldShapes shapes;
    shapes.AddArrow(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 2.0f), glm::vec4(1.0f), 0.5f);
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 5);

    const auto& v = shapes.Vertices();
    CHECK_MSG(near3(v[0].position, glm::vec3(0.0f)) && near3(v[1].position, glm::vec3(0.0f, 0.0f, 2.0f)),
              "the first line is the shaft, from the tail to the tip");
    for (size_t i = 2; i + 1 < v.size(); i += 2) {
        CHECK_MSG(near3(v[i].position, glm::vec3(0.0f, 0.0f, 2.0f)), "each barb starts at the tip");
        const glm::vec3 back = v[i + 1].position;
        CHECK_MSG(std::fabs(back.z - 1.5f) < 1e-4f, "and ends one head length back along the shaft");
        CHECK_MSG(std::fabs(std::hypot(back.x, back.y) - 0.2f) < 1e-4f, "off to the side by 0.4 of the head");
    }

    // A head longer than half the arrow is cut to half of it, so a short arrow is still an arrow.
    WorldShapes stubby;
    stubby.AddArrow(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec4(1.0f), 10.0f);
    for (size_t i = 3; i < stubby.Vertices().size(); i += 2) {
        CHECK_MSG(std::fabs(stubby.Vertices()[i].position.x - 0.5f) < 1e-4f, "the head is at most half the length");
    }

    // No length, no direction, nothing to draw: not a NaN, and not a drop.
    WorldShapes none;
    none.AddArrow(glm::vec3(1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_MSG(none.Empty() && none.DroppedVertices() == 0, "a zero-length arrow adds nothing");
}

void testACrossIsThreeAxisLinesThroughItsCentre() {
    WorldShapes shapes;
    const glm::vec3 centre(4.0f, -1.0f, 2.0f);
    shapes.AddCross(centre, 0.3f, glm::vec4(1.0f));
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 3);

    const auto& v = shapes.Vertices();
    for (size_t i = 0; i + 1 < v.size(); i += 2) {
        CHECK_MSG(near3((v[i].position + v[i + 1].position) * 0.5f, centre), "each line is centred on the centre");
        const glm::vec3 line = v[i + 1].position - v[i].position;
        CHECK_MSG(std::fabs(glm::length(line) - 0.6f) < 1e-4f, "and 2 x half long");
    }
    CHECK_MSG(near3(v[1].position - v[0].position, glm::vec3(0.6f, 0.0f, 0.0f)) &&
                  near3(v[3].position - v[2].position, glm::vec3(0.0f, 0.6f, 0.0f)) &&
                  near3(v[5].position - v[4].position, glm::vec3(0.0f, 0.0f, 0.6f)),
              "along x, y and z in that order");
}

void testTheOverlayListIsSeparateFromTheDepthTestedOneAndTheyShareOneCeiling() {
    // The overlay list is drawn with the depth test off, so a shape in it shows through geometry. It is a list of its own
    // and Vertices() stays the depth-tested one, so every reader that existed before it is unchanged.
    WorldShapes shapes;
    shapes.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    shapes.AddLine(glm::vec3(0.0f), glm::vec3(2.0f), glm::vec4(1.0f), WorldShapePass::Overlay);
    CHECK_EQ(static_cast<int>(shapes.Vertices().size()), 2);
    CHECK_EQ(static_cast<int>(shapes.OverlayVertices().size()), 2);
    CHECK_MSG(near3(shapes.Vertices()[1].position, glm::vec3(1.0f)), "the depth-tested list holds only what was not asked to overlay");
    CHECK_MSG(near3(shapes.OverlayVertices()[1].position, glm::vec3(2.0f)), "and the overlay list only what was");
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 2);

    // A buffer with only overlay in it is not empty: the renderer would otherwise skip the whole upload.
    WorldShapes onlyOverlay;
    CHECK_MSG(onlyOverlay.Empty(), "fresh");
    onlyOverlay.AddCross(glm::vec3(0.0f), 1.0f, glm::vec4(1.0f), WorldShapePass::Overlay);
    CHECK_MSG(!onlyOverlay.Empty() && onlyOverlay.Vertices().empty(), "only overlay: not empty, and no depth-tested vertex");
    CHECK_EQ(static_cast<int>(onlyOverlay.LineCount()), 3);

    // Every shape takes the pass, and puts all of itself in that list.
    const auto everyShape = [](WorldShapes& s, WorldShapePass pass) {
        const glm::vec4 c(1.0f);
        s.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), c, pass);
        s.AddCircle(glm::vec3(0.0f), 1.0f, c, 8, glm::vec3(0.0f, 1.0f, 0.0f), pass);
        s.AddGroundRect(glm::vec3(-1.0f), glm::vec3(1.0f), c, pass);
        s.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), c, pass);
        s.AddSphere(glm::vec3(0.0f), 1.0f, c, 8, pass);
        s.AddCapsule(glm::vec3(0.0f), glm::vec3(0.0f, 2.0f, 0.0f), 0.5f, c, 8, pass);
        s.AddOrientedBox(glm::vec3(0.0f), glm::mat3(1.0f), c, pass);
        s.AddArc(glm::vec3(0.0f), 1.0f, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, 1.0f, c, 4, pass);
        s.AddArrow(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), c, 0.15f, pass);
        s.AddCross(glm::vec3(0.0f), 1.0f, c, pass);
    };
    WorldShapes toOverlay;
    everyShape(toOverlay, WorldShapePass::Overlay);
    WorldShapes toDepth;
    everyShape(toDepth, WorldShapePass::DepthTested);
    CHECK_MSG(toOverlay.Vertices().empty() && !toOverlay.OverlayVertices().empty(), "every Add* can go to the overlay");
    CHECK_MSG(toDepth.OverlayVertices().empty() && !toDepth.Vertices().empty(), "and the default is the depth-tested list");
    CHECK_EQ(static_cast<int>(toOverlay.OverlayVertices().size()), static_cast<int>(toDepth.Vertices().size()));

    // ONE ceiling over both lists, so the one buffer the renderer allocates always suffices, and a shape is dropped whole
    // whichever list it was bound for.
    WorldShapes full;
    while (full.Vertices().size() + 4 <= WorldShapes::kMaxVertices / 2) {
        full.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    while (full.Vertices().size() + full.OverlayVertices().size() + 4 <= WorldShapes::kMaxVertices) {
        full.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f), WorldShapePass::Overlay);
    }
    const size_t held = full.Vertices().size() + full.OverlayVertices().size();
    CHECK_MSG(held <= WorldShapes::kMaxVertices && held + 4 > WorldShapes::kMaxVertices, "filled to the one ceiling");
    full.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f), WorldShapePass::DepthTested);
    full.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f), WorldShapePass::Overlay);
    CHECK_MSG(full.Vertices().size() + full.OverlayVertices().size() == held,
              "a box for either list is refused whole when the two together are full");
    CHECK_MSG(full.DroppedVertices() >= 48, "and both are counted: 24 vertices each");
}

void testAppendPutsEachListInItsOwnAndDropsAWholeListThatDoesNotFit() {
    // For a layer that keeps shapes of its own and adds them to the frame's buffer: each source list is all or nothing,
    // because a bare vertex list no longer knows where one shape ends.
    WorldShapes source;
    source.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    source.AddLine(glm::vec3(0.0f), glm::vec3(2.0f), glm::vec4(1.0f), WorldShapePass::Overlay);
    source.AddLine(glm::vec3(0.0f), glm::vec3(3.0f), glm::vec4(1.0f), WorldShapePass::Overlay);

    WorldShapes target;
    target.AddLine(glm::vec3(0.0f), glm::vec3(9.0f), glm::vec4(1.0f));
    target.Append(source);
    CHECK_EQ(static_cast<int>(target.Vertices().size()), 4);
    CHECK_EQ(static_cast<int>(target.OverlayVertices().size()), 4);
    CHECK_MSG(near3(target.Vertices()[1].position, glm::vec3(9.0f)) && near3(target.Vertices()[3].position, glm::vec3(1.0f)),
              "appended after what was there, in order, into the same list");
    CHECK_MSG(near3(target.OverlayVertices()[3].position, glm::vec3(3.0f)), "the overlay into the overlay");
    CHECK_EQ(static_cast<int>(target.LineCount()), 4);
    CHECK_EQ(static_cast<int>(target.DroppedVertices()), 0);

    // Appending a buffer to itself would double it while it is being read: refused as nothing.
    target.Append(target);
    CHECK_EQ(static_cast<int>(target.Vertices().size()), 4);

    // A list that does not fit is dropped WHOLE and counted; the other list is judged on its own.
    WorldShapes crowded;
    while (crowded.Vertices().size() + 4 <= WorldShapes::kMaxVertices) {
        crowded.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    const size_t before = crowded.Vertices().size() + crowded.OverlayVertices().size();
    WorldShapes twoLists;
    twoLists.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));   // 24 vertices, does not fit in 4
    twoLists.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f), WorldShapePass::Overlay);   // 2, does
    crowded.Append(twoLists);
    CHECK_EQ(static_cast<int>(crowded.Vertices().size() + crowded.OverlayVertices().size()), static_cast<int>(before + 2));
    CHECK_MSG(crowded.OverlayVertices().size() == 2, "the list that fitted came in");
    CHECK_EQ(static_cast<int>(crowded.DroppedVertices()), 24);

    // What the source had already refused is carried, so a buffer made from an incomplete one says that it is: this source
    // is nearly full and has refused one box, and everything it HAS fits the destination.
    WorldShapes lossy;
    while (lossy.Vertices().size() + 4 <= WorldShapes::kMaxVertices) {
        lossy.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    lossy.AddBox(glm::vec3(-1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    CHECK_EQ(static_cast<int>(lossy.DroppedVertices()), 24);
    WorldShapes sink;
    sink.Append(lossy);
    CHECK_MSG(sink.Vertices().size() == lossy.Vertices().size(), "the whole list fitted an empty buffer");
    CHECK_EQ(static_cast<int>(sink.DroppedVertices()), 24);

    WorldShapes untouched;
    untouched.Append(WorldShapes{});
    CHECK_MSG(untouched.Empty() && untouched.DroppedVertices() == 0, "appending nothing changes nothing");
}

} // namespace

static void runTests() {
    testALineIsTwoVerticesAndNothingElse();
    testACircleClosesExactlyRatherThanNearly();
    testEveryPointOfACircleIsOnTheCircle();
    testAGroundCircleStaysOnTheGround();
    testACircleInAVerticalPlaneAlsoWorks();
    testTooFewSegmentsBecomeARingRatherThanNothing();
    testAGroundRectIsFourClosedEdgesAtOneHeight();
    testABoxIsTwelveEdges();
    testClearEmptiesTheBufferAndTheDropCount();
    testThePaintIsCarriedPerVertex();
    testPastTheCeilingShapesAreDroppedRatherThanGrowingForever();
    testAShapeThatDoesNotFitIsRefusedWholeRatherThanTruncated();
    testReserveLinesAsksForAWholeShapesRoomAndCountsARefusal();
    testClearAlsoResetsTheDropCount();
    testASphereIsThreeGreatCirclesOnThreeOrthogonalPlanes();
    testACapsuleHasRingsAtItsEndsSidesAlongItsAxisAndCaps();
    testAnOrientedBoxKeepsScaleAndRotation();
    testAnArcStartsAndEndsWhereItWasAsked();
    testAnArrowIsAShaftAndAHeadAndNothingWhenItHasNoLength();
    testACrossIsThreeAxisLinesThroughItsCentre();
    testTheOverlayListIsSeparateFromTheDepthTestedOneAndTheyShareOneCeiling();
    testAppendPutsEachListInItsOwnAndDropsAWholeListThatDoesNotFit();
}

TEST_MAIN("test_worldshapes", 60)
