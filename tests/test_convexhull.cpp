// Convex hulls.
//
// The last shape on the README's list. There is no closed form to check a hull
// against - unlike the heightfield, whose surface is an expression both sides
// can be asked for - so this suite leans on two other things.
//
// STRUCTURAL invariants that hold for every convex polyhedron and for nothing
// else: Euler's V - E + F = 2, and every vertex behind every face plane. A face
// dropped, a face added twice, a merge that left a hole and an inverted winding
// all break one of those, and none of them shows up in a picture.
//
// And the CUBE, which is the one shape whose hull can be written down: eight
// corners in, six faces out, with the six axis-aligned normals. That single
// assertion catches a failed merge (twelve triangles), a missing face, a
// duplicate, and a winding that turned a normal inwards.

#include "core/CollisionHull.hpp"
#include "core/ConvexHull.hpp"
#include "core/ConvexHullCache.hpp"
#include <limits>
#include "TestHarness.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <string>

#include <algorithm>
#include <cmath>
#include <random>
#include <cstring>
#include <vector>

using namespace Supersonic;

namespace {

std::vector<glm::vec3> cubeCorners(float half = 0.5f) {
    std::vector<glm::vec3> points;
    for (int i = 0; i < 8; ++i) {
        points.push_back(glm::vec3((i & 1) ? half : -half,
                                   (i & 2) ? half : -half,
                                   (i & 4) ? half : -half));
    }
    return points;
}

bool nearlyVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) {
    return test::nearly(a.x, b.x, eps) && test::nearly(a.y, b.y, eps) &&
           test::nearly(a.z, b.z, eps);
}

bool hasNormal(const ConvexHull& hull, const glm::vec3& wanted) {
    for (const auto& face : hull.faces()) {
        if (glm::dot(face.normal, wanted) > 0.999f) return true;
    }
    return false;
}

// --- what is not a solid ----------------------------------------------------

void testTooFewPointsIsNotAHull() {
    ConvexHull hull;
    CHECK(!hull.Build({}));
    CHECK(!hull.Build({glm::vec3(0.0f)}));
    CHECK(!hull.Build({glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)}));
    CHECK(!hull.Build({glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)}));
    CHECK_MSG(!hull.valid(), "and a rejected build leaves nothing behind to collide with");
}

void testCollinearPointsAreNotASolid() {
    // A straight line, however many points are on it. The seed search looks for
    // a point off the LINE and finds none.
    std::vector<glm::vec3> line;
    for (int i = 0; i < 12; ++i) line.push_back(glm::vec3(static_cast<float>(i), 0.0f, 0.0f));

    ConvexHull hull;
    CHECK(!hull.Build(line));
}

void testCoplanarPointsAreNotASolid() {
    // A flat sheet is a real thing to ask for and it is not a volume. Building
    // one anyway gives a tetrahedron of zero thickness whose normals are a
    // division by nothing.
    std::vector<glm::vec3> sheet;
    for (int x = 0; x < 4; ++x) {
        for (int z = 0; z < 4; ++z) {
            sheet.push_back(glm::vec3(static_cast<float>(x), 2.0f, static_cast<float>(z)));
        }
    }

    ConvexHull hull;
    CHECK(!hull.Build(sheet));
}

void testCoincidentPointsAreOnePoint() {
    // Four points in two places is two points, and two points are not a solid.
    ConvexHull hull;
    CHECK(!hull.Build({glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
                       glm::vec3(1.0f, 0.0f, 0.0f)}));
}

void testAHullOfNonsenseIsNotAHull() {
    // A NaN in a vertex reaches this from a corrupted file or a script, and a
    // NaN plane makes every "is this point outside" comparison false - so the
    // hull silently stops growing and comes out as whatever the seed was.
    const float nan = std::nanf("");
    std::vector<glm::vec3> points = cubeCorners();
    points.push_back(glm::vec3(nan, nan, nan));

    ConvexHull hull;
    CHECK_MSG(hull.Build(points), "the nonsense is dropped and the rest still builds");
    CHECK_EQ(hull.vertices().size(), size_t{8});
    for (const glm::vec3& vertex : hull.vertices()) {
        CHECK(std::isfinite(vertex.x) && std::isfinite(vertex.y) && std::isfinite(vertex.z));
    }
}

// --- THE shape --------------------------------------------------------------

void testACubeComesBackAsSixFaces() {
    ConvexHull hull;
    CHECK(hull.Build(cubeCorners()));

    CHECK_EQ(hull.vertices().size(), size_t{8});
    CHECK_MSG(hull.faces().size() == 6,
              "six, not twelve: coplanar triangles have to merge or every reference "
              "face is a sliver and a crate rocks on it");
    CHECK_EQ(hull.edges().size(), size_t{12});

    const glm::vec3 axes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                               {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    int found = 0;
    for (const glm::vec3& axis : axes) {
        if (hasNormal(hull, axis)) ++found;
    }
    CHECK_MSG(found == 6, "and each of the six faces points along its own axis, outwards");

    // Every face four-sided, which a merge that stopped half way would not give.
    int quads = 0;
    for (const auto& face : hull.faces()) {
        if (face.count == 4) ++quads;
    }
    CHECK_EQ(quads, 6);
}

void testTheStructuralInvariantsHold() {
    // What a convex polyhedron IS, checked on several shapes rather than argued
    // about. A dropped face, a duplicated one and a merge that left a hole all
    // break one of these and none of them is visible.
    struct Case {
        const char* name;
        std::vector<glm::vec3> points;
    };

    std::vector<Case> cases;
    cases.push_back({"cube", cubeCorners()});
    cases.push_back({"tetrahedron",
                     {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
                      glm::vec3(0.0f, 0.0f, 1.0f)}});

    // A wedge: a cube with one edge collapsed, which is the shape a ramp is.
    cases.push_back({"wedge",
                     {glm::vec3(-1, -1, -1), glm::vec3(1, -1, -1), glm::vec3(1, -1, 1),
                      glm::vec3(-1, -1, 1), glm::vec3(-1, 1, -1), glm::vec3(-1, 1, 1)}});

    // A rough ball, which is where the merge has the least to do and the face
    // count is highest.
    {
        std::vector<glm::vec3> ball;
        for (int i = 0; i < 60; ++i) {
            const float u = static_cast<float>(i) * 0.61803399f;
            const float theta = u * 6.2831853f;
            const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 60.0f;
            const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
            ball.push_back(glm::vec3(std::cos(theta) * radius, y, std::sin(theta) * radius));
        }
        cases.push_back({"ball", ball});
    }

    for (const Case& one : cases) {
        ConvexHull hull;
        CHECK_MSG(hull.Build(one.points), one.name);
        CHECK_MSG(hull.IsConvex(), std::string(one.name) + ": every vertex behind every face");
        CHECK_MSG(hull.SatisfiesEulerFormula(),
                  std::string(one.name) + ": V - E + F must be 2");
    }
}

void testAHullContainsThePointsItWasBuiltFrom() {
    // The other half of convexity, and the one that says the hull is of THESE
    // points rather than of some of them.
    std::vector<glm::vec3> points;
    for (int i = 0; i < 40; ++i) {
        const float t = static_cast<float>(i);
        points.push_back(glm::vec3(std::sin(t) * 2.0f, std::cos(t * 1.7f), std::sin(t * 0.3f) * 3.0f));
    }

    ConvexHull hull;
    CHECK(hull.Build(points));
    CHECK_MSG(hull.residual() < 1e-3f,
              "under the vertex cap the hull contains every point it was given");

    int outside = 0;
    for (const glm::vec3& point : points) {
        for (const auto& face : hull.faces()) {
            if (glm::dot(face.normal, point) > face.offset + 1e-3f) {
                ++outside;
                break;
            }
        }
    }
    CHECK_EQ(outside, 0);
}

void testInteriorPointsChangeNothing() {
    // A hull is of the OUTSIDE. Points inside it are already described and must
    // not become vertices, or a detailed mesh spends its whole vertex budget on
    // geometry nobody can touch.
    std::vector<glm::vec3> points = cubeCorners();
    for (int i = 0; i < 50; ++i) {
        const float t = static_cast<float>(i) * 0.1f;
        points.push_back(glm::vec3(std::sin(t) * 0.2f, std::cos(t) * 0.2f, std::sin(t * 2.0f) * 0.2f));
    }

    ConvexHull hull;
    CHECK(hull.Build(points));
    CHECK_MSG(hull.vertices().size() == 8, "fifty points inside a cube are still a cube");
    CHECK_EQ(hull.faces().size(), size_t{6});
}

// --- the support function SAT is built on -----------------------------------

void testSupportFindsTheFarthestCorner() {
    ConvexHull hull;
    CHECK(hull.Build(cubeCorners(1.0f)));

    CHECK(hull.Support(glm::vec3(1, 0, 0)).x > 0.99f);
    CHECK(hull.Support(glm::vec3(-1, 0, 0)).x < -0.99f);

    const glm::vec3 corner = hull.Support(glm::vec3(1, 1, 1));
    CHECK_MSG(corner.x > 0.99f && corner.y > 0.99f && corner.z > 0.99f,
              "a diagonal direction finds the corner, not a face centre");

    // The projection of the hull onto any axis is bounded by its two supports,
    // which is the only property SAT actually uses.
    const glm::vec3 axis = glm::normalize(glm::vec3(0.3f, -0.8f, 0.5f));
    const float high = glm::dot(hull.Support(axis), axis);
    const float low = glm::dot(hull.Support(-axis), axis);
    int outside = 0;
    for (const glm::vec3& vertex : hull.vertices()) {
        const float along = glm::dot(vertex, axis);
        if (along > high + 1e-4f || along < low - 1e-4f) ++outside;
    }
    CHECK_MSG(outside == 0, "no vertex projects outside the two supports");
}

// --- the cap ----------------------------------------------------------------

void testTheVertexCapIsHonestAboutWhatItCost() {
    // Hull-against-hull SAT tests every pair of edges, so the cost is quadratic
    // in the edge count and an exact hull of a detailed mesh is one nobody can
    // afford to collide. The cap bounds it - and says by how much, rather than
    // leaving "the hull is slightly smaller than the mesh" to be discovered.
    std::vector<glm::vec3> ball;
    for (int i = 0; i < 400; ++i) {
        const float u = static_cast<float>(i) * 0.61803399f;
        const float theta = u * 6.2831853f;
        const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 400.0f;
        const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
        ball.push_back(glm::vec3(std::cos(theta) * radius, y, std::sin(theta) * radius));
    }

    ConvexHull hull;
    CHECK(hull.Build(ball));
    CHECK_MSG(hull.vertices().size() <= ConvexHull::kMaxVertices,
              "the cap is a cap");
    CHECK_MSG(hull.residual() > 0.0f,
              "four hundred points on a sphere do not fit in sixty-four, and it says so");
    CHECK_MSG(hull.residual() < 0.1f,
              "but farthest-first ordering keeps what is left small");
    CHECK(hull.IsConvex());
    CHECK(hull.SatisfiesEulerFormula());
}

void testAHullIsTheSameHullTwice() {
    // Determinism. A collider that came out differently on two runs would put
    // the recorded-input tests and the fixed-step replay out of step with each
    // other for reasons nobody could see.
    const std::vector<glm::vec3> points = cubeCorners(1.5f);

    ConvexHull first;
    ConvexHull second;
    CHECK(first.Build(points));
    CHECK(second.Build(points));

    CHECK_EQ(first.vertices().size(), second.vertices().size());
    CHECK_EQ(first.faces().size(), second.faces().size());

    int different = 0;
    for (size_t i = 0; i < first.vertices().size(); ++i) {
        if (first.vertices()[i] != second.vertices()[i]) ++different;
    }
    CHECK_MSG(different == 0, "the same points give the same hull, vertex for vertex");
}

// --- colliding one --------------------------------------------------------
//
// The DIFFERENTIAL check the rest of this file cannot give. A hull built from a
// cube's eight corners is an oriented box, and there is already a box path that
// is tested and trusted - so the hull path has to agree with it. That is a
// stronger statement than any expected value worked out by hand, because it
// compares against code whose own answers were checked against hand-worked
// numbers years of commits ago.

static CollisionSAT::Obb boxAt(const glm::vec3& centre, const glm::vec3& halfExtent,
                               const glm::mat3& axes = glm::mat3(1.0f)) {
    CollisionSAT::Obb box;
    box.centre = centre;
    box.halfExtent = halfExtent;
    box.axes = axes;
    return box;
}

static void compareWithTheBoxPath(const CollisionSAT::Obb& a, const CollisionSAT::Obb& b,
                                  const char* what) {
    const CollisionSAT::Manifold fromBoxes = CollisionSAT::CollideObbObb(a, b);
    const CollisionSAT::Manifold fromHulls = CollisionHull::CollideHullHull(
        CollisionHull::InstanceFromObb(a), CollisionHull::InstanceFromObb(b));

    CHECK_MSG(fromBoxes.colliding == fromHulls.colliding,
              std::string(what) + ": the two paths must agree that they touch at all");
    if (!fromBoxes.colliding || !fromHulls.colliding) return;

    CHECK_MSG(glm::dot(fromBoxes.normal, fromHulls.normal) > 0.99f,
              std::string(what) + ": and on which way to push");
    CHECK_MSG(test::nearly(fromBoxes.MaxPenetration(), fromHulls.MaxPenetration(), 1e-3f),
              std::string(what) + ": and on how far");
}

void testAHullOfACubeCollidesLikeABox() {
    // Face to face, which is the case a manifold has to produce four points for.
    compareWithTheBoxPath(boxAt(glm::vec3(0.0f), glm::vec3(0.5f)),
                          boxAt(glm::vec3(0.0f, 0.9f, 0.0f), glm::vec3(0.5f)),
                          "flat on flat");

    // Offset, so the clipped patch is a rectangle rather than the whole face.
    compareWithTheBoxPath(boxAt(glm::vec3(0.0f), glm::vec3(0.5f)),
                          boxAt(glm::vec3(0.35f, 0.9f, -0.2f), glm::vec3(0.5f)),
                          "flat on flat, offset");

    // A corner into a face.
    const glm::mat3 tilted = glm::mat3(glm::rotate(glm::mat4(1.0f), 0.6f,
                                                   glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f))));
    compareWithTheBoxPath(boxAt(glm::vec3(0.0f), glm::vec3(0.5f)),
                          boxAt(glm::vec3(0.1f, 1.0f, 0.05f), glm::vec3(0.5f), tilted),
                          "corner into a face");

    // Apart, which both must agree about.
    compareWithTheBoxPath(boxAt(glm::vec3(0.0f), glm::vec3(0.5f)),
                          boxAt(glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0.5f)),
                          "nowhere near");

    // Different sizes, so neither path can be right by symmetry alone.
    compareWithTheBoxPath(boxAt(glm::vec3(0.0f), glm::vec3(2.0f, 0.25f, 2.0f)),
                          boxAt(glm::vec3(0.3f, 0.6f, -0.4f), glm::vec3(0.4f)),
                          "a crate on a slab");
}

void testAFaceContactIsAPatchAndNotAPoint() {
    // Four points, not one. A crate held by a single spot in its own footprint
    // is free to rotate about it, and does - which is the whole reason a
    // manifold carries more than one point.
    const CollisionSAT::Manifold hit = CollisionHull::CollideHullHull(
        CollisionHull::InstanceFromObb(boxAt(glm::vec3(0.0f), glm::vec3(0.5f))),
        CollisionHull::InstanceFromObb(boxAt(glm::vec3(0.0f, 0.9f, 0.0f), glm::vec3(0.5f))));

    CHECK(hit.colliding);
    CHECK_MSG(hit.pointCount == 4,
              "a flat face resting on a flat face is a patch, and a merged hull face "
              "is what makes it one - a triangulated hull gives a sliver");
    CHECK(nearlyVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
    CHECK_NEAR(hit.MaxPenetration(), 0.1f);
}

void testTheReferenceFaceIsTheOneFacingTheOtherShape() {
    // A hull has TWO faces for every axis - the top and the bottom of a slab
    // both answer to Y - and the axis search flips a normal to point from one
    // shape toward the other, so the face that won the axis may be the one
    // facing away.
    //
    // Trusting it put the reference plane at the BOTTOM of a slab: every
    // clipped point measured a metre behind it, all of them were dropped, and a
    // crate fell through a floor the SAT had correctly reported it was standing
    // on. The pair of hulls has to be UNEVEN for it to show - a centred unit
    // cube against another has its faces in an order that happens to be right.
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(0.5f)));

    glm::mat3 slabBasis(1.0f);
    slabBasis[0] = glm::vec3(6.0f, 0.0f, 0.0f);
    slabBasis[2] = glm::vec3(0.0f, 0.0f, 6.0f);

    CollisionHull::Instance slab;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), slabBasis, slab));

    CollisionHull::Instance crate;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f, 0.9f, 0.0f), glm::mat3(1.0f), crate));

    // BOTH orders. The broadphase sorts its proxies, so which of the two is A
    // is not something the narrowphase gets to choose - and the bug only
    // appeared in one of them.
    const CollisionSAT::Manifold upward = CollisionHull::CollideHullHull(slab, crate);
    CHECK(upward.colliding);
    CHECK_MSG(upward.pointCount == 4,
              "a crate on a slab is a four-point face contact, not an empty manifold");
    CHECK(nearlyVec(upward.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
    CHECK_NEAR(upward.MaxPenetration(), 0.1f);

    const CollisionSAT::Manifold downward = CollisionHull::CollideHullHull(crate, slab);
    CHECK(downward.colliding);
    CHECK_MSG(downward.pointCount == 4, "and the same pair the other way round");
    CHECK(nearlyVec(downward.normal, glm::vec3(0.0f, -1.0f, 0.0f)));
    CHECK_NEAR(downward.MaxPenetration(), 0.1f);
}

void testACrateJustAboveASlabIsCaughtByItsWholeFace() {
    // The same pair a centimetre apart, inside the speculative margin: a crate
    // about to land. It has to be caught by its whole bottom face. Caught at one
    // point it is turned by the catch, and the Magic Portals spike watched a
    // crate riding a sinking platform tip a quarter of a radian that way, a kick
    // at a time.
    //
    // Apart, an edge axis of two axis-aligned hulls points exactly where the
    // face axis does - the crate's x edge crossed with the slab's z edge is y -
    // and the face bias used to MULTIPLY the overlap, so a negative one came out
    // more negative and the edge took the tie. Edge against edge is one point,
    // at whichever pair of edges the loop reached first.
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(0.5f)));

    glm::mat3 slabBasis(1.0f);
    slabBasis[0] = glm::vec3(6.0f, 0.0f, 0.0f);
    slabBasis[2] = glm::vec3(0.0f, 0.0f, 6.0f);

    CollisionHull::Instance slab;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), slabBasis, slab));

    CollisionHull::Instance crate;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f, 1.01f, 0.0f), glm::mat3(1.0f), crate));

    // Both orders, as above.
    const struct {
        const CollisionHull::Instance& a;
        const CollisionHull::Instance& b;
        float up;
        const char* what;
    } orders[] = {{slab, crate, 1.0f, "slab then crate"}, {crate, slab, -1.0f, "crate then slab"}};
    for (const auto& order : orders) {
        const CollisionSAT::Manifold hovering = CollisionHull::CollideHullHull(order.a, order.b, 0.05f);
        CHECK_MSG(hovering.colliding && hovering.speculative,
                  std::string(order.what) + ": inside the margin and apart");
        CHECK_MSG(hovering.pointCount == 4,
                  std::string(order.what) + ": four points, the face, not " +
                      std::to_string(hovering.pointCount));
        CHECK(nearlyVec(hovering.normal, glm::vec3(0.0f, order.up, 0.0f)));
        // Every point, rather than MaxPenetration(), which floors at zero.
        bool allAtTheGap = hovering.pointCount > 0;
        for (int i = 0; i < hovering.pointCount; ++i) {
            allAtTheGap = allAtTheGap && test::nearly(hovering.points[i].penetration, -0.01f, 1e-5f);
        }
        CHECK_MSG(allAtTheGap, std::string(order.what) + ": every point a centimetre apart");

        glm::vec3 centroid(0.0f);
        for (int i = 0; i < hovering.pointCount; ++i) centroid += hovering.points[i].position;
        if (hovering.pointCount > 0) centroid /= static_cast<float>(hovering.pointCount);
        CHECK_MSG(std::fabs(centroid.x) < 1e-4f && std::fabs(centroid.z) < 1e-4f,
                  std::string(order.what) + ": held under its middle, not at an edge");
    }
}

void testAWedgeRestsOnItsSlope() {
    // The shape hulls exist for. A ramp is one convex solid and was three or
    // four boxes that never quite fit.
    std::vector<glm::vec3> wedge = {
        glm::vec3(-1, 0, -1), glm::vec3(1, 0, -1), glm::vec3(1, 0, 1), glm::vec3(-1, 0, 1),
        glm::vec3(-1, 1, -1), glm::vec3(-1, 1, 1),
    };
    ConvexHull hull;
    CHECK(hull.Build(wedge));

    CollisionHull::Instance placed;
    CHECK(CollisionHull::MakeInstance(hull, glm::vec3(0.0f), glm::mat3(1.0f), placed));

    // A ball resting on the sloped face.
    //
    // The face runs from the top edge at x = -1, y = 1 down to the bottom edge
    // at x = +1, y = 0 - a fall of one over a run of two - so its normal is
    // (1, 2, 0) normalised and NOT the forty-five degrees the corner points
    // suggest at a glance.
    const glm::vec3 slope = glm::normalize(glm::vec3(1.0f, 2.0f, 0.0f));
    const glm::vec3 surface(0.0f, 0.5f, 0.0f);
    const glm::vec3 centre = surface + slope * 0.4f;

    const CollisionSAT::Manifold hit =
        CollisionHull::CollideCapsuleHull(centre, centre, 0.5f, placed);

    CHECK_MSG(hit.colliding, "a ball on the slope is touching it");
    CHECK_MSG(glm::dot(hit.normal, slope) > 0.9f,
              "and is held along the SLOPE rather than straight up, which is the whole "
              "difference between a wedge and the box that contains it");
    CHECK_NEAR(hit.MaxPenetration(), 0.1f);
}

void testAHullSquashedOnOneAxisCollidesAsWhatItLooksLike() {
    // The one collider for which a non-uniform scale is exact. A sphere has to
    // collapse to one radius and a capsule to one; a linear transform of a
    // convex set is still convex, so a hull simply is the shape it is drawn as.
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(1.0f)));

    glm::mat3 squashed(1.0f);
    squashed[1] = glm::vec3(0.0f, 0.25f, 0.0f);   // a quarter as tall

    CollisionHull::Instance placed;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), squashed, placed));

    // Its top is now at 0.25, not 1. A ball whose bottom is at 0.3 misses it...
    const glm::vec3 high(0.0f, 0.8f, 0.0f);
    CHECK_MSG(!CollisionHull::CollideCapsuleHull(high, high, 0.5f, placed).colliding,
              "a squashed hull does not collide as the box it used to be");

    // ...and one whose bottom is at 0.2 does not.
    const glm::vec3 low(0.0f, 0.7f, 0.0f);
    const CollisionSAT::Manifold hit =
        CollisionHull::CollideCapsuleHull(low, low, 0.5f, placed);
    CHECK(hit.colliding);
    CHECK_MSG(nearlyVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)),
              "and its face normal still points out of the face, which is what the "
              "inverse transpose is for");
}

void testACapsuleLyingOnAFaceIsHeldAtBothEnds() {
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(1.0f)));
    CollisionHull::Instance placed;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), glm::mat3(1.0f), placed));

    // Lying across the top face, well inside it.
    const CollisionSAT::Manifold hit = CollisionHull::CollideCapsuleHull(
        glm::vec3(-0.6f, 1.4f, 0.0f), glm::vec3(0.6f, 1.4f, 0.0f), 0.5f, placed);

    CHECK(hit.colliding);
    CHECK_MSG(hit.pointCount == 2,
              "held at both ends, or it rocks end over end about a single point in "
              "the middle with nothing anywhere else to resist");
    CHECK(nearlyVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
}

void testABodyInsideAHullIsPushedOut() {
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(1.0f)));
    CollisionHull::Instance placed;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), glm::mat3(1.0f), placed));

    // Nearest the +y face, so that is the way out.
    const glm::vec3 buried(0.0f, 0.7f, 0.0f);
    bool inside = false;
    const glm::vec3 surface = CollisionHull::ClosestPointOnHull(placed, buried, inside);
    CHECK_MSG(inside, "a point within the hull knows it is within the hull");
    CHECK_MSG(nearlyVec(surface, glm::vec3(0.0f, 1.0f, 0.0f), 1e-3f),
              "and the way out is the face it is nearest to leaving through");

    const CollisionSAT::Manifold hit =
        CollisionHull::CollideCapsuleHull(buried, buried, 0.25f, placed);
    CHECK(hit.colliding);
    CHECK_MSG(glm::dot(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)) > 0.9f, "pushed upwards");
    CHECK_MSG(hit.MaxPenetration() > 0.25f, "by more than its own radius, since it is inside");
}

void testCollidingAgainstNothingIsNotACrash() {
    // An invalid hull is what a collider built on a flat sheet or a handful of
    // points comes out as, and it has to collide with nothing rather than read
    // past the end of an empty face list.
    ConvexHull empty;
    CHECK(!empty.Build({glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)}));

    CollisionHull::Instance broken;
    CHECK_MSG(!CollisionHull::MakeInstance(empty, glm::vec3(0.0f), glm::mat3(1.0f), broken),
              "an invalid hull cannot be placed");

    CHECK(!CollisionHull::CollideHullHull(broken, broken).colliding);
    CHECK(!CollisionHull::CollideCapsuleHull(glm::vec3(0.0f), glm::vec3(0.0f), 1.0f,
                                             broken).colliding);

    // And a basis with no volume, which is a collider scaled to nothing.
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners()));
    glm::mat3 flattened(1.0f);
    flattened[1] = glm::vec3(0.0f);
    CollisionHull::Instance squashed;
    CHECK_MSG(!CollisionHull::MakeInstance(cube, glm::vec3(0.0f), flattened, squashed),
              "a hull with no thickness has no outside to be on");
}

void testInvalidateDropsOnlyTheHullsBuiltFromThatFile() {
    // Re-uploading an edited mesh moves what you SEE. Without this the hull
    // stays as it was, so the object looks edited and behaves as though it is
    // not - and nothing on screen says which of the two is lying.
    ConvexHullCache cache;

    const ConvexDecomposition* fromFile = cache.Get("", "assets/models/monument.gltf");
    const ConvexDecomposition* fromPrimitive = cache.Get("Cube", "");
    CHECK_MSG(fromFile != nullptr, "the fixture must build a hull");
    CHECK_MSG(fromPrimitive != nullptr, "a primitive must build one too");
    CHECK_EQ(cache.size(), size_t{2});

    CHECK_EQ(cache.Invalidate("assets/models/monument.gltf"), size_t{1});
    CHECK_EQ(cache.size(), size_t{1});
    CHECK_MSG(cache.Get("Cube", "") != nullptr,
              "a hull from somewhere else must not be dropped with it");

    // The watcher reports textures, meshes, materials and sounds, so this is
    // handed paths of every kind and most of them are nothing to do with hulls.
    CHECK_EQ(cache.Invalidate("assets/textures/floor_tiles.png"), size_t{0});
    CHECK_EQ(cache.Invalidate(""), size_t{0});
}

void testATrimKeepsWhatTheLastStepUsed() {
    // Trim used to drop EVERYTHING once the map reached its cap. A scene that
    // referenced the cap's worth of hulls - broken references count, since a
    // failed build is cached too - therefore emptied the cache at the top of
    // every step and rebuilt every hull, from disk, inside the step, forever.
    // A trim past the cap now keeps what the previous step asked for.
    ConvexHullCache cache;
    const ConvexDecomposition* cube = cache.Get("Cube", "");
    CHECK_MSG(cube != nullptr, "a primitive must build a hull");
    for (size_t i = 1; i < ConvexHullCache::kMaxHulls; ++i) {
        CHECK(cache.Get("NotAPrimitive" + std::to_string(i), "") == nullptr);
    }
    CHECK_EQ(cache.size(), ConvexHullCache::kMaxHulls);

    // A step begins. Everything was asked for since the last trim, so the cap
    // being reached drops nothing: these are what the scene uses.
    cache.Trim();
    CHECK_EQ(cache.size(), ConvexHullCache::kMaxHulls);

    // This step asks for the cube and nothing else.
    CHECK(cache.Get("Cube", "") == cube);

    // The next step's trim keeps the cube and drops the rest.
    cache.Trim();
    CHECK_EQ(cache.size(), size_t{1});
    CHECK_MSG(cache.Get("Cube", "") == cube, "and the cube is the same node, not a rebuild");

    // Below the cap a trim is free: nothing goes however old it is.
    cache.Trim();
    cache.Trim();
    CHECK_EQ(cache.size(), size_t{1});
}

void testTiedContactsKeepTheirOrderWhenTheSwitchIsOn() {
    // A hull resting flat on another gives every clipped point the same depth, the
    // solver keeps the first four after the sort, and std::sort leaves the order of
    // equal elements to the C++ library: libstdc++ reorders them above sixteen
    // candidates, MSVC above thirty-two. With stableContactOrder on, ties keep the
    // order the clip produced them in - the same everywhere.
    std::vector<CollisionHull::ContactCandidate> items(24);
    for (size_t i = 0; i < items.size(); ++i) {
        items[i].position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
        items[i].penetration = 0.25f;
    }
    items[5].penetration = 0.5f;
    items[17].penetration = 0.5f;

    auto stable = items;
    CollisionHull::SortContactCandidates(stable.data(), static_cast<int>(stable.size()), true);
    std::vector<float> order;
    for (const auto& item : stable) order.push_back(item.position.x);
    std::vector<float> expected{5, 17};
    for (int i = 0; i < 24; ++i) {
        if (i != 5 && i != 17) expected.push_back(static_cast<float>(i));
    }
    CHECK_MSG(order == expected, "deepest first, and every tie in the order it arrived");

    // The default is still std::sort: deepest first and nothing lost, with the order
    // among ties left to the library - so only the properties are pinned.
    auto sorted = items;
    CollisionHull::SortContactCandidates(sorted.data(), static_cast<int>(sorted.size()), false);
    bool nonIncreasing = true;
    for (size_t i = 1; i < sorted.size(); ++i) {
        if (sorted[i].penetration > sorted[i - 1].penetration) nonIncreasing = false;
    }
    CHECK_MSG(nonIncreasing, "the default order is deepest first");
    CHECK(sorted[0].penetration == 0.5f && sorted[1].penetration == 0.5f);
    float sumX = 0.0f;
    for (const auto& item : sorted) sumX += item.position.x;
    CHECK_NEAR(sumX, 276.0f);   // 0 + 1 + ... + 23: a permutation, nothing lost or repeated

    // A depth that is not a number goes last in both, so the predicate stays an
    // ordering with one in the data.
    for (const bool useStable : {false, true}) {
        auto withNaN = items;
        withNaN[3].penetration = std::numeric_limits<float>::quiet_NaN();
        CollisionHull::SortContactCandidates(withNaN.data(), static_cast<int>(withNaN.size()), useStable);
        CHECK_MSG(std::isnan(withNaN.back().penetration), "a NaN depth is last");
        CHECK(withNaN[0].penetration == 0.5f);
    }
}

// The all-pairs loop DeduplicatePoints replaced, copied verbatim: the grid version is
// held to producing the same points in the same order, bit for bit.
std::vector<glm::vec3> referenceDeduplicate(const std::vector<glm::vec3>& points) {
    std::vector<glm::vec3> unique;
    unique.reserve(points.size());
    for (const glm::vec3& point : points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) continue;
        bool seen = false;
        for (const glm::vec3& kept : unique) {
            if (glm::dot(kept - point, kept - point) < 1.0e-12f) {
                seen = true;
                break;
            }
        }
        if (!seen) unique.push_back(point);
    }
    return unique;
}

bool sameBits(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::vec3)) == 0);
}

void testTheGridDeduplicationKeepsTheSamePointsInTheSameOrder() {
    // A mesh has one vertex per corner per face, so a hull builder is handed the
    // same point many times over, plus points a rounding error apart, plus the odd
    // NaN. The grid has to drop exactly what the all-pairs loop dropped, and keep
    // the first of each group, whatever the scale and however the points cluster.
    std::mt19937 rng(20261105);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);

    struct Case { const char* name; size_t count; float scale; float jitter; };
    const Case cases[] = {
        {"a few points, below the grid threshold", 40, 1.0f, 0.0f},
        {"just past the threshold",                70, 1.0f, 5.0e-7f},
        {"unit cloud, exact duplicates",         2000, 1.0f, 0.0f},
        {"unit cloud, jitter under the tolerance", 2000, 1.0f, 8.0e-7f},
        {"jitter at the tolerance",              2000, 1.0f, 1.0e-6f},
        {"jitter just over it",                  2000, 1.0f, 1.5e-6f},
        {"jitter at several cell widths",        2000, 1.0f, 4.0e-6f},
        {"a tiny cloud, everything close",       2000, 1.0e-5f, 5.0e-7f},
        {"a large offset, where floats are coarse", 2000, 1.0e5f, 0.0f},
        {"a mesh-sized cloud",                  30000, 50.0f, 1.0e-6f},
    };

    for (const Case& c : cases) {
        std::vector<glm::vec3> cloud;
        cloud.reserve(c.count);
        for (size_t i = 0; i < c.count; ++i) {
            // Draw from a pool a fifth the size so duplicates and near-duplicates are common.
            if (!cloud.empty() && (rng() % 5) != 0) {
                glm::vec3 p = cloud[rng() % cloud.size()];
                // One draw a statement, z first: the order GCC took, which this suite ran under (tools/draw_order.py).
                const float z = unit(rng);
                const float y = unit(rng);
                const float x = unit(rng);
                p += glm::vec3(x, y, z) * c.jitter;
                cloud.push_back(p);
            } else {
                const float z = unit(rng);
                const float y = unit(rng);
                const float x = unit(rng);
                cloud.push_back(glm::vec3(x, y, z) * c.scale);
            }
        }
        // Non-finite points are skipped, wherever they sit.
        cloud.insert(cloud.begin() + static_cast<std::ptrdiff_t>(cloud.size() / 3),
                     glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f));
        cloud.push_back(glm::vec3(std::numeric_limits<float>::infinity(), 1.0f, 1.0f));

        const auto expected = referenceDeduplicate(cloud);
        const auto actual = DeduplicatePoints(cloud);
        CHECK_MSG(sameBits(expected, actual),
                  std::string(c.name) + ": " + std::to_string(actual.size()) + " points against " +
                      std::to_string(expected.size()) + " from the all-pairs loop");
    }

    // The empty and the single point, and a cloud past the grid's range, which falls
    // back to the loop rather than overflowing a cell index.
    CHECK(DeduplicatePoints({}).empty());
    CHECK_EQ(DeduplicatePoints({glm::vec3(1.0f)}).size(), size_t{1});
    std::vector<glm::vec3> huge;
    for (int i = 0; i < 100; ++i) huge.push_back(glm::vec3(1.0e15f + static_cast<float>(i % 7) * 1.0e9f, 0.0f, 0.0f));
    CHECK_MSG(sameBits(referenceDeduplicate(huge), DeduplicatePoints(huge)),
              "coordinates beyond the grid's range take the all-pairs path and agree with it");
}

void testAMirroredHullIsTheSameSolidSeenInAMirror() {
    // A collider scaled by a NEGATIVE amount on one axis (or three) is its own mirror image. Its corners then wind the other way round the
    // face normal, which the inverse transpose keeps pointing out of the solid, and the test of whether a point over a face is inside that
    // face's polygon read the winding to say which side of each edge is "in": a mirrored face had no interior, every point over it was
    // "outside" and its nearest point was on an edge. A sphere or a capsule against a mirrored hull then found the surface late (X1's shape
    // casts tunnelled through one), and a body buried in it was pushed out along an edge. The property held here is the plain one: the mirror
    // image of a hull answers every query as the hull does, mirrored.
    std::vector<glm::vec3> wedge = {
        glm::vec3(-1, 0, -1), glm::vec3(1, 0, -1), glm::vec3(1, 0, 1), glm::vec3(-1, 0, 1),
        glm::vec3(-1, 1, -1), glm::vec3(-1, 1, 1),
    };
    ConvexHull hull;
    CHECK(hull.Build(wedge));

    const glm::vec3 origin(0.3f, -0.2f, 0.5f);
    const glm::mat3 basis(glm::vec3(1.2f, 0.1f, 0.0f), glm::vec3(0.0f, 0.9f, 0.2f), glm::vec3(-0.1f, 0.0f, 1.4f));
    CollisionHull::Instance plain;
    CHECK(CollisionHull::MakeInstance(hull, origin, basis, plain));
    CHECK(glm::determinant(plain.basis) > 0.0f);

    int checked = 0;
    const glm::mat3 mirrors[] = {glm::mat3(glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)),
                                 glm::mat3(glm::vec3(1, 0, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1)),
                                 glm::mat3(glm::vec3(-1, 0, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, -1))};
    for (const glm::mat3& mirror : mirrors) {
        CollisionHull::Instance mirrored;
        CHECK(CollisionHull::MakeInstance(hull, mirror * origin, mirror * basis, mirrored));
        CHECK_MSG(glm::determinant(mirrored.basis) < 0.0f, "the placement really is a mirror image");

        // Points over the faces' interiors, over edges, beside corners and buried, each asked of the hull and of its mirror image.
        const glm::vec3 probes[] = {glm::vec3(0.4f, 2.5f, 0.3f), glm::vec3(0.5f, 1.4f, 1.1f), glm::vec3(-2.0f, 0.6f, 0.4f),
                                    glm::vec3(2.4f, -0.3f, 0.1f), glm::vec3(0.2f, -1.5f, 0.2f), glm::vec3(0.6f, 0.15f, 0.4f),
                                    glm::vec3(0.45f, 0.35f, 0.5f), glm::vec3(3.0f, 3.0f, 3.0f)};
        for (const glm::vec3& probe : probes) {
            bool insidePlain = false;
            bool insideMirrored = false;
            const glm::vec3 expected = mirror * CollisionHull::ClosestPointOnHull(plain, mirror * probe, insidePlain);
            // The mirror is its own inverse (a diagonal of plus and minus ones), so mirroring the probe asks the mirrored hull the plain hull's question.
            const glm::vec3 got = CollisionHull::ClosestPointOnHull(mirrored, probe, insideMirrored);
            CHECK_MSG(insidePlain == insideMirrored, "inside is inside in a mirror");
            CHECK_MSG(nearlyVec(got, expected, 1e-4f), "the nearest point of the mirror image is the mirror image of the nearest point");
            ++checked;
        }
    }
    CHECK_EQ(checked, 24);

    // And the consequence a solid body meets: a ball on the top of a mirrored cube is held up by its face, not by an edge of it.
    ConvexHull cube;
    CHECK(cube.Build(cubeCorners(1.0f)));
    CollisionHull::Instance flipped;
    CHECK(CollisionHull::MakeInstance(cube, glm::vec3(0.0f), glm::mat3(glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)), flipped));
    const CollisionSAT::Manifold hit = CollisionHull::CollideCapsuleHull(glm::vec3(0.2f, 1.3f, 0.1f), glm::vec3(0.2f, 1.3f, 0.1f), 0.5f, flipped);
    CHECK(hit.colliding);
    CHECK_MSG(nearlyVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)), "it is pushed straight up, as it is off the unmirrored cube");
    CHECK_NEAR(hit.MaxPenetration(), 0.2f);
}

void runTests() {
    testTooFewPointsIsNotAHull();
    testInvalidateDropsOnlyTheHullsBuiltFromThatFile();
    testATrimKeepsWhatTheLastStepUsed();
    testCollinearPointsAreNotASolid();
    testCoplanarPointsAreNotASolid();
    testCoincidentPointsAreOnePoint();
    testAHullOfNonsenseIsNotAHull();

    testACubeComesBackAsSixFaces();
    testTheStructuralInvariantsHold();
    testAHullContainsThePointsItWasBuiltFrom();
    testInteriorPointsChangeNothing();

    testSupportFindsTheFarthestCorner();

    testAHullOfACubeCollidesLikeABox();
    testAFaceContactIsAPatchAndNotAPoint();
    testTheReferenceFaceIsTheOneFacingTheOtherShape();
    testACrateJustAboveASlabIsCaughtByItsWholeFace();
    testAWedgeRestsOnItsSlope();
    testAHullSquashedOnOneAxisCollidesAsWhatItLooksLike();
    testACapsuleLyingOnAFaceIsHeldAtBothEnds();
    testABodyInsideAHullIsPushedOut();
    testAMirroredHullIsTheSameSolidSeenInAMirror();
    testCollidingAgainstNothingIsNotACrash();

    testTheVertexCapIsHonestAboutWhatItCost();
    testAHullIsTheSameHullTwice();
    testTiedContactsKeepTheirOrderWhenTheSwitchIsOn();
    testTheGridDeduplicationKeepsTheSamePointsInTheSameOrder();
}

} // namespace

TEST_MAIN("test_convexhull", 230)
