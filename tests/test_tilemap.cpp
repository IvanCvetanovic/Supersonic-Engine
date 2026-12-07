// Regression tests for tilemaps.
//
// A tilemap fails legibly, which is the worst way to fail: the map draws, in
// the right place, with the wrong tiles in it. A row counted from the bottom
// draws the level upside down and looks like the author's mistake. A flip that
// swaps the wrong axis mirrors a staircase into a ramp. A texture corner off by
// one atlas row shows the tile below the one asked for. None of those is an
// error anyone attributes to the engine, so each is pinned here as a number.
//
// And the half that is not geometry: which maps need uploading, which need
// replacing and which should stop drawing. A MeshRegistry needs a device and no
// suite can build one, so the sync runs here against a fake that records what
// it was asked to do - the same arrangement the resource signature and the
// shadow cache use.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TiledImport.hpp"
#include "core/TilemapSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

TilemapComponent grid(uint32_t width, uint32_t height, uint32_t atlasColumns = 4,
                      uint32_t atlasRows = 4) {
    TilemapComponent map;
    map.atlasColumns = atlasColumns;
    map.atlasRows = atlasRows;
    map.Resize(width, height);
    return map;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }
bool near(const glm::vec2& a, const glm::vec2& b) { return near(a.x, b.x) && near(a.y, b.y); }
bool near(const glm::vec3& a, const glm::vec3& b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}

// The one quad a single-cell bake produces, by corner. GenerateQuad's order:
// bottom-left, bottom-right, top-right, top-left.
struct Quad {
    Vertex bottomLeft, bottomRight, topRight, topLeft;
};

Quad quadOf(const MeshData& mesh, size_t index) {
    const size_t base = index * 4;
    return Quad{mesh.vertices[base], mesh.vertices[base + 1], mesh.vertices[base + 2],
                mesh.vertices[base + 3]};
}

// Stands in for MeshRegistry. Records every call so a test can say not only
// what state the registry ended in but what it cost to get there.
struct FakeMeshes {
    std::map<std::string, uint32_t> lookup;
    uint32_t nextId{7};   // not zero: zero is the cube in the real one
    std::vector<std::string> calls;

    uint32_t Find(const std::string& key) const {
        const auto it = lookup.find(key);
        return it == lookup.end() ? TilemapComponent::kNoMesh : it->second;
    }
    uint32_t Upload(const std::string& key, const MeshData& data) {
        calls.push_back("upload " + key + " " + std::to_string(data.indices.size() / 6));
        const uint32_t id = nextId++;
        lookup[key] = id;
        return id;
    }
    bool Replace(uint32_t id, const MeshData& data) {
        calls.push_back("replace " + std::to_string(id) + " " +
                        std::to_string(data.indices.size() / 6));
        return true;
    }

    // No Invalidate on purpose. The sync must never drop a map's mesh: the
    // registry never recycles an id, so dropping and re-uploading would grow
    // it by a slot per empty-and-refill. A Sync that reached for one would
    // fail to compile against this fake, which is the point.

    // Never indexes past the end. A mutation that drops a call leaves the
    // list one short, and a test that then read `calls[1]` would abort on
    // the debug runtime's bounds check rather than fail on its own message -
    // which is a catch, but the wrong kind: it reads as a crash in the code
    // under test and prints nothing about what was expected.
    std::string call(size_t index) const {
        return index < calls.size() ? calls[index] : "(no such call)";
    }
    std::string last() const { return calls.empty() ? "(no calls)" : calls.back(); }
};

} // namespace

// --- the component -----------------------------------------------------------

static void testAFreshMapIsEmptyEverywhereAndDrawsNothing() {
    TilemapComponent map;
    CHECK_EQ(map.cellCount(), 256u);
    CHECK_MSG(map.cells.empty(), "no allocation until something is written");
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(0, 0)), "an unwritten cell reads as empty");
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(99, 99)), "and so does one outside the map");

    MeshData mesh;
    CHECK_MSG(!TilemapSystem::Bake(map, mesh), "nothing to draw is a false, not a mesh");
    CHECK_MSG(mesh.empty(), "and the output is left empty, never the cube");
}

static void testSetGrowsTheVectorAndRefusesTheOutside() {
    TilemapComponent map;
    CHECK(map.Set(3, 2, 5));
    CHECK_EQ(map.cells.size(), size_t{256});
    CHECK_EQ(map.At(3, 2), 5);
    CHECK_MSG(!map.Set(16, 0, 1), "column 16 of a 16-wide map is outside it");
    CHECK_MSG(!map.Set(0, 16, 1), "and so is row 16");
}

static void testACellPacksItsIndexAndFlips() {
    const int32_t plain = TilemapComponent::MakeCell(12);
    CHECK_EQ(TilemapComponent::AtlasIndex(plain), 12u);
    CHECK(!TilemapComponent::FlipH(plain));
    CHECK(!TilemapComponent::FlipV(plain));
    CHECK(!TilemapComponent::IsEmpty(plain));

    const int32_t both = TilemapComponent::MakeCell(12, true, true);
    CHECK_EQ(TilemapComponent::AtlasIndex(both), 12u);
    CHECK(TilemapComponent::FlipH(both));
    CHECK(TilemapComponent::FlipV(both));
    CHECK_MSG(both > 0, "a flipped cell is still a non-negative number, so still one integer in a file");

    CHECK_MSG(!TilemapComponent::FlipH(TilemapComponent::kEmpty),
              "an empty cell has no flips, whatever its bits say");
}

static void testResizeKeepsWhatStillFits() {
    TilemapComponent map = grid(4, 3);
    map.Set(0, 0, 1);
    map.Set(3, 0, 2);   // last column, will be cut
    map.Set(1, 2, 3);   // last row, will be cut
    map.Set(2, 1, 4);   // survives

    map.Resize(3, 2);
    CHECK_EQ(map.width, 3u);
    CHECK_EQ(map.height, 2u);
    CHECK_EQ(map.cells.size(), size_t{6});
    CHECK_EQ(map.At(0, 0), 1);
    CHECK_MSG(map.At(2, 1) == 4, "a cell inside both sizes is where it was, not shifted by the width change");
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(2, 0)),
              "the cell that was at column 3 is gone, not wrapped onto the next row");

    map.Resize(5, 4);
    CHECK_EQ(map.At(2, 1), 4);
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(4, 3)), "new ground is empty");
}

// --- where a cell is -----------------------------------------------------------

static void testCellZeroHangsFromTheOriginAndRowsRunDown() {
    // The map extends along +x and DOWN along -y, so row zero is the top row
    // on a y-up screen, the way the atlas is counted and the way every tile
    // editor writes a map. Counting rows upward would draw the level upside
    // down, which is a legible picture of the wrong thing.
    glm::vec2 min, max;
    TilemapSystem::CellRect(0, 0, min, max);
    CHECK(near(min, glm::vec2(0.0f, -1.0f)));
    CHECK(near(max, glm::vec2(1.0f, 0.0f)));

    TilemapSystem::CellRect(3, 2, min, max);
    CHECK_MSG(near(min.x, 3.0f), "column three starts three units along");
    CHECK_MSG(near(max.y, -2.0f) && near(min.y, -3.0f), "row two is the third unit DOWN");
}

static void testCellFromLocalIsTheInverseOfCellRect() {
    const TilemapComponent map = grid(4, 3);
    uint32_t column = 99, row = 99;

    CHECK(TilemapSystem::CellFromLocal(map, glm::vec2(0.5f, -0.5f), column, row));
    CHECK_EQ(column, 0u);
    CHECK_EQ(row, 0u);

    CHECK(TilemapSystem::CellFromLocal(map, glm::vec2(3.9f, -2.1f), column, row));
    CHECK_EQ(column, 3u);
    CHECK_EQ(row, 2u);

    // Edges: the top and left belong to the cell, the bottom and right do
    // not, so no point is in two cells and the far edges are outside.
    CHECK(TilemapSystem::CellFromLocal(map, glm::vec2(0.0f, 0.0f), column, row));
    CHECK_EQ(column, 0u);
    CHECK_EQ(row, 0u);
    CHECK_MSG(!TilemapSystem::CellFromLocal(map, glm::vec2(4.0f, -0.5f), column, row),
              "x = width is past the last column");
    CHECK_MSG(!TilemapSystem::CellFromLocal(map, glm::vec2(0.5f, -3.0f), column, row),
              "y = -height is past the last row");
    CHECK_MSG(!TilemapSystem::CellFromLocal(map, glm::vec2(-0.1f, -0.5f), column, row),
              "left of the map");
    CHECK_MSG(!TilemapSystem::CellFromLocal(map, glm::vec2(0.5f, 0.1f), column, row),
              "above the map - a positive y is not row minus one");
}

static void testARayFindsTheCellItLandsOn() {
    const TilemapComponent map = grid(4, 3);
    uint32_t column = 99, row = 99;

    Ray straightDown;
    straightDown.origin = glm::vec3(2.5f, -1.5f, 5.0f);
    straightDown.direction = glm::vec3(0.0f, 0.0f, -1.0f);
    CHECK(TilemapSystem::CellFromRay(map, glm::mat4(1.0f), straightDown, column, row));
    CHECK_EQ(column, 2u);
    CHECK_EQ(row, 1u);

    // The map moved and doubled. The same world ray now lands on a different
    // cell, and the answer comes from the map's space, not the ray's.
    const glm::mat4 world = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f)),
                                       glm::vec3(2.0f));
    CHECK(TilemapSystem::CellFromRay(map, world, straightDown, column, row));
    CHECK_MSG(column == 0 && row == 0, "world (2.5, -1.5) is local (0.25, -0.75), cell zero");

    Ray sideways;
    sideways.origin = glm::vec3(0.5f, -0.5f, 1.0f);
    sideways.direction = glm::vec3(1.0f, 0.0f, 0.0f);
    CHECK_MSG(!TilemapSystem::CellFromRay(map, glm::mat4(1.0f), sideways, column, row),
              "a ray along the plane never crosses it");

    Ray away;
    away.origin = glm::vec3(0.5f, -0.5f, 1.0f);
    away.direction = glm::vec3(0.0f, 0.0f, 1.0f);
    CHECK_MSG(!TilemapSystem::CellFromRay(map, glm::mat4(1.0f), away, column, row),
              "the plane is behind the eye");

    Ray offTheEdge;
    offTheEdge.origin = glm::vec3(-1.0f, -0.5f, 1.0f);
    offTheEdge.direction = glm::vec3(0.0f, 0.0f, -1.0f);
    CHECK_MSG(!TilemapSystem::CellFromRay(map, glm::mat4(1.0f), offTheEdge, column, row),
              "hits the plane, misses the map");
}

// --- the bake --------------------------------------------------------------------

static void testOneCellIsOneQuadInTheRightPlace() {
    TilemapComponent map = grid(4, 3, 2, 2);
    map.Set(1, 2, TilemapComponent::MakeCell(0));

    MeshData mesh;
    TilemapSystem::BakeReport report;
    CHECK(TilemapSystem::Bake(map, mesh, &report));
    CHECK_EQ(report.drawn, 1u);
    CHECK_EQ(mesh.vertices.size(), size_t{4});
    CHECK_EQ(mesh.indices.size(), size_t{6});

    const Quad quad = quadOf(mesh, 0);
    CHECK(near(quad.bottomLeft.pos, glm::vec3(1.0f, -3.0f, 0.0f)));
    CHECK(near(quad.topRight.pos, glm::vec3(2.0f, -2.0f, 0.0f)));
    CHECK_MSG(near(mesh.boundsMin, glm::vec3(1.0f, -3.0f, 0.0f)) &&
              near(mesh.boundsMax, glm::vec3(2.0f, -2.0f, 0.0f)),
              "the bounds are the occupied cells, not the whole map");

    for (size_t i = 0; i < 4; ++i) {
        CHECK_MSG(near(mesh.vertices[i].normal, glm::vec3(0.0f, 0.0f, 1.0f)), "faces +Z, like a sprite");
        CHECK_MSG(near(mesh.vertices[i].color, glm::vec3(1.0f)),
                  "WHITE: the shader multiplies albedo by this and Vertex does not initialise it");
    }
}

static void testTheWindingFacesTheCameraASpriteFaces() {
    // The scene pipeline culls back faces. A quad wound the other way is not
    // drawn wrong, it is not drawn - and a map that is invisible from the
    // side a sprite is visible from reports nothing.
    TilemapComponent map = grid(1, 1, 1, 1);
    map.Set(0, 0, 0);
    MeshData mesh;
    CHECK(TilemapSystem::Bake(map, mesh));

    const glm::vec3 a = mesh.vertices[mesh.indices[0]].pos;
    const glm::vec3 b = mesh.vertices[mesh.indices[1]].pos;
    const glm::vec3 c = mesh.vertices[mesh.indices[2]].pos;
    const glm::vec3 faceNormal = glm::cross(b - a, c - a);
    CHECK_MSG(faceNormal.z > 0.0f, "counter-clockwise seen from +Z");

    const glm::vec3 d = mesh.vertices[mesh.indices[3]].pos;
    const glm::vec3 e = mesh.vertices[mesh.indices[4]].pos;
    const glm::vec3 f = mesh.vertices[mesh.indices[5]].pos;
    CHECK_MSG(glm::cross(e - d, f - d).z > 0.0f, "and so is the second triangle");
}

static void testTheTextureCornersAreTheAtlasCell() {
    // Atlas cell 6 of a 4x4 grid is column 2, row 1: u from 0.5 to 0.75, v
    // from 0.25 to 0.5. v is ZERO along the top edge, because an image's first
    // row is its top and so is the atlas's row zero - the same reason the
    // sprite suite pins its cells from the top.
    TilemapComponent map = grid(1, 1);
    map.Set(0, 0, TilemapComponent::MakeCell(6));
    MeshData mesh;
    CHECK(TilemapSystem::Bake(map, mesh));

    const Quad quad = quadOf(mesh, 0);
    CHECK(near(quad.topLeft.texCoord, glm::vec2(0.5f, 0.25f)));
    CHECK(near(quad.topRight.texCoord, glm::vec2(0.75f, 0.25f)));
    CHECK(near(quad.bottomLeft.texCoord, glm::vec2(0.5f, 0.5f)));
    CHECK(near(quad.bottomRight.texCoord, glm::vec2(0.75f, 0.5f)));
}

static void testFlipsSwapOneAxisAndLeaveTheOther() {
    TilemapComponent map = grid(2, 1);
    map.Set(0, 0, TilemapComponent::MakeCell(6, true, false));
    map.Set(1, 0, TilemapComponent::MakeCell(6, false, true));
    MeshData mesh;
    CHECK(TilemapSystem::Bake(map, mesh));
    CHECK_EQ(mesh.vertices.size(), size_t{8});

    const Quad h = quadOf(mesh, 0);
    CHECK_MSG(near(h.topLeft.texCoord, glm::vec2(0.75f, 0.25f)) &&
              near(h.topRight.texCoord, glm::vec2(0.5f, 0.25f)),
              "flip H: u runs right to left");
    CHECK_MSG(near(h.bottomLeft.texCoord.y, 0.5f), "and v is untouched");

    const Quad v = quadOf(mesh, 1);
    CHECK_MSG(near(v.topLeft.texCoord, glm::vec2(0.5f, 0.5f)) &&
              near(v.bottomLeft.texCoord, glm::vec2(0.5f, 0.25f)),
              "flip V: v runs bottom to top");
    CHECK_MSG(near(v.topRight.texCoord.x, 0.75f), "and u is untouched");

    // The geometry is the same either way: a flip is a texture decision.
    CHECK(near(h.bottomLeft.pos, glm::vec3(0.0f, -1.0f, 0.0f)));
    CHECK(near(v.bottomLeft.pos, glm::vec3(1.0f, -1.0f, 0.0f)));
}

static void testEmptyCellsAreSkippedAndIndicesStayInRange() {
    TilemapComponent map = grid(3, 3);
    map.Set(0, 0, 1);
    map.Set(2, 2, 2);
    MeshData mesh;
    TilemapSystem::BakeReport report;
    CHECK(TilemapSystem::Bake(map, mesh, &report));
    CHECK_EQ(report.drawn, 2u);
    CHECK_EQ(mesh.vertices.size(), size_t{8});
    CHECK_EQ(mesh.indices.size(), size_t{12});
    for (const uint32_t index : mesh.indices) {
        CHECK_MSG(index < mesh.vertices.size(), "every index names a vertex that exists");
    }
    // The second quad's indices are offset by the first quad's vertices, so
    // both triangles of the second quad reference vertices 4..7.
    CHECK_EQ(mesh.indices[6], 4u);
    CHECK_EQ(mesh.indices[11], 4u);
}

static void testAnAtlasPastThirtyTwoBitsStillDrawsItsCells() {
    // 65536 x 65536 atlas cells is 2^32, and the product in uint32_t was zero - so
    // every cell was "past the atlas" and the whole map was counted out of range
    // and not drawn.
    TilemapComponent map = grid(1, 1, 65536, 65536);
    map.Set(0, 0, TilemapComponent::MakeCell(5));
    MeshData mesh;
    TilemapSystem::BakeReport report;
    CHECK(TilemapSystem::Bake(map, mesh, &report));
    CHECK_EQ(report.drawn, 1u);
    CHECK_EQ(report.outOfRange, 0u);
}

static void testACellPastTheAtlasIsNotDrawnAndIsCounted() {
    // A flipbook WRAPS a frame past the end of its run, because a frame past
    // the end is a loop. A map cell past the end of its atlas is a typo, and
    // wrapping it would draw a plausible tile in place of the wrong one.
    TilemapComponent map = grid(2, 1, 2, 2);
    map.Set(0, 0, TilemapComponent::MakeCell(3));   // the last real cell
    map.Set(1, 0, TilemapComponent::MakeCell(4));   // one past it
    MeshData mesh;
    TilemapSystem::BakeReport report;
    CHECK(TilemapSystem::Bake(map, mesh, &report));
    CHECK_EQ(report.drawn, 1u);
    CHECK_EQ(report.outOfRange, 1u);
    CHECK_EQ(mesh.vertices.size(), size_t{4});

    TilemapComponent allBad = grid(1, 1, 2, 2);
    allBad.Set(0, 0, TilemapComponent::MakeCell(9));
    CHECK_MSG(!TilemapSystem::Bake(allBad, mesh), "a map with nothing drawable is nothing to draw");
    CHECK(mesh.empty());
}

static void testTheCapIsEnforcedWhereTheCellsAreAllocated() {
    // The first version checked the cap only at the bake. By then the cells
    // had been allocated - and the inspector offered 65,536 on each side,
    // which is sixteen gigabytes asked for in one go from a UI frame.
    TilemapComponent map = grid(256, 256);
    CHECK_MSG(!map.Resize(256, 257), "one row over the cap is refused");
    CHECK_MSG(map.width == 256 && map.height == 256 && map.cells.size() == 65536,
              "and the map is exactly as it was");
    CHECK(map.Set(255, 255, 0));
    MeshData mesh;
    CHECK_MSG(TilemapSystem::Bake(map, mesh), "exactly the cap is allowed");
    CHECK_EQ(mesh.vertices.size(), size_t{4});

    // Written straight into the fields, which Resize cannot stop. As a
    // 32-bit product 65,536 x 65,536 is ZERO, and zero is under every cap.
    TilemapComponent direct;
    direct.width = 65536;
    direct.height = 65536;
    CHECK_MSG(direct.cellCount() == 4294967296ull, "the count does not wrap");
    CHECK(!direct.withinCap());
    CHECK_MSG(!direct.Set(0, 1, 0), "Set refuses rather than allocating sixteen gigabytes");
    CHECK_MSG(!direct.Fill(0), "and so does Fill");
    CHECK_MSG(direct.cells.empty(), "nothing was allocated");
    CHECK_MSG(!TilemapSystem::Bake(direct, mesh), "and the bake refuses it whole");
    CHECK_MSG(TilemapComponent::IsEmpty(direct.At(0, 1)), "and it reads as empty");

    TilemapComponent over;
    over.width = 512;
    over.height = 129;   // 66,048 cells, just over
    CHECK(!over.Set(0, 0, 0));
    CHECK_MSG(!TilemapSystem::Bake(over, mesh), "refused, not truncated to a straight edge");
}

static void testADegenerateAtlasBakesNothing() {
    TilemapComponent map = grid(1, 1, 0, 4);
    map.Set(0, 0, 0);
    MeshData mesh;
    CHECK_MSG(!TilemapSystem::Bake(map, mesh), "a zero-column atlas is a division, not a picture");
}

// --- change detection -------------------------------------------------------------

static void testTheContentHashSeesWhatTheBakeReads() {
    TilemapComponent a = grid(4, 4);
    a.Set(1, 1, 3);
    TilemapComponent b = grid(4, 4);
    b.Set(1, 1, 3);
    CHECK_MSG(TilemapSystem::ContentHash(a) == TilemapSystem::ContentHash(b), "equal maps agree");
    CHECK_MSG(TilemapSystem::ContentHash(a) != 0, "never zero, which means never baked");

    b.Set(1, 1, 4);
    CHECK_MSG(TilemapSystem::ContentHash(a) != TilemapSystem::ContentHash(b), "a cell changed");

    b.Set(1, 1, 3);
    b.atlasColumns = 8;
    CHECK_MSG(TilemapSystem::ContentHash(a) != TilemapSystem::ContentHash(b),
              "the atlas grid moves every texture corner, so it is a rebake");

    b.atlasColumns = 4;
    b.Resize(5, 4);
    CHECK_MSG(TilemapSystem::ContentHash(a) != TilemapSystem::ContentHash(b), "and so is a resize");

    // Scratch is not content. Otherwise the hash could never match the
    // value it is compared against.
    TilemapComponent c = grid(4, 4);
    c.Set(1, 1, 3);
    c.bakedHash = 12345;
    c.meshID = 9;
    CHECK_MSG(TilemapSystem::ContentHash(a) == TilemapSystem::ContentHash(c),
              "what was baked last time is not part of what to bake this time");
}

static void testTheShapeOfAnEmptyMapIsStillContent() {
    // Sixteen empty cells laid out 4x4 and 2x8 are different maps, and a map
    // that has never been touched is not the same content as one whose vector
    // was cut down: the hash covers the cells the map DESCRIBES, and the
    // count of them, not the vector's length.
    TilemapComponent square;
    square.width = 4;
    square.height = 4;
    TilemapComponent tall;
    tall.width = 2;
    tall.height = 8;
    CHECK_MSG(TilemapSystem::ContentHash(square) != TilemapSystem::ContentHash(tall),
              "sixteen cells laid out 4x4 and 2x8 are different maps");

    // A vector longer than the map, left over from a size written directly,
    // holds entries no bake reads - and none the hash reads either, or a map
    // shrunk that way would rebake every frame against a hash it never
    // settles on.
    TilemapComponent shrunk = grid(4, 4);
    shrunk.Fill(TilemapComponent::MakeCell(1));
    TilemapComponent same = grid(4, 4);
    same.Fill(TilemapComponent::MakeCell(1));
    shrunk.width = 2;
    same.Resize(2, 4);
    CHECK_MSG(TilemapSystem::ContentHash(shrunk) == TilemapSystem::ContentHash(same),
              "reads the first eight cells either way; what is past the map is not content");
}

// --- the sync ---------------------------------------------------------------------

static void testFirstSightUploadsAndASettledMapCostsNothing() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& map = registry.emplace<TilemapComponent>(entity, grid(2, 2));
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    map.Set(0, 0, 1);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);
    CHECK_EQ(meshes.calls.size(), size_t{1});
    CHECK_MSG(meshes.call(0) == "upload " + TilemapSystem::MeshKey(entity) + " 1",
              "first sight is an upload of one quad, got: " + meshes.call(0));
    CHECK_EQ(renderable.meshID, 7u);
    CHECK_EQ(map.meshID, 7u);
    CHECK_MSG(map.bakedHash == TilemapSystem::ContentHash(map), "remembers what it baked");

    TilemapSystem::Sync(registry, meshes);
    TilemapSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == 1, "nothing changed, so nothing was uploaded or replaced");
    CHECK_EQ(renderable.meshID, 7u);
}

static void testAnInactiveMapIsNeitherBakedNorUploaded() {
    // A switched-off map is not drawn (the draw gather skips it), so it is not baked or uploaded either (core/Activation.hpp): this
    // only saves the work, and the first frame it is switched on pays for it - in the same frame, because the sync runs before the draw.
    entt::registry registry;
    const auto entity = registry.create();
    auto& map = registry.emplace<TilemapComponent>(entity, grid(2, 2));
    registry.emplace<RenderableComponent>(entity);
    map.Set(0, 0, 1);
    Activation::SetActive(registry, entity, false);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty(), "an inactive map costs the registry nothing: " + meshes.last());

    Activation::SetActive(registry, entity, true);
    TilemapSystem::Sync(registry, meshes);
    CHECK_EQ(meshes.calls.size(), size_t{1});
    CHECK_MSG(meshes.call(0) == "upload " + TilemapSystem::MeshKey(entity) + " 1", "switched on, it is uploaded: " + meshes.call(0));
}

static void testARenderableRecreatedInTheInspectorGetsTheMapBack() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& map = registry.emplace<TilemapComponent>(entity, grid(2, 2));
    registry.emplace<RenderableComponent>(entity);
    map.Set(0, 0, 1);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);

    // Removed and added again: it is born holding id zero, which in the real
    // registry is the cube. The map still hashes as baked, so nothing is
    // re-uploaded - and the renderable must still be handed the map's mesh.
    registry.remove<RenderableComponent>(entity);
    auto& reborn = registry.emplace<RenderableComponent>(entity);
    CHECK_EQ(reborn.meshID, 0u);
    TilemapSystem::Sync(registry, meshes);
    CHECK_EQ(reborn.meshID, 7u);
    CHECK_MSG(meshes.calls.size() == 1, "and it cost no upload");
}

static void testAChangedMapReplacesBehindTheSameId() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& map = registry.emplace<TilemapComponent>(entity, grid(2, 2));
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    map.Set(0, 0, 1);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);
    map.Set(1, 1, 2);
    TilemapSystem::Sync(registry, meshes);

    CHECK_EQ(meshes.calls.size(), size_t{2});
    CHECK_MSG(meshes.call(1) == "replace 7 2", "the SAME id, now two quads: " + meshes.call(1));
    CHECK_EQ(renderable.meshID, 7u);
    CHECK_MSG(meshes.lookup.size() == 1, "an edit is not a new mesh per stroke");
}

static void testAnEmptiedMapStopsDrawingAndKeepsItsSlot() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& map = registry.emplace<TilemapComponent>(entity, grid(2, 2));
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    map.Set(0, 0, 1);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);

    // What the resource sync would have copied off the mesh by now.
    renderable.localBoundsMin = glm::vec3(0.0f, -1.0f, 0.0f);
    renderable.localBoundsMax = glm::vec3(1.0f, 0.0f, 0.0f);

    map.Fill(TilemapComponent::kEmpty);
    TilemapSystem::Sync(registry, meshes);

    CHECK_MSG(meshes.calls.size() == 1, "nothing is dropped and nothing is uploaded");
    CHECK_MSG(renderable.meshID == TilemapComponent::kNoMesh,
              "kInvalidMesh, which the draw loop skips - never zero, which is the cube");
    CHECK_MSG(meshes.lookup.size() == 1, "the slot is kept, because the registry never recycles one");

    // The bounds go back to a fresh renderable's. Nothing refreshes them
    // while the id is invalid, and left alone they would keep the box of the
    // last bake - so an emptied map would still be picked across ground it
    // no longer draws, in front of whatever is really there.
    const RenderableComponent fresh;
    CHECK_MSG(renderable.localBoundsMin == fresh.localBoundsMin &&
              renderable.localBoundsMax == fresh.localBoundsMax,
              "an emptied map is not pickable by the box it used to fill");

    // And back again, three times. A REPLACE behind the same id each time,
    // never a new slot: a game that clears and refills a map on a tick would
    // otherwise grow the registry for ever.
    for (int cycle = 0; cycle < 3; ++cycle) {
        map.Set(1, 0, 1);
        TilemapSystem::Sync(registry, meshes);
        CHECK_MSG(meshes.last() == "replace 7 1", "refilled behind the same id: " + meshes.last());
        CHECK_EQ(renderable.meshID, 7u);
        map.Fill(TilemapComponent::kEmpty);
        TilemapSystem::Sync(registry, meshes);
        CHECK_EQ(renderable.meshID, TilemapComponent::kNoMesh);
    }
    CHECK_MSG(meshes.lookup.size() == 1 && meshes.nextId == 8,
              "three empty-and-refill cycles allocated no slot");
}

static void testAMapThatNeverDrewNeverTouchesTheRegistry() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TilemapComponent>(entity, grid(2, 2));
    auto& renderable = registry.emplace<RenderableComponent>(entity);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty(), "nothing to invalidate, nothing to upload");
    CHECK_EQ(renderable.meshID, TilemapComponent::kNoMesh);
}

static void testTwoMapsAreTwoKeysAndAReloadReusesASlot() {
    entt::registry registry;
    const auto first = registry.create();
    const auto second = registry.create();
    registry.emplace<TilemapComponent>(first, grid(2, 2)).Set(0, 0, 1);
    registry.emplace<TilemapComponent>(second, grid(2, 2)).Set(0, 0, 2);
    registry.emplace<RenderableComponent>(first);
    registry.emplace<RenderableComponent>(second);

    FakeMeshes meshes;
    TilemapSystem::Sync(registry, meshes);
    CHECK_EQ(meshes.lookup.size(), size_t{2});
    CHECK_MSG(TilemapSystem::MeshKey(first) != TilemapSystem::MeshKey(second),
              "keyed by entity, so two maps never share a mesh");

    // A scene load clears the registry and builds the next scene into the
    // same slots. The registry that owns the meshes outlives that, so the
    // next map to land on a slot finds a mesh already there and REPLACES it
    // - a reload is not a leak.
    registry.clear();
    const auto reloaded = registry.create();
    CHECK_MSG(entt::to_entity(reloaded) == entt::to_entity(first) ||
              entt::to_entity(reloaded) == entt::to_entity(second),
              "EnTT recycles the slot");
    registry.emplace<TilemapComponent>(reloaded, grid(3, 3)).Set(2, 2, 5);
    auto& renderable = registry.emplace<RenderableComponent>(reloaded);

    const size_t before = meshes.calls.size();
    TilemapSystem::Sync(registry, meshes);
    CHECK_EQ(meshes.calls.size(), before + 1);
    CHECK_MSG(meshes.last().rfind("replace", 0) == 0,
              "the slot's old mesh is replaced: " + meshes.last());
    CHECK_EQ(meshes.lookup.size(), size_t{2});
    CHECK_MSG(renderable.meshID == meshes.Find(TilemapSystem::MeshKey(reloaded)),
              "and the renderable holds that slot's id");
}

// --- the scene file ---------------------------------------------------------------

static void testAMapSurvivesARoundTrip() {
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity, "Ground");
    source.emplace<TransformComponent>(entity);
    auto& map = source.emplace<TilemapComponent>(entity, grid(3, 2, 8, 4));
    map.Set(0, 0, TilemapComponent::MakeCell(5));
    map.Set(2, 1, TilemapComponent::MakeCell(31, true, true));
    map.bakedHash = 99;   // scratch, must not come back
    map.meshID = 4;

    std::ostringstream out;
    out << "{\n";
    ComponentCodec::Write(source, entity, out, "  ");
    out << "}\n";

    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse(out.str(), node, error), "valid JSON: " + error);

    entt::registry loaded;
    const auto restored = loaded.create();
    ComponentCodec::Read(loaded, restored, node);

    CHECK_MSG(loaded.all_of<TilemapComponent>(restored), "the component came back");
    const auto& back = loaded.get<TilemapComponent>(restored);
    CHECK_EQ(back.atlasColumns, 8u);
    CHECK_EQ(back.atlasRows, 4u);
    CHECK_EQ(back.width, 3u);
    CHECK_EQ(back.height, 2u);
    CHECK_EQ(back.cells.size(), size_t{6});
    CHECK_EQ(back.At(0, 0), TilemapComponent::MakeCell(5));
    CHECK_MSG(back.At(2, 1) == TilemapComponent::MakeCell(31, true, true),
              "flips ride inside the integer");
    CHECK_MSG(TilemapComponent::IsEmpty(back.At(1, 0)), "an empty cell is written as empty");
    CHECK_MSG(back.bakedHash == 0 && back.meshID == TilemapComponent::kNoMesh,
              "scratch is not persisted");

    // The cells are laid out one map row per line, so a person can read the
    // map off the file and a diff of one tile is one line. Both rows are
    // checked: a writer that put every cell on one line after the bracket
    // would still have row zero "on its own line".
    const std::string text = out.str();
    const size_t cellsAt = text.find("\"Cells\": [");
    CHECK_MSG(cellsAt != std::string::npos, "the cells are written under Cells");
    const size_t rowZeroStart = text.find('\n', cellsAt) + 1;
    const size_t rowZeroEnd = text.find('\n', rowZeroStart);
    const size_t rowOneEnd = text.find('\n', rowZeroEnd + 1);
    const std::string rowZero = text.substr(rowZeroStart, rowZeroEnd - rowZeroStart);
    const std::string rowOne = text.substr(rowZeroEnd + 1, rowOneEnd - rowZeroEnd - 1);
    const std::string flipped = std::to_string(TilemapComponent::MakeCell(31, true, true));
    CHECK_MSG(rowZero.find("5, -1, -1") != std::string::npos && rowZero.find(flipped) == std::string::npos,
              "row zero is its own line and holds only row zero: " + rowZero);
    CHECK_MSG(rowOne.find("-1, -1, " + flipped) != std::string::npos,
              "row one is the NEXT line: " + rowOne);
}

static void testAFileNamingAnOverCapSizeLoadsEmptyAtTheDefaultSize() {
    // A file can say any size and the cells are allocated by what it says,
    // so this is where a hundred-thousand-square map would have asked for
    // forty gigabytes from inside a scene load.
    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse("{ \"Tilemap\": { \"Width\": 100000, \"Height\": 100000, "
                          "\"Cells\": [ 1, 2 ] } }", node, error), error);
    entt::registry registry;
    const auto entity = registry.create();
    ComponentCodec::Read(registry, entity, node);

    CHECK_MSG(registry.all_of<TilemapComponent>(entity), "the entity keeps its component");
    const auto& map = registry.get<TilemapComponent>(entity);
    const TilemapComponent defaults;
    CHECK_EQ(map.width, defaults.width);
    CHECK_EQ(map.height, defaults.height);
    CHECK_MSG(map.cells.size() <= map.cellCount(), "nothing past the default size was allocated");
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(0, 0)),
              "the file's cells meant something at its size, not at this one");
}

static void testAShortOrLongCellsArrayIsToleratedAndAMissingOneIsEmpty() {
    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse("{ \"Tilemap\": { \"Width\": 2, \"Height\": 2, \"Cells\": [ 7 ] } }",
                          node, error), error);
    entt::registry registry;
    const auto entity = registry.create();
    ComponentCodec::Read(registry, entity, node);
    const auto& map = registry.get<TilemapComponent>(entity);
    CHECK_EQ(map.width, 2u);
    CHECK_EQ(map.atlasColumns, 1u);
    CHECK_EQ(map.At(0, 0), 7);
    CHECK_MSG(TilemapComponent::IsEmpty(map.At(1, 1)), "the rest of a short array is empty");

    Json::Value longer;
    CHECK(Json::Parse("{ \"Tilemap\": { \"Width\": 1, \"Height\": 1, \"Cells\": [ 1, 2, 3 ] } }",
                      longer, error));
    const auto other = registry.create();
    ComponentCodec::Read(registry, other, longer);
    const auto& small = registry.get<TilemapComponent>(other);
    CHECK_EQ(small.cells.size(), size_t{1});
    CHECK_MSG(small.At(0, 0) == 1, "the extra cells are dropped, not wrapped");

    Json::Value bare;
    CHECK(Json::Parse("{ \"Tilemap\": { } }", bare, error));
    const auto third = registry.create();
    ComponentCodec::Read(registry, third, bare);
    const auto& defaults = registry.get<TilemapComponent>(third);
    const TilemapComponent fresh;
    CHECK_EQ(defaults.width, fresh.width);
    CHECK_EQ(defaults.height, fresh.height);
    CHECK_MSG(defaults.atlasColumns == 1 && defaults.atlasRows == 1,
              "no atlas grid means the whole texture, as it does for a sprite");
    MeshData mesh;
    CHECK_MSG(!TilemapSystem::Bake(defaults, mesh), "and nothing to draw yet");
}

// --- the state hash ---------------------------------------------------------------

static void testTheStateHashSeesTheCellsAndNotTheAtlas() {
    entt::registry a, b;
    for (entt::registry* registry : {&a, &b}) {
        const auto entity = registry->create();
        registry->emplace<TransformComponent>(entity);
        auto& map = registry->emplace<TilemapComponent>(entity, grid(4, 4));
        map.Set(1, 1, TilemapComponent::MakeCell(2));
    }
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "equal maps agree");

    // A tile knocked down on a tick is state the next tick reads.
    b.view<TilemapComponent>().each([](TilemapComponent& map) { map.Set(1, 1, TilemapComponent::kEmpty); });
    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b), "a cell changed");

    b.view<TilemapComponent>().each([](TilemapComponent& map) { map.Set(1, 1, TilemapComponent::MakeCell(2)); });
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "and back");

    b.view<TilemapComponent>().each([](TilemapComponent& map) { map.Resize(5, 4); });
    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b), "so is the size of the map");

    b.view<TilemapComponent>().each([](TilemapComponent& map) { map.Resize(4, 4); });
    b.view<TilemapComponent>().each([](TilemapComponent& map) { map.atlasColumns = 8; });
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b),
              "the atlas grid is how a cell looks, and retuning it is an edit, not a divergence");

    b.view<TilemapComponent>().each([](TilemapComponent& map) {
        map.atlasColumns = 4;
        map.bakedHash = 77;
        map.meshID = 3;
    });
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "renderer scratch is not state");
}

static void testANeverWrittenMapAndOneFilledWithEmptiesHashAlike() {
    // Both read as empty through At and both draw nothing, so by the rule
    // that admits state - what a tick reads - they are the same state. The
    // first version mixed in the vector's length and told them apart, which
    // is a divergence no tick could have caused: a map built in code and the
    // same map loaded from a file would have disagreed at tick zero.
    TilemapComponent never;
    TilemapComponent filled;
    filled.Fill(TilemapComponent::kEmpty);
    CHECK_MSG(TilemapSystem::ContentHash(never) == TilemapSystem::ContentHash(filled),
              "the renderer sees one map");

    entt::registry a, b;
    {
        const auto entity = a.create();
        a.emplace<TransformComponent>(entity);
        a.emplace<TilemapComponent>(entity);
    }
    {
        const auto entity = b.create();
        b.emplace<TransformComponent>(entity);
        b.emplace<TilemapComponent>(entity).Fill(TilemapComponent::kEmpty);
    }
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "and so does the oracle");

    // A cell in the vector's half-written tail is still a difference.
    filled.Set(15, 15, 1);
    CHECK(TilemapSystem::ContentHash(never) != TilemapSystem::ContentHash(filled));
}

// ---- The Tiled JSON importer (card S35) --------------------------------------------------------------------------------------------------------------------------
//
// Pinned against hand-written inline JSON: every Tiled field name, the flip bit positions, the little-endian byte order and the `source` reference of an external tileset
// are RECALLED, not checked against Tiled's own documentation (the planning session could not reach it), so a real export may still differ. The first map a person exports
// is the test that matters (docs/planning/2026-12-06-s35-local-handoff.md).

namespace {

// A tileset of 8 tiles in a 4 x 2 image of 16 pixel tiles, embedded, first gid 1. `tiles` is extra JSON for its "tiles" member (classes).
std::string tilesetJson(int firstGid, const std::string& name, const std::string& tiles = "", const std::string& extra = "") {
    return "{\"firstgid\":" + std::to_string(firstGid) + ",\"name\":\"" + name + "\",\"image\":\"" + name + ".png\",\"imagewidth\":64,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16,"
           "\"tilecount\":8,\"columns\":4,\"margin\":0,\"spacing\":0" + extra + (tiles.empty() ? "" : ",\"tiles\":" + tiles) + "}";
}

std::string layerJson(const std::string& name, int width, int height, const std::string& dataMember, const std::string& extra = "") {
    return "{\"type\":\"tilelayer\",\"name\":\"" + name + "\",\"width\":" + std::to_string(width) + ",\"height\":" + std::to_string(height) + "," + dataMember + extra + "}";
}

std::string mapJson(const std::string& layers, const std::string& tilesets, int width, int height, const std::string& extra = "") {
    return "{\"type\":\"map\",\"version\":\"1.10\",\"orientation\":\"orthogonal\",\"renderorder\":\"right-down\",\"width\":" + std::to_string(width) + ",\"height\":" + std::to_string(height) +
           ",\"tilewidth\":16,\"tileheight\":16,\"infinite\":false,\"layers\":[" + layers + "],\"tilesets\":[" + tilesets + "]" + extra + "}";
}

// Little-endian uint32 per tile, as Tiled writes them, built here and not by the code under test.
std::vector<uint8_t> tileBytes(const std::vector<uint32_t>& gids) {
    std::vector<uint8_t> bytes;
    for (const uint32_t gid : gids) {
        for (int shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<uint8_t>((gid >> shift) & 0xFFu));
    }
    return bytes;
}

std::string base64Encode(const std::vector<uint8_t>& bytes) {
    static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const uint32_t a = bytes[i], b = i + 1 < bytes.size() ? bytes[i + 1] : 0u, c = i + 2 < bytes.size() ? bytes[i + 2] : 0u;
        const uint32_t triple = (a << 16) | (b << 8) | c;
        out += kAlphabet[(triple >> 18) & 63u];
        out += kAlphabet[(triple >> 12) & 63u];
        out += i + 1 < bytes.size() ? kAlphabet[(triple >> 6) & 63u] : '=';
        out += i + 2 < bytes.size() ? kAlphabet[triple & 63u] : '=';
    }
    return out;
}

uint32_t adler32(const std::vector<uint8_t>& bytes) {
    uint32_t a = 1, b = 0;
    for (const uint8_t byte : bytes) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

// A zlib stream of ONE STORED block (no compression, which is a valid zlib stream): built here from the format's own definition.
std::vector<uint8_t> zlibStored(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out = {0x78, 0x01, 0x01};
    const auto length = static_cast<uint16_t>(raw.size());
    out.push_back(static_cast<uint8_t>(length & 0xFFu));
    out.push_back(static_cast<uint8_t>(length >> 8));
    out.push_back(static_cast<uint8_t>(~length & 0xFFu));
    out.push_back(static_cast<uint8_t>((~length >> 8) & 0xFFu));
    out.insert(out.end(), raw.begin(), raw.end());
    const uint32_t sum = adler32(raw);
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>((sum >> shift) & 0xFFu));
    return out;
}

// A zlib stream of `zeros` zero bytes, made here from the format's own definition: one FIXED-HUFFMAN block, a literal 0 and then matches of 258 bytes at distance 1 (and one
// shorter, or literals, for the rest). A layer of millions of cells in a few thousand characters, with no library to make it.
std::vector<uint8_t> zlibOfZeros(uint64_t zeros) {
    std::vector<uint8_t> out = {0x78, 0x01};
    uint32_t buffer = 0;
    int bits = 0;
    const auto put = [&](uint32_t value, int count) {   // LSB first
        for (int i = 0; i < count; ++i) {
            buffer |= ((value >> i) & 1u) << bits;
            if (++bits == 8) { out.push_back(static_cast<uint8_t>(buffer)); buffer = 0; bits = 0; }
        }
    };
    const auto huffman = [&](uint32_t code, int length) {   // a Huffman code goes MSB first
        for (int i = length - 1; i >= 0; --i) put((code >> i) & 1u, 1);
    };
    const auto symbol = [&](uint32_t value) {   // the fixed code of a literal or length symbol
        if (value < 144) huffman(0x30u + value, 8);
        else if (value < 256) huffman(0x190u + (value - 144), 9);
        else if (value < 280) huffman(value - 256, 7);
        else huffman(0xC0u + (value - 280), 8);
    };
    static const uint16_t base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    put(1, 1);   // the last block
    put(1, 2);   // fixed Huffman
    uint64_t left = zeros;
    if (left > 0) { symbol(0); --left; }
    while (left > 0) {
        if (left < 3) { symbol(0); --left; continue; }
        const uint32_t length = static_cast<uint32_t>(std::min<uint64_t>(left, 258));
        int code = 28;
        while (base[code] > length) --code;
        symbol(257u + static_cast<uint32_t>(code));
        put(length - base[code], extra[code]);
        put(0, 5);   // distance code 0: one back
        left -= length;
    }
    symbol(256);   // the end of the block
    if (bits > 0) out.push_back(static_cast<uint8_t>(buffer));
    const uint32_t sum = static_cast<uint32_t>(((zeros % 65521u) << 16) | 1u);   // adler32 of zeros: a stays 1, b is the count
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>((sum >> shift) & 0xFFu));
    return out;
}

// The map the cases share: 4 x 2, tile 0 on the left of row 0.
const std::vector<uint32_t> kGids = {1, 2, 3, 0, 0x80000001u, 0x40000002u, 5, 6};
const char* const kGidsCsv = "2147483649,1073741826";   // (documentation of the two flipped gids below)

// 4 MiB of zeros as a zlib stream (4,086 bytes), made by Python's zlib at level 9, as base64: a stream that expands a thousandfold.
const char* const kBomb = "eNrtwQEBAAAAgiD/r25IQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAfBsDwAAB";

std::string csvData(const std::vector<uint32_t>& gids) {
    std::string text = "\"data\":[";
    for (size_t i = 0; i < gids.size(); ++i) text += (i == 0 ? "" : ",") + std::to_string(gids[i]);
    return text + "]";
}

TiledImport::Map parseOk(const std::string& json, const std::string& baseDir = "assets/maps") {
    TiledImport::Map map;
    std::string error;
    const bool ok = TiledImport::Parse(json, baseDir, map, error);
    CHECK_MSG(ok, "the map parses: " + error);
    return map;
}

std::string parseError(const std::string& json, const std::string& baseDir = "assets/maps") {
    TiledImport::Map map;
    std::string error;
    CHECK_MSG(!TiledImport::Parse(json, baseDir, map, error), "the map is refused");
    CHECK_MSG(map.layers.empty() && map.tilesets.empty(), "and what it left is nothing");
    return error;
}

bool mentions(const std::string& text, const char* word) { return text.find(word) != std::string::npos; }

// Every cell of an instantiated layer, by (column, row) of the whole layer, summed over its chunks.
int32_t cellOf(entt::registry& registry, const std::vector<entt::entity>& entities, uint32_t column, uint32_t row, const TiledImport::Options& options = {}) {
    for (const entt::entity entity : entities) {
        const auto& transform = registry.get<TransformComponent>(entity);
        const auto& map = registry.get<TilemapComponent>(entity);
        const float unit = transform.scale.x;
        const auto c0 = static_cast<uint32_t>(std::lround(transform.position.x / unit));
        const auto r0 = static_cast<uint32_t>(std::lround(-transform.position.y / unit));
        if (column >= c0 && column < c0 + map.width && row >= r0 && row < r0 + map.height) {
            const int32_t cell = map.At(column - c0, row - r0);
            if (!TilemapComponent::IsEmpty(cell)) return cell;
        }
    }
    (void)options;
    return TilemapComponent::kEmpty;
}

} // namespace

static void testTiledJsonCsvLayerBecomesCellsWithFlipsAndGids() {
    const std::string json = mapJson(layerJson("Ground", 4, 2, csvData(kGids)), tilesetJson(1, "tiles"), 4, 2);
    const TiledImport::Map map = parseOk(json);
    CHECK_EQ(map.width, 4u);
    CHECK_EQ(map.height, 2u);
    CHECK_EQ(map.layers.size(), 1u);
    CHECK_EQ(map.tilesets.size(), 1u);
    if (map.layers.size() != 1 || map.tilesets.size() != 1) return;
    CHECK(map.layers[0].name == "Ground");
    CHECK(map.layers[0].gids == kGids);
    CHECK_EQ(map.tilesets[0].columns, 4u);
    CHECK_EQ(map.tilesets[0].tileCount, 8u);
    CHECK_MSG(map.tilesets[0].image == "assets/maps/tiles.png", "the image is made relative to the map's folder: " + map.tilesets[0].image);

    entt::registry registry;
    const auto entities = TiledImport::Instantiate(registry, map);
    CHECK_EQ(entities.size(), 1u);
    if (entities.empty()) return;
    const auto& tilemap = registry.get<TilemapComponent>(entities[0]);
    // gid minus firstgid is the atlas index; bit 31 is the horizontal flip and bit 30 the vertical (the engine's own are 29 and 30); gid 0 is empty; row 0 is row 0.
    CHECK_EQ(tilemap.width, 4u);
    CHECK_EQ(tilemap.height, 2u);
    CHECK_EQ(tilemap.atlasColumns, 4u);
    CHECK_EQ(tilemap.atlasRows, 2u);
    CHECK_EQ(tilemap.At(0, 0), TilemapComponent::MakeCell(0));
    CHECK_EQ(tilemap.At(1, 0), TilemapComponent::MakeCell(1));
    CHECK_EQ(tilemap.At(2, 0), TilemapComponent::MakeCell(2));
    CHECK_EQ(tilemap.At(3, 0), TilemapComponent::kEmpty);
    CHECK_EQ(tilemap.At(0, 1), TilemapComponent::MakeCell(0, true, false));
    CHECK_EQ(tilemap.At(1, 1), TilemapComponent::MakeCell(1, false, true));
    CHECK_EQ(tilemap.At(2, 1), TilemapComponent::MakeCell(4));
    CHECK_EQ(tilemap.At(3, 1), TilemapComponent::MakeCell(5));
    CHECK_MSG(std::string(kGidsCsv).size() > 0, "(the flipped gids are 2147483649 and 1073741826)");

    // The entity is a drawn map: placed at the origin, one tile 16 pixels is one unit, the tileset's image its albedo, and no collider (the tileset has no classes).
    const auto& transform = registry.get<TransformComponent>(entities[0]);
    CHECK(transform.position == glm::vec3(0.0f) && transform.scale == glm::vec3(1.0f, 1.0f, 1.0f));
    CHECK(registry.get<MaterialComponent>(entities[0]).albedoTexturePath == "assets/maps/tiles.png");
    CHECK(registry.all_of<RenderableComponent>(entities[0]) && !registry.all_of<TilemapColliderComponent>(entities[0]));
    CHECK_MSG(registry.get<TagComponent>(entities[0]).tag == "Ground", "named for its layer");

    // A tile of 32 pixels at 16 pixels a unit is two units, and the map hangs from the origin as the engine's maps do (down along -y).
    TiledImport::Options bigger;
    bigger.pixelsPerUnit = 8.0f;
    entt::registry scaled;
    const auto big = TiledImport::Instantiate(scaled, map, bigger);
    CHECK(!big.empty() && scaled.get<TransformComponent>(big[0]).scale == glm::vec3(2.0f, 2.0f, 2.0f));
}

// A map is SOLID WHERE IT IS DRAWN. The importer sets the entity's scale to the tile's size in world units and the collider collides a map at the LARGEST axis scale (a cell
// stays a unit square), so z, which was left at 1, outvoted a tile smaller than a unit: 16 pixel tiles at 32 pixels a unit are half a metre, were drawn at that and
// collided as whole metres (a ray down over a cell that is empty hit a floor that is not there). The review pass: z carries the tile's size too.
static void testAnImportedMapIsSolidWhereItIsDrawn() {
    const std::string classes = "[{\"id\":0,\"class\":\"solid\"}]";
    // Row 0 empty; row 1: a solid tile (gid 1) in columns 0 and 3.
    const std::vector<uint32_t> gids = {0, 0, 0, 0, 1, 0, 0, 1};
    const TiledImport::Map map = parseOk(mapJson(layerJson("Ground", 4, 2, csvData(gids)), tilesetJson(1, "tiles", classes), 4, 2));
    for (const float pixelsPerUnit : {16.0f, 32.0f, 64.0f, 8.0f}) {
        TiledImport::Options options;
        options.pixelsPerUnit = pixelsPerUnit;
        entt::registry registry;
        const auto entities = TiledImport::Instantiate(registry, map, options);
        CHECK_EQ(entities.size(), 1u);
        if (entities.empty()) return;
        const float unit = 16.0f / pixelsPerUnit;   // the tile's size in metres
        const auto& transform = registry.get<TransformComponent>(entities[0]);
        CHECK_MSG(transform.scale == glm::vec3(unit, unit, unit), "a square tile's size is the entity's scale on all three axes, so that the collider's largest axis is the drawn one: " + std::to_string(transform.scale.z));
        const std::string where = " (" + std::to_string(pixelsPerUnit) + " pixels a unit)";
        // Down over the middle of the empty cell (column 1) of the solid row: nothing is there. Down over the solid cell (column 0): its top is the bottom of row 0, y = -unit.
        const auto over = PhysicsSystem::Raycast(registry, glm::vec3(1.5f * unit, 20.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(!over.hit, "a ray over an empty cell hits nothing" + where);
        const auto onto = PhysicsSystem::Raycast(registry, glm::vec3(0.5f * unit, 20.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(onto.hit && std::fabs(onto.distance - (20.0f + unit)) < 1.0e-3f * (1.0f + unit), "a ray over a solid cell hits its top, where it is drawn: " + std::to_string(onto.distance) + where);
        const auto far = PhysicsSystem::Raycast(registry, glm::vec3(3.5f * unit, 20.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(far.hit && std::fabs(far.distance - (20.0f + unit)) < 1.0e-3f * (1.0f + unit), "and so does the last column's: " + std::to_string(far.distance) + where);
        const auto beyond = PhysicsSystem::Raycast(registry, glm::vec3(4.5f * unit, 20.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(!beyond.hit, "and the map ends where it is drawn to end" + where);
    }
}

// A hostile map is held to what it may cost, not only layer by layer. A zlib layer of 16 million zeros is a few thousand characters of JSON and costs 128 MB, and a map may have
// a thousand layers; a layer that has one cell of each of 256 tilesets in every chunk is 256 chunk-sized tilemaps for its 256 cells. (The review pass: 20 such layers were
// 1.7 MB of text, 26 seconds and 1.3 GB, and nothing stopped them.)
static void testAMapIsHeldToATotalOfCellsAndToWhatItWouldInstance() {
    const std::string tileset = tilesetJson(1, "tiles");
    // The helper itself: a stream of zeros that is the size it says (checked against stb's decoder through the importer).
    {
        const TiledImport::Map zeros = parseOk(mapJson(layerJson("Z", 7, 5, "\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"" + base64Encode(zlibOfZeros(7u * 5u * 4u)) + "\""), tileset, 7, 5));
        CHECK_MSG(zeros.layers.size() == 1 && zeros.layers[0].gids == std::vector<uint32_t>(35, 0u), "the test's own stream of zeros is a layer of 35 empty cells");
    }

    // Layers of 2048 x 2048 (4 Mi cells of nothing): four are the cap, the fifth is refused, naming the layer and what it was about.
    const auto bigLayer = [&](int index) {
        return layerJson("big" + std::to_string(index), 2048, 2048, "\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"" + base64Encode(zlibOfZeros(2048ull * 2048ull * 4ull)) + "\"");
    };
    {
        std::string four;
        for (int i = 0; i < 4; ++i) four += (i == 0 ? "" : ",") + bigLayer(i);
        TiledImport::Map map;
        std::string error;
        CHECK_MSG(TiledImport::Parse(mapJson(four, tileset, 2048, 2048), "assets/maps", map, error) && map.layers.size() == 4u, "four layers of 4 Mi cells are 16 Mi, the cap of a map: " + error);
        const std::string five = four + "," + bigLayer(4);
        const std::string refused = parseError(mapJson(five, tileset, 2048, 2048));
        CHECK_MSG(mentions(refused, "big4") && mentions(refused, "in all"), "a fifth is refused, naming the layer and saying the layers hold too many cells in all: " + refused);
    }

    // 256 tilesets, one cell of each in every chunk of a 1024 x 1024 layer: sixteen chunks of 256 tilesets are 4096 entities of 65,536 cells, 268 Mi cells, past what an import may make.
    {
        std::string tilesets;
        for (int i = 0; i < 256; ++i) tilesets += (i == 0 ? "" : ",") + tilesetJson(1 + i * 8, "t" + std::to_string(i));
        std::vector<uint32_t> gids(1024u * 1024u);
        for (size_t i = 0; i < gids.size(); ++i) gids[i] = 1u + 8u * static_cast<uint32_t>(i % 256u);
        const std::string layer = layerJson("Confetti", 1024, 1024, "\"encoding\":\"base64\",\"data\":\"" + base64Encode(tileBytes(gids)) + "\"");
        const std::string refused = parseError(mapJson(layer, tilesets, 1024, 1024));
        CHECK_MSG(mentions(refused, "entities") && mentions(refused, "cells"), "a map that would make 4096 chunk-sized tilemaps is refused, saying what it would make: " + refused);
    }

    // Measure is what Instantiate makes: 600 x 40 of one tileset is three chunks (256, 256 and 88 across) and 24,000 cells.
    {
        std::vector<uint32_t> gids(600u * 40u, 1u);
        const TiledImport::Map wide = parseOk(mapJson(layerJson("Wide", 600, 40, csvData(gids)), tileset, 600, 40));
        const TiledImport::Cost cost = TiledImport::Measure(wide);
        CHECK_MSG(cost.entities == 3u && cost.cells == 600u * 40u, "three chunks holding 24,000 cells: " + std::to_string(cost.entities) + " entities, " + std::to_string(cost.cells) + " cells");
        entt::registry registry;
        CHECK_EQ(TiledImport::Instantiate(registry, wide).size(), 3u);
        // Two tilesets in a layer: a chunk for each that has a cell in it.
        const TiledImport::Map two = parseOk(mapJson(layerJson("Two", 4, 2, csvData({1, 9, 1, 9, 1, 9, 1, 9})), tilesetJson(1, "a") + "," + tilesetJson(9, "b"), 4, 2));
        const TiledImport::Cost twoCost = TiledImport::Measure(two);
        CHECK_MSG(twoCost.entities == 2u && twoCost.cells == 16u, "one chunk for each tileset, each of the whole 4 x 2: " + std::to_string(twoCost.entities) + " entities, " + std::to_string(twoCost.cells) + " cells");
        // A layer of nothing is no entity.
        const TiledImport::Map nothing = parseOk(mapJson(layerJson("Nothing", 4, 2, csvData({0, 0, 0, 0, 0, 0, 0, 0})), tileset, 4, 2));
        CHECK_MSG(TiledImport::Measure(nothing).entities == 0u && TiledImport::Measure(nothing).cells == 0u, "a layer of nothing is nothing to make");
        // Two layers are two sums, each counted once: the pieces of the first layer are not carried into the count of the second (the sweep of the review pass: the list was not
        // cleared between layers and nothing in the suite had two layers to count).
        const TiledImport::Map layers = parseOk(mapJson(layerJson("L1", 4, 2, csvData(kGids)) + "," + layerJson("L2", 4, 2, csvData(kGids)), tileset, 4, 2));
        const TiledImport::Cost layersCost = TiledImport::Measure(layers);
        CHECK_MSG(layersCost.entities == 2u && layersCost.cells == 16u, "two layers of one tileset are two entities of 8 cells: " + std::to_string(layersCost.entities) + " entities, " + std::to_string(layersCost.cells) + " cells");
    }

    // Instantiate holds itself to the same: a map that Parse took (at chunks of 256) but a caller asks to make in chunks of one cell, 4225 entities, makes nothing; 4096 are allowed.
    for (const uint32_t side : {64u, 65u}) {
        std::vector<uint32_t> gids(static_cast<size_t>(side) * side, 1u);
        const TiledImport::Map grid = parseOk(mapJson(layerJson("Grid", static_cast<int>(side), static_cast<int>(side), csvData(gids)), tileset, static_cast<int>(side), static_cast<int>(side)));
        TiledImport::Options single;
        single.chunk = 1;
        entt::registry registry;
        Log::Clear();
        const auto made = TiledImport::Instantiate(registry, grid, single);
        size_t refusals = 0;
        for (const Log::Entry& entry : Log::Snapshot()) refusals += (entry.level == Log::Level::Error && entry.category == "TiledImport" && entry.message.find("nothing was made") != std::string::npos) ? 1u : 0u;
        if (side == 64u) CHECK_MSG(made.size() == 4096u && refusals == 0u, "4096 entities are the most an import may make, and are made: " + std::to_string(made.size()));
        else CHECK_MSG(made.empty() && registry.storage<entt::entity>().size() == 0 && refusals == 1u, "one more is none at all, and the log says what was refused: " + std::to_string(made.size()) + ", " + std::to_string(refusals) + " line(s)");
    }
    // The same count over two layers: each layer's pieces are counted once (a count that carried the first layer's into the second's would call 2048 + 2048 more than 4096).
    {
        std::vector<uint32_t> gids(64u * 32u, 1u);
        const TiledImport::Map twoLayers = parseOk(mapJson(layerJson("A", 64, 32, csvData(gids)) + "," + layerJson("B", 64, 32, csvData(gids)), tileset, 64, 32));
        TiledImport::Options single;
        single.chunk = 1;
        entt::registry registry;
        CHECK_MSG(TiledImport::Instantiate(registry, twoLayers, single).size() == 4096u, "two layers of 2048 one-cell entities are 4096 in all, the most an import may make, and are made");
    }
}

// Where the chunks and layers are PLACED and how big the atlas is, which the file's numbers decide and the cases above (16 pixel tiles at 16 a unit, 8 tiles in 4 columns) could not
// tell from a wrong formula: a layer offset runs DOWN in Tiled and in pixels, a chunk's place is its first cell times the tile's size, and an atlas of ten tiles in four columns has
// three rows. (The review pass: a sign, a missing factor and a floor instead of a ceiling each passed every case.)
static void testTheImporterPlacesAndSizesWhatTheFileSays() {
    const auto thirtyTwo = [](std::string json) {
        for (const char* key : {"\"tilewidth\":16", "\"tileheight\":16"}) {
            for (size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + 1)) json.replace(at + std::string(key).size() - 2, 2, "32");
        }
        return json;
    };
    // A layer offset of (8, 24) pixels at 16 a unit is half a unit along +x and one and a half DOWN.
    {
        const TiledImport::Map map = parseOk(mapJson(layerJson("Moved", 4, 2, csvData(kGids), ",\"offsetx\":8,\"offsety\":24"), tilesetJson(1, "tiles"), 4, 2));
        entt::registry registry;
        const auto entities = TiledImport::Instantiate(registry, map);
        CHECK_EQ(entities.size(), 1u);
        if (!entities.empty()) CHECK_MSG(registry.get<TransformComponent>(entities[0]).position == glm::vec3(0.5f, -1.5f, 0.0f), "an offset of 8 and 24 pixels is (0.5, -1.5): x " + std::to_string(registry.get<TransformComponent>(entities[0]).position.x) + ", y " + std::to_string(registry.get<TransformComponent>(entities[0]).position.y));
    }
    // 32 pixel tiles are two units, and the chunks of a 600 x 300 layer begin at column 256 and row 256: 512 units along +x and 512 down.
    {
        std::vector<uint32_t> gids(600u * 300u, 0u);
        gids[0] = 1;                                     // the first chunk
        gids[static_cast<size_t>(10) * 600 + 300] = 2;   // column 300 of row 10: the second across
        gids[static_cast<size_t>(280) * 600 + 10] = 3;   // column 10 of row 280: the second down
        gids[static_cast<size_t>(280) * 600 + 590] = 4;  // and the third across, second down
        const std::string layer = layerJson("Big", 600, 300, "\"encoding\":\"base64\",\"data\":\"" + base64Encode(tileBytes(gids)) + "\"");
        const TiledImport::Map map = parseOk(thirtyTwo(mapJson(layer, thirtyTwo(tilesetJson(1, "tiles")), 600, 300)));
        entt::registry registry;
        const auto chunks = TiledImport::Instantiate(registry, map);
        CHECK_EQ(chunks.size(), 4u);
        std::vector<glm::vec3> places;
        for (const entt::entity chunk : chunks) places.push_back(registry.get<TransformComponent>(chunk).position);
        const auto has = [&](float x, float y) {
            for (const glm::vec3& place : places) {
                if (place == glm::vec3(x, y, 0.0f)) return true;
            }
            return false;
        };
        CHECK_MSG(has(0.0f, 0.0f) && has(512.0f, 0.0f) && has(0.0f, -512.0f) && has(1024.0f, -512.0f), "the chunks begin at their first cell times the tile's size (2 units): 0, 512 and 1024 along, 0 and 512 down");
        if (!chunks.empty()) CHECK_MSG(registry.get<TransformComponent>(chunks[0]).scale == glm::vec3(2.0f, 2.0f, 2.0f), "and each is scaled by the tile's size");
    }
    // Ten tiles in four columns: three rows of atlas (the last has two tiles), not two.
    {
        const std::string tileset = "{\"firstgid\":1,\"name\":\"ten\",\"image\":\"ten.png\",\"imagewidth\":64,\"imageheight\":48,\"tilewidth\":16,\"tileheight\":16,\"tilecount\":10,\"columns\":4,\"margin\":0,\"spacing\":0}";
        const TiledImport::Map map = parseOk(mapJson(layerJson("Ten", 2, 1, csvData({10, 1})), tileset, 2, 1));
        entt::registry registry;
        const auto entities = TiledImport::Instantiate(registry, map);
        CHECK_EQ(entities.size(), 1u);
        if (!entities.empty()) {
            const auto& tilemap = registry.get<TilemapComponent>(entities[0]);
            CHECK_MSG(tilemap.atlasColumns == 4u && tilemap.atlasRows == 3u, "ten tiles in four columns are three rows: " + std::to_string(tilemap.atlasRows));
            CHECK_MSG(tilemap.At(0, 0) == TilemapComponent::MakeCell(9) && tilemap.At(1, 0) == TilemapComponent::MakeCell(0), "and the tenth tile is index 9");
        }
    }
}

// A tile that is not square is drawn as the rectangle it is and collides as a SQUARE of its longer side (the collider has one scale), and the importer says so, once, in the log: 32 x 16
// pixel tiles at 16 a unit are 2 x 1 units, the entity's scale is (2, 1, 2), and the solid cell in row 1 has its top where a square cell of 2 would, y = -2.
static void testATileThatIsNotSquareCollidesAsASquareOfItsLongerSide() {
    const std::string classes = "[{\"id\":0,\"class\":\"solid\"}]";
    const std::vector<uint32_t> gids = {0, 0, 0, 0, 1, 0, 0, 1};
    const auto widen = [](std::string json) {
        const std::string key = "\"tilewidth\":16";
        for (size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + 1)) json.replace(at + key.size() - 2, 2, "32");
        return json;
    };
    Log::Clear();
    const TiledImport::Map map = parseOk(widen(mapJson(layerJson("Ground", 4, 2, csvData(gids)), widen(tilesetJson(1, "tiles", classes)), 4, 2)));
    entt::registry registry;
    const auto entities = TiledImport::Instantiate(registry, map);
    CHECK_EQ(entities.size(), 1u);
    if (entities.empty()) return;
    CHECK_MSG(registry.get<TransformComponent>(entities[0]).scale == glm::vec3(2.0f, 1.0f, 2.0f), "the scale is the rectangle the tile is, and z the longer side: " + std::to_string(registry.get<TransformComponent>(entities[0]).scale.z));
    const auto onto = PhysicsSystem::Raycast(registry, glm::vec3(1.0f, 20.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
    CHECK_MSG(onto.hit && std::fabs(onto.distance - 22.0f) < 1.0e-3f, "and it collides as a square of 2: the top of the cell in row 1 is at y = -2: " + std::to_string(onto.distance));
    size_t said = 0;
    for (const Log::Entry& entry : Log::Snapshot()) said += (entry.level == Log::Level::Warning && entry.category == "TiledImport" && entry.message.find("not square") != std::string::npos) ? 1u : 0u;
    CHECK_MSG(said == 1u, "and the importer says so once: " + std::to_string(said));

    // Once a MAP, not once an entity: two layers are two entities and one line (the sweep of the review pass: the flag that makes it once could be dropped and the one entity above said it once).
    Log::Clear();
    const TiledImport::Map two = parseOk(widen(mapJson(layerJson("Ground", 4, 2, csvData(gids)) + "," + layerJson("Top", 4, 2, csvData(gids)), widen(tilesetJson(1, "tiles", classes)), 4, 2)));
    entt::registry second;
    CHECK_EQ(TiledImport::Instantiate(second, two).size(), 2u);
    said = 0;
    for (const Log::Entry& entry : Log::Snapshot()) said += (entry.level == Log::Level::Warning && entry.category == "TiledImport" && entry.message.find("not square") != std::string::npos) ? 1u : 0u;
    CHECK_MSG(said == 1u, "and over two entities still once: " + std::to_string(said));
}

// The entities of a layer are made by TILESET and then by chunk, whatever order the cells were walked in: a layer whose first chunk holds only the SECOND tileset's tiles and whose second
// chunk holds the first's makes the first tileset's entity first (the importer's order before the review pass's rewrite, and what a person who reads the hierarchy expects).
static void testTheEntitiesOfALayerAreMadeByTilesetThenChunk() {
    std::vector<uint32_t> gids(300u * 2u, 0u);
    gids[0] = 9;                                 // column 0, row 0: the second tileset (first gid 9), in the first chunk
    gids[1] = 9;
    gids[static_cast<size_t>(280)] = 1;          // column 280, row 0: the first tileset, in the second chunk
    gids[static_cast<size_t>(300) + 10] = 10;    // column 10, row 1: the second tileset again
    gids[static_cast<size_t>(300) + 290] = 9;    // column 290, row 1: and the second tileset in the second chunk too
    const TiledImport::Map map = parseOk(mapJson(layerJson("Mixed", 300, 2, csvData(gids)), tilesetJson(1, "first") + "," + tilesetJson(9, "second"), 300, 2));
    entt::registry registry;
    const auto made = TiledImport::Instantiate(registry, map);
    CHECK_EQ(made.size(), 3u);
    if (made.size() != 3u) return;
    CHECK_MSG(registry.get<MaterialComponent>(made[0]).albedoTexturePath == "assets/maps/first.png" && registry.get<TransformComponent>(made[0]).position.x == 256.0f, "the first tileset's chunk (the second across) is made first: " + registry.get<MaterialComponent>(made[0]).albedoTexturePath);
    CHECK_MSG(registry.get<MaterialComponent>(made[1]).albedoTexturePath == "assets/maps/second.png" && registry.get<TransformComponent>(made[1]).position.x == 0.0f, "then the second tileset's, the first chunk across");
    CHECK_MSG(registry.get<MaterialComponent>(made[2]).albedoTexturePath == "assets/maps/second.png" && registry.get<TransformComponent>(made[2]).position.x == 256.0f, "and the second tileset's second chunk");
    CHECK_MSG(registry.get<TagComponent>(made[0]).tag == "Mixed [first] (1,0)", "named by tileset and chunk: " + registry.get<TagComponent>(made[0]).tag);
}

static void testTiledBase64ZlibLayerDecodesToTheSameCells() {
    const std::vector<uint8_t> bytes = tileBytes(kGids);
    const std::string tilesets = tilesetJson(1, "tiles");
    const TiledImport::Map csv = parseOk(mapJson(layerJson("L", 4, 2, csvData(kGids)), tilesets, 4, 2));

    // Plain base64, built here from the byte layout (little-endian) and held against a string made independently (Python's struct.pack('<I') and base64).
    const std::string plain = base64Encode(bytes);
    CHECK_MSG(plain == "AQAAAAIAAAADAAAAAAAAAAEAAIACAABABQAAAAYAAAA=", "the test's own bytes are the little-endian layout: " + plain);
    const TiledImport::Map one = parseOk(mapJson(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"data\":\"" + plain + "\""), tilesets, 4, 2));
    CHECK_MSG(one.layers.size() == 1 && one.layers[0].gids == csv.layers[0].gids, "base64 reads to the cells the CSV reads to");

    // A zlib stream of one stored block (built here), and one that is really compressed (made independently, by Python's zlib at level 9).
    const std::string stored = base64Encode(zlibStored(bytes));
    const TiledImport::Map two = parseOk(mapJson(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"" + stored + "\""), tilesets, 4, 2));
    CHECK_MSG(two.layers.size() == 1 && two.layers[0].gids == csv.layers[0].gids, "a stored zlib stream reads to the same cells");
    const std::string packed = "eNpjZGBgYAJiZgYIYGRgaADyHViBbDYgBgAJ6ADV";
    const TiledImport::Map three = parseOk(mapJson(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"" + packed + "\""), tilesets, 4, 2));
    CHECK_MSG(three.layers.size() == 1 && three.layers[0].gids == csv.layers[0].gids, "and so does a compressed one");

    // gzip and zstd are refused, naming the layer.
    for (const char* compression : {"gzip", "zstd"}) {
        const std::string error = parseError(mapJson(layerJson("Sky Layer", 4, 2, std::string("\"encoding\":\"base64\",\"compression\":\"") + compression + "\",\"data\":\"AAAA\""), tilesets, 4, 2));
        CHECK_MSG(mentions(error, "Sky Layer") && mentions(error, compression), std::string("a ") + compression + " layer is refused, naming it: " + error);
    }

    // Hostile data: a stream that would expand past what the map's size calls for is refused (this one is 4 MiB of zeros in 4 KB, in a 2 x 2 map that needs 16 bytes), and
    // so are a short stream, a long one, bad base64, a CSV array of the wrong length, a number that is not a gid.
    const std::string small = tilesetJson(1, "tiles");
    const std::string bombError = parseError(mapJson(layerJson("Bomb", 2, 2, std::string("\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"") + kBomb + "\""), small, 2, 2));
    CHECK_MSG(mentions(bombError, "Bomb"), "a zlib bomb is refused, naming its layer: " + bombError);
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Short", 4, 2, "\"encoding\":\"base64\",\"data\":\"" + base64Encode(tileBytes({1, 2, 3})) + "\""), small, 4, 2)), "Short"), "too few bytes");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Long", 4, 2, "\"encoding\":\"base64\",\"data\":\"" + base64Encode(tileBytes({1, 2, 3, 4, 5, 6, 7, 8, 9})) + "\""), small, 4, 2)), "Long"), "too many");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Garbled", 4, 2, "\"encoding\":\"base64\",\"data\":\"AQ*AAAIA\""), small, 4, 2)), "Garbled"), "a character that is not base64");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Count", 4, 2, csvData({1, 2, 3})), small, 4, 2)), "Count"), "a CSV array of the wrong length");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Odd", 4, 2, "\"data\":[1,2,3,4,5,6,7,-1]"), small, 4, 2)), "Odd"), "a negative gid");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Odd2", 4, 2, "\"data\":[1,2,3,4,5,6,7,4294967296]"), small, 4, 2)), "Odd2"), "a gid past 32 bits");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Odd3", 4, 2, "\"data\":[1,2,3,4,5,6,7,1.5]"), small, 4, 2)), "Odd3"), "a gid that is not an integer");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Beyond", 4, 2, "\"data\":[1,2,3,4,5,6,7,99]"), small, 4, 2)), "Beyond"), "a gid that no tileset has");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Beyond2", 4, 2, "\"data\":[1,2,3,4,5,6,7,9]"), small, 4, 2)), "Beyond2"), "a gid one past the end of the only tileset (8 tiles)");

    // Dimensions are held to a cap before anything is allocated from them.
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Huge", 2000000000, 2000000000, "\"data\":[]"), small, 4, 2)), "Huge"), "a layer of four quintillion cells is refused naming it, and nothing is allocated for it");
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Big", 100000, 100000, "\"data\":[]"), small, 4, 2)), "Big"), "so is one of ten billion cells, which each side alone allows");
    for (const char* compression : {"", "zlib"}) {
        // The same ten billion cells in a layer that is base64: what it would take to hold them is 40 GB, which must never be asked of the allocator.
        const std::string text = std::string("\"encoding\":\"base64\",") + (compression[0] != '\0' ? "\"compression\":\"zlib\"," : "") + "\"data\":\"AAAAAAAA\"";
        CHECK_MSG(mentions(parseError(mapJson(layerJson("Giant", 100000, 100000, text), small, 4, 2)), "Giant"), std::string("and in base64 ") + compression);
    }
    CHECK_MSG(mentions(parseError(mapJson(layerJson("Huge", 2000000000, 2000000000, "\"data\":[]"), small, 2000000000, 2000000000)), "width"), "and a map that says it is as wide");
    CHECK_MSG(!parseError(std::string(TiledImport::kMaxJsonBytes + 1, ' ')).empty(), "a text over the cap is refused");
    CHECK_MSG(!parseError("{not json").empty() && !parseError("[1,2]").empty() && !parseError("{}").empty(), "text that is not a map is refused");
}

static void testTiledThingsTheAtlasCannotHoldAreRefusedByName() {
    const std::string good = layerJson("Ground", 4, 2, csvData(kGids));
    const std::string tileset = tilesetJson(1, "tiles");

    // The diagonal flip (bit 29), naming the layer.
    {
        std::vector<uint32_t> gids = kGids;
        gids[2] = 0x20000003u;
        const std::string error = parseError(mapJson(layerJson("Walls", 4, 2, csvData(gids)), tileset, 4, 2));
        CHECK_MSG(mentions(error, "Walls") && mentions(error, "diagonal"), "a diagonal flip is refused, naming the layer: " + error);
    }
    // An infinite map (chunks).
    {
        const std::string error = parseError("{\"type\":\"map\",\"orientation\":\"orthogonal\",\"width\":4,\"height\":2,\"tilewidth\":16,\"tileheight\":16,\"infinite\":true,\"layers\":[{\"type\":\"tilelayer\",\"name\":\"Endless\",\"chunks\":[]}],\"tilesets\":[" + tileset + "]}");
        CHECK_MSG(mentions(error, "infinite"), "an infinite map is refused: " + error);
    }
    // Hexagonal, isometric and staggered orientation.
    for (const char* orientation : {"hexagonal", "isometric", "staggered"}) {
        std::string json = mapJson(good, tileset, 4, 2);
        const size_t at = json.find("orthogonal");
        json.replace(at, 10, orientation);
        const std::string error = parseError(json);
        CHECK_MSG(mentions(error, orientation), std::string("orientation ") + orientation + " is refused, naming it: " + error);
    }
    // Margin and spacing, an image collection, a tile of another size.
    {
        std::string margined = tilesetJson(1, "Margins");
        margined.replace(margined.find("\"margin\":0"), 10, "\"margin\":2");
        const std::string error = parseError(mapJson(good, margined, 4, 2));
        CHECK_MSG(mentions(error, "Margins") && mentions(error, "margin"), "a tileset with a margin is refused, naming it: " + error);
    }
    {
        std::string spaced = tilesetJson(1, "Spaced");
        spaced.replace(spaced.find("\"spacing\":0"), 11, "\"spacing\":1");
        const std::string error = parseError(mapJson(good, spaced, 4, 2));
        CHECK_MSG(mentions(error, "Spaced") && mentions(error, "spacing"), "a tileset with spacing is refused, naming it: " + error);
    }
    {
        const std::string collection = "{\"firstgid\":1,\"name\":\"Pile\",\"tilewidth\":16,\"tileheight\":16,\"tilecount\":2,\"columns\":0,\"tiles\":[{\"id\":0,\"image\":\"a.png\",\"imagewidth\":16,\"imageheight\":16},{\"id\":1,\"image\":\"b.png\",\"imagewidth\":16,\"imageheight\":16}]}";
        const std::string error = parseError(mapJson(good, collection, 4, 2));
        CHECK_MSG(mentions(error, "Pile") && mentions(error, "image"), "an image-collection tileset is refused, naming it: " + error);
    }
    {
        std::string sized = tilesetJson(1, "Sized");
        sized.replace(sized.find("\"tilewidth\":16"), 14, "\"tilewidth\":32");
        const std::string error = parseError(mapJson(good, sized, 4, 2));
        CHECK_MSG(mentions(error, "Sized"), "a tileset whose tiles are not the map's size is refused, naming it: " + error);
    }
    // A refused map creates no entity: Parse leaves nothing for Instantiate to make.
    {
        TiledImport::Map map;
        std::string error;
        std::vector<uint32_t> gids = kGids;
        gids[0] = 0x20000001u;
        CHECK(!TiledImport::Parse(mapJson(layerJson("Walls", 4, 2, csvData(gids)), tileset, 4, 2), "", map, error));
        entt::registry registry;
        CHECK_MSG(TiledImport::Instantiate(registry, map).empty() && registry.storage<entt::entity>().size() == 0, "and the entities it would have made are none");
    }
}

// A tileset file names its image relative to ITSELF (Tiled writes the path from the file it writes), so a .tsj in a folder below the map's has its image in that folder and not
// in the map's; and a .tsj that is a plain .json is read as the same. The review pass: the image was joined to the MAP's folder whichever folder the tileset was in.
static void testATilesetFilesImageIsRelativeToTheTilesetFile() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("supersonic_test_tiled_relative_" + std::to_string(reinterpret_cast<std::uintptr_t>(&dir)));
    fs::create_directories(dir / "sub" / "deeper");
    const auto tilesetText = [](const std::string& image) {
        return "{\"name\":\"T\",\"image\":\"" + image + "\",\"imagewidth\":64,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8,\"columns\":4,\"margin\":0,\"spacing\":0}";
    };
    std::ofstream(dir / "sub" / "ts.tsj") << tilesetText("ts.png");
    std::ofstream(dir / "sub" / "art.tsj") << tilesetText("art/ts.png");
    std::ofstream(dir / "sub" / "up.tsj") << tilesetText("../up.png");
    std::ofstream(dir / "sub" / "out.tsj") << tilesetText("../../out.png");
    std::ofstream(dir / "sub" / "deeper" / "dd.tsj") << tilesetText("../ts.png");
    std::ofstream(dir / "plain.json") << tilesetText("plain.png");
    const std::string layer = layerJson("Ground", 4, 2, csvData(kGids));
    const std::string base = dir.string();
    const auto imageOf = [&](const std::string& source, std::string& error) {
        TiledImport::Map map;
        if (!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"" + source + "\"}", 4, 2), base, map, error)) return std::string("(refused)");
        return map.tilesets.size() == 1 ? map.tilesets[0].image : std::string("(none)");
    };
    std::string error;
    CHECK_MSG(imageOf("sub/ts.tsj", error) == base + "/sub/ts.png", "a .tsj in a subfolder has its image in that subfolder: " + imageOf("sub/ts.tsj", error));
    CHECK_MSG(imageOf("sub/art.tsj", error) == base + "/sub/art/ts.png", "and a path below it: " + imageOf("sub/art.tsj", error));
    CHECK_MSG(imageOf("sub/up.tsj", error) == base + "/up.png", "an image one folder up from the tileset is in the map's folder, which is still inside it: " + imageOf("sub/up.tsj", error));
    CHECK_MSG(imageOf("sub/deeper/dd.tsj", error) == base + "/sub/ts.png", "and a step up from a deeper folder: " + imageOf("sub/deeper/dd.tsj", error));
    CHECK_MSG(imageOf("sub/out.tsj", error) == "(refused)" && mentions(error, "out.png") && mentions(error, "leaves the map's folder"), "but one that climbs out of the map's folder is refused: " + error);
    CHECK_MSG(imageOf("plain.json", error) == base + "/plain.png", "a tileset that is a .json file is read: " + imageOf("plain.json", error));
    // An image the map embeds is, as ever, relative to the map's own folder, and may not climb out of it.
    CHECK_MSG(mentions(parseError(mapJson(layer, tilesetJson(1, "t", "", ",\"image\":\"../x.png\""), 4, 2)), "leaves the map's folder"), "an embedded tileset's image may not climb out of the map's folder");
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}

// An image path is a path to a file INSIDE the map's folder or it is refused, by name, and "inside" means one that works out to a file: a root or a drive makes no path relative to the
// folder, a NUL ends a C string where another file's name begins (the engine opens the path as one), and a path that cancels itself out ("." or "a/..") names the folder and no file.
// (The sweep of the review pass: each of the three guards could be deleted and no suite said so.)
static void testAnImagePathThatNamesNoFileInsideTheFolderIsRefused() {
    const std::string layer = layerJson("Ground", 4, 2, csvData(kGids));
    const struct { const char* image; const char* what; } refused[] = {
        {"/x.png", "a root"}, {"\\\\x.png", "a root of the other kind"}, {"C:/x.png", "a drive"}, {"a\\u0000.png", "a NUL"}, {".", "the folder itself"}, {"a/..", "a path that cancels itself out"},
    };
    for (const auto& bad : refused) {
        const std::string error = parseError(mapJson(layer, tilesetJson(1, "t", "", std::string(",\"image\":\"") + bad.image + "\""), 4, 2));
        CHECK_MSG(mentions(error, "leaves the map's folder"), std::string("an image path that is ") + bad.what + " is refused, as one that is outside the folder: " + error);
    }
    // The control: a path that goes down and comes back up is a file inside, and is the one that is named.
    const TiledImport::Map map = parseOk(mapJson(layer, tilesetJson(1, "t", "", ",\"image\":\"a/../b.png\""), 4, 2));
    CHECK_MSG(map.tilesets.size() == 1u && map.tilesets[0].image.size() >= 5u && map.tilesets[0].image.compare(map.tilesets[0].image.size() - 5, 5, "b.png") == 0 && map.tilesets[0].image.find("..") == std::string::npos,
              "a/../b.png is b.png in the map's folder: " + (map.tilesets.empty() ? std::string("(no tileset)") : map.tilesets[0].image));
}

// A class is what a person typed into Tiled, so "Solid", "SOLID" and "one-way" are what they meant; one the importer does not know is no silent hole in the floor but a line in
// the log that names it, once a tileset. (The review pass: only the exact lower-case words counted, and a tileset whose tiles were all spelled otherwise got no collider and no word.)
static void testTilesetClassesAreMatchedLikeAPersonTypesThemAndWhatIsNotKnownIsSaid() {
    const std::string classes = "[{\"id\":0,\"class\":\"Solid\"},{\"id\":1,\"class\":\"ONEWAY\"},{\"id\":2,\"class\":\"Slope 45\"},{\"id\":3,\"type\":\"One-Way\"},"
                                "{\"id\":4,\"class\":\" solid \"},{\"id\":5,\"class\":\"Water\"},{\"id\":6,\"class\":\"Lava\"},{\"id\":99,\"class\":\"solid\"}]";
    Log::Clear();
    const TiledImport::Map map = parseOk(mapJson(layerJson("Ground", 4, 2, csvData(kGids)), tilesetJson(1, "tiles", classes), 4, 2));
    CHECK_EQ(map.tilesets.size(), 1u);
    if (map.tilesets.size() != 1) return;
    const std::vector<uint8_t> expected = {1, 2, 3, 2, 1, 0, 0, 0};
    CHECK_MSG(map.tilesets[0].shapes == expected, "Solid, ONEWAY, 'Slope 45', One-Way and ' solid ' are the four shapes they mean");
    std::string said;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "TiledImport") said += entry.message + "\n";
    }
    CHECK_MSG(mentions(said.c_str(), "Water") && mentions(said.c_str(), "Lava") && mentions(said.c_str(), "tiles"), "the classes it does not know are named, with the tileset: " + said);
    CHECK_MSG(mentions(said.c_str(), "99"), "and the entry for a tile the tileset does not have: " + said);
    // A tileset that classifies nothing it knows still has no collider, and says why.
    Log::Clear();
    const TiledImport::Map none = parseOk(mapJson(layerJson("Ground", 4, 2, csvData(kGids)), tilesetJson(1, "tiles", "[{\"id\":0,\"class\":\"Wall\"}]"), 4, 2));
    CHECK_MSG(none.tilesets.size() == 1 && none.tilesets[0].shapes.empty(), "a tileset whose only class is unknown has no collider");
    bool named = false;
    for (const Log::Entry& entry : Log::Snapshot()) named = named || (entry.level == Log::Level::Warning && entry.message.find("Wall") != std::string::npos);
    CHECK_MSG(named, "and the word Wall is in the log");
    // A tileset with no classes at all is decoration and says nothing.
    Log::Clear();
    parseOk(mapJson(layerJson("Ground", 4, 2, csvData(kGids)), tilesetJson(1, "tiles"), 4, 2));
    size_t warnings = 0;
    for (const Log::Entry& entry : Log::Snapshot()) warnings += entry.level == Log::Level::Warning ? 1u : 0u;
    CHECK_MSG(warnings == 0u, "a tileset without classes is not warned about: " + std::to_string(warnings));
}

static void testTiledExternalTilesetsAreLoadedFromJsonAndRefusedFromXml() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("supersonic_test_tiled_" + std::to_string(reinterpret_cast<std::uintptr_t>(&dir)));
    fs::create_directories(dir);
    std::ofstream(dir / "terrain.tsj") << "{\"name\":\"terrain\",\"image\":\"terrain.png\",\"imagewidth\":64,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8,\"columns\":4,\"margin\":0,\"spacing\":0,"
                                          "\"tiles\":[{\"id\":0,\"class\":\"solid\"}]}";
    std::ofstream(dir / "terrain.tsx") << "<tileset name=\"terrain\"/>";
    std::ofstream(dir / "huge.tsj") << std::string(9u * 1024u * 1024u, ' ');
    const std::string layer = layerJson("Ground", 4, 2, csvData(kGids));

    // A {firstgid, source} reference to a .tsj imports as if the tileset were embedded, its image beside it and its classes read.
    TiledImport::Map external;
    std::string error;
    CHECK_MSG(TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"terrain.tsj\"}", 4, 2), dir.string(), external, error), "an external .tsj tileset loads: " + error);
    TiledImport::Map embedded = parseOk(mapJson(layer, tilesetJson(1, "terrain", "[{\"id\":0,\"class\":\"solid\"}]"), 4, 2), dir.string());
    CHECK_MSG(external.layers.size() == 1 && external.tilesets.size() == 1 && external.layers[0].gids == embedded.layers[0].gids, "the same cells");
    if (external.tilesets.size() == 1 && embedded.tilesets.size() == 1) {
        CHECK_MSG(external.tilesets[0].columns == embedded.tilesets[0].columns && external.tilesets[0].tileCount == embedded.tilesets[0].tileCount &&
                      external.tilesets[0].image == embedded.tilesets[0].image && external.tilesets[0].shapes == embedded.tilesets[0].shapes && external.tilesets[0].firstGid == 1u,
                  "the same tileset: " + external.tilesets[0].image + " against " + embedded.tilesets[0].image);
    }

    // A .tsx source is refused BY NAME, and no entity is made.
    {
        TiledImport::Map map;
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"terrain.tsx\"}", 4, 2), dir.string(), map, error));
        CHECK_MSG(mentions(error, "terrain.tsx"), "a .tsx source is refused, naming the file: " + error);
        entt::registry registry;
        CHECK(TiledImport::Instantiate(registry, map).empty());
    }
    // A source that is missing, that is too big, or that reaches out of the map's folder is refused.
    {
        TiledImport::Map map;
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"missing.tsj\"}", 4, 2), dir.string(), map, error) && mentions(error, "missing.tsj"));
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"huge.tsj\"}", 4, 2), dir.string(), map, error) && mentions(error, "huge.tsj"));
        CHECK_MSG(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"../terrain.tsj\"}", 4, 2), dir.string(), map, error) && mentions(error, "../terrain.tsj"), "a source with .. is refused: " + error);
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"/etc/passwd\"}", 4, 2), dir.string(), map, error) && mentions(error, "/etc/passwd"));
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"C:\\\\x.tsj\"}", 4, 2), dir.string(), map, error));
        CHECK(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"\"}", 4, 2), dir.string(), map, error));
    }
    // A source that reaches out of the map's folder to a tileset that EXISTS and is valid is refused all the same: the refusal is the confinement and not the file's absence (the same file,
    // named from the folder it is in, loads). `inner` is the map's folder here and terrain.tsj is one level up.
    {
        fs::create_directories(dir / "inner");
        TiledImport::Map map;
        CHECK_MSG(TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"terrain.tsj\"}", 4, 2), dir.string(), map, error), "the control: that file loads from the folder it is in: " + error);
        TiledImport::Map outside;
        CHECK_MSG(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"../terrain.tsj\"}", 4, 2), (dir / "inner").string(), outside, error) && mentions(error, "../terrain.tsj"),
                  "and from the folder below it, as ../terrain.tsj, a file that exists is refused: " + error);
        CHECK_MSG(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"sub/../../terrain.tsj\"}", 4, 2), (dir / "inner").string(), outside, error), "a .. in the middle of the path is refused too");
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}

static void testTiledLayerOrderBecomesSortKey() {
    const std::string tileset = tilesetJson(1, "tiles");
    const std::string one = layerJson("Back", 4, 2, csvData(kGids));
    const std::string objects = "{\"type\":\"objectgroup\",\"name\":\"Spawns\",\"objects\":[]}";
    const std::string image = "{\"type\":\"imagelayer\",\"name\":\"Sky\",\"image\":\"sky.png\"}";
    const std::string two = layerJson("Front", 4, 2, csvData(kGids));
    const std::string group = "{\"type\":\"group\",\"name\":\"Props\",\"layers\":[" + layerJson("Inner", 4, 2, csvData(kGids)) + "]}";
    const TiledImport::Map map = parseOk(mapJson(one + "," + objects + "," + image + "," + two + "," + group, tileset, 4, 2));
    CHECK_EQ(map.layers.size(), 3u);
    if (map.layers.size() != 3) return;
    CHECK_MSG(map.layers[0].name == "Back" && map.layers[0].sortKey == 0, "the first tile layer is the lowest");
    CHECK_MSG(map.layers[1].name == "Front" && map.layers[1].sortKey == 1, "the next is one higher: object and image layers do not take an index");
    CHECK_MSG(map.layers[2].name == "Inner" && map.layers[2].sortKey == 2, "and a group is walked into, in file order");

    entt::registry registry;
    const auto entities = TiledImport::Instantiate(registry, map);
    CHECK_EQ(entities.size(), 3u);
    for (size_t i = 0; i < entities.size() && i < 3; ++i) CHECK_EQ(registry.get<RenderableComponent>(entities[i]).sortKey, static_cast<int>(i));
}

static void testTiledTileClassesFillTheCollisionTableAndLayersSplitPerTilesetAndChunk() {
    // Classes, by `class`, by `type` and by a `collision` property; a tile with no class is Empty in the table once the tileset classifies any.
    const std::string classes = "[{\"id\":0,\"class\":\"solid\"},{\"id\":1,\"type\":\"oneway\"},{\"id\":2,\"properties\":[{\"name\":\"collision\",\"type\":\"string\",\"value\":\"slope45\"}]},"
                                "{\"id\":3,\"class\":\"decoration\"}]";
    const TiledImport::Map map = parseOk(mapJson(layerJson("Ground", 4, 2, csvData(kGids)), tilesetJson(1, "tiles", classes), 4, 2));
    CHECK_EQ(map.tilesets.size(), 1u);
    if (map.tilesets.size() != 1) return;
    const std::vector<uint8_t> expected = {1, 2, 3, 0, 0, 0, 0, 0};
    CHECK_MSG(map.tilesets[0].shapes == expected, "the classes are the table: solid, oneway, slope45, and Empty for the rest");
    entt::registry registry;
    const auto entities = TiledImport::Instantiate(registry, map);
    CHECK_EQ(entities.size(), 1u);
    if (entities.empty()) return;
    const auto* collider = registry.try_get<TilemapColliderComponent>(entities[0]);
    CHECK_MSG(collider != nullptr && collider->shapes == expected, "and the entity's collider carries it");

    // A layer that mixes two tilesets becomes two entities, each holding only its own tileset's cells.
    {
        // Tileset one is gids 1..8, tileset two 9..16.
        const std::vector<uint32_t> gids = {1, 9, 3, 0, 10, 2, 0x80000010u, 6};
        const TiledImport::Map mixed = parseOk(mapJson(layerJson("Mixed", 4, 2, csvData(gids)), tilesetJson(1, "first") + "," + tilesetJson(9, "second"), 4, 2));
        entt::registry registry2;
        const auto split = TiledImport::Instantiate(registry2, mixed);
        CHECK_EQ(split.size(), 2u);
        if (split.size() != 2) return;
        CHECK(registry2.get<MaterialComponent>(split[0]).albedoTexturePath == "assets/maps/first.png" && registry2.get<MaterialComponent>(split[1]).albedoTexturePath == "assets/maps/second.png");
        CHECK_MSG(registry2.get<RenderableComponent>(split[0]).sortKey == registry2.get<RenderableComponent>(split[1]).sortKey, "both share their layer's draw order");
        const auto& a = registry2.get<TilemapComponent>(split[0]);
        const auto& b = registry2.get<TilemapComponent>(split[1]);
        CHECK(a.At(0, 0) == TilemapComponent::MakeCell(0) && a.At(1, 0) == TilemapComponent::kEmpty && a.At(2, 0) == TilemapComponent::MakeCell(2) && a.At(1, 1) == TilemapComponent::MakeCell(1));
        CHECK(b.At(1, 0) == TilemapComponent::MakeCell(0) && b.At(0, 0) == TilemapComponent::kEmpty && b.At(0, 1) == TilemapComponent::MakeCell(1) && b.At(2, 1) == TilemapComponent::MakeCell(7, true, false));
    }

    // A 600 x 40 layer becomes chunks of at most 256 x 256 whose union is the source and whose offsets line up: 3 chunks of a tileset in this layer.
    {
        std::vector<uint32_t> gids(600u * 40u, 0);
        for (uint32_t row = 0; row < 40; ++row) {
            for (uint32_t column = 0; column < 600; ++column) gids[static_cast<size_t>(row) * 600 + column] = ((column + row) % 7 == 0) ? 0u : 1u + (column * 3 + row) % 8u;
        }
        const TiledImport::Map wide = parseOk(mapJson(layerJson("Wide", 600, 40, csvData(gids)), tilesetJson(1, "tiles"), 600, 40));
        entt::registry registry3;
        const auto chunks = TiledImport::Instantiate(registry3, wide);
        CHECK_EQ(chunks.size(), 3u);
        uint32_t widest = 0;
        for (const entt::entity chunk : chunks) {
            const auto& tilemap = registry3.get<TilemapComponent>(chunk);
            widest = std::max(widest, std::max(tilemap.width, tilemap.height));
            CHECK_MSG(tilemap.cellCount() <= TilemapComponent::kMaxCells, "each chunk fits the cap of a tilemap");
        }
        CHECK_MSG(widest <= 256u, "of at most 256 cells a side: " + std::to_string(widest));
        bool same = true;
        for (uint32_t row = 0; row < 40 && same; ++row) {
            for (uint32_t column = 0; column < 600 && same; ++column) {
                const uint32_t gid = gids[static_cast<size_t>(row) * 600 + column];
                const int32_t expectedCell = gid == 0 ? TilemapComponent::kEmpty : TilemapComponent::MakeCell(gid - 1);
                same = cellOf(registry3, chunks, column, row) == expectedCell;
            }
        }
        CHECK_MSG(same, "the union of the chunks is the source, cell for cell, at the offsets they were placed at");

        // A chunk the caller asks to be bigger than the cap of a tilemap (a side of 1000 cells is a million) is 256: still three chunks, none past it.
        entt::registry registry4;
        TiledImport::Options huge;
        huge.chunk = 1000;
        const auto clamped = TiledImport::Instantiate(registry4, wide, huge);
        CHECK_MSG(clamped.size() == 3u, "a chunk size of 1000 is clamped to 256: " + std::to_string(clamped.size()) + " chunks");
        for (const entt::entity chunk : clamped) CHECK(registry4.get<TilemapComponent>(chunk).width <= 256u);
    }
}


// ---- What the statement-deletion sweep found unobserved in the importer: each refusal says its OWN reason, and what is read is read ---------------------------------------------------------------

static void testTiledEveryRefusalSaysItsOwnReason() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("supersonic_test_tiled_reasons_" + std::to_string(reinterpret_cast<std::uintptr_t>(&dir)));
    fs::create_directories(dir);
    const std::string imageFields = "\"image\":\"t.png\",\"imagewidth\":64,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8,\"columns\":4";
    std::ofstream(dir / "array.tsj") << "[1,2]";
    std::ofstream(dir / "broken.tsj") << "{not json";
    std::ofstream(dir / "text.txt") << "{" << imageFields << "}";
    std::ofstream(dir / "t.tsj") << "{" << imageFields << ",\"name\":\"T\"}";
    std::ofstream(dir / "x:y.tsj") << "{" << imageFields << ",\"name\":\"T\"}";   // where a name may have a colon; a source that has one is refused whether or not it is there
    // A VALID tileset padded past the cap of an external file: refused for its size, and not for being nothing.
    std::ofstream(dir / "padded.tsj") << "{" << imageFields << "}" << std::string(9u * 1024u * 1024u, ' ');
    const std::string layer = layerJson("L", 4, 2, csvData(kGids));
    const std::string tileset = tilesetJson(1, "tiles");
    const auto ts = [](const std::string& fields) { return "{\"firstgid\":1,\"name\":\"T\"," + fields + "}"; };
    const auto withTiles = [&](const std::string& layerText) { return mapJson(layerText, tileset, 4, 2); };
    std::string deepGroups = layer;
    for (int i = 0; i < 10; ++i) deepGroups = "{\"type\":\"group\",\"name\":\"G\",\"layers\":[" + deepGroups + "]}";
    std::string manyLayers;
    for (int i = 0; i < 1025; ++i) manyLayers += (i == 0 ? "" : ",") + layerJson("m" + std::to_string(i), 4, 2, csvData(kGids));
    std::string manyTilesets;
    for (int i = 0; i < 257; ++i) manyTilesets += (i == 0 ? "" : ",") + tilesetJson(1 + i * 8, "m" + std::to_string(i));
    const std::string zlibHeader = "\"encoding\":\"base64\",\"compression\":\"zlib\",\"data\":\"";

    struct Refusal {
        const char* what;
        std::string json;
        const char* phrase;   // a word of the reason, which no other refusal of the importer says
    };
    const std::vector<Refusal> refusals = {
        {"a text past the cap", std::string(TiledImport::kMaxJsonBytes + 1, ' '), "over the cap"},
        {"text that is not a map's object", "{}", "not a Tiled map"},
        {"another Tiled object", "{\"type\":\"tileset\",\"width\":1,\"height\":1,\"layers\":[]}", "not a map"},
        {"an isometric map", mapJson(layer, tileset, 4, 2, ",\"orientation\":\"isometric\""), "orientation"},
        {"an infinite map", mapJson(layer, tileset, 4, 2, ",\"infinite\":true"), "infinite"},
        {"a map of no width", mapJson(layer, tileset, 0, 2), "whole numbers of tiles"},
        {"a map over the cell cap", mapJson(layer, tileset, 100000, 100000), "size cap"},
        {"a map whose tiles have no size", "{\"type\":\"map\",\"width\":4,\"height\":2,\"tilewidth\":0,\"tileheight\":16,\"layers\":[],\"tilesets\":[]}", "tile size"},
        {"more tilesets than the cap", mapJson(layer, manyTilesets, 4, 2), "over the cap of 256"},
        {"a tileset that is a number", mapJson(layer, "5", 4, 2), "first gid"},
        {"a tileset with no first gid", mapJson(layer, "{\"name\":\"x\"}", 4, 2), "first gid"},
        {"an XML tileset", mapJson(layer, "{\"firstgid\":1,\"source\":\"t.tsx\"}", 4, 2), "XML"},
        {"a source that is not a tileset file", mapJson(layer, "{\"firstgid\":1,\"source\":\"text.txt\"}", 4, 2), "not a .tsj"},
        {"a source of one letter", mapJson(layer, "{\"firstgid\":1,\"source\":\"j\"}", 4, 2), "not a .tsj"},
        {"a source that is not there", mapJson(layer, "{\"firstgid\":1,\"source\":\"gone.tsj\"}", 4, 2), "could not be read"},
        {"an empty source", mapJson(layer, "{\"firstgid\":1,\"source\":\"\"}", 4, 2), "inside the map's folder"},
        {"a source with a NUL in it", mapJson(layer, "{\"firstgid\":1,\"source\":\"t\\u0000.tsj\"}", 4, 2), "inside the map's folder"},
        {"a source from the root", mapJson(layer, "{\"firstgid\":1,\"source\":\"/t.tsj\"}", 4, 2), "inside the map's folder"},
        {"a source with a drive", mapJson(layer, "{\"firstgid\":1,\"source\":\"C:/t.tsj\"}", 4, 2), "inside the map's folder"},
        {"a source with a colon in a file that is there", mapJson(layer, "{\"firstgid\":1,\"source\":\"x:y.tsj\"}", 4, 2), "inside the map's folder"},
        {"a source that climbs out", mapJson(layer, "{\"firstgid\":1,\"source\":\"a/../../t.tsj\"}", 4, 2), "inside the map's folder"},
        {"a valid tileset past the cap of an external file", mapJson(layer, "{\"firstgid\":1,\"source\":\"padded.tsj\"}", 4, 2), "could not be read"},
        {"an external tileset that is not JSON", mapJson(layer, "{\"firstgid\":1,\"source\":\"broken.tsj\"}", 4, 2), "not JSON"},
        {"an external tileset that is an array", mapJson(layer, "{\"firstgid\":1,\"source\":\"array.tsj\"}", 4, 2), "not an object"},
        {"a tileset with no image", mapJson(layer, ts("\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8,\"columns\":4"), 4, 2), "no single image"},
        {"a tileset whose image is outside", mapJson(layer, ts("\"image\":\"../x.png\",\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8,\"columns\":4"), 4, 2), "leaves the map's folder"},
        {"a margin", mapJson(layer, ts(imageFields + ",\"margin\":2"), 4, 2), "margin"},
        {"a margin that is a word", mapJson(layer, ts(imageFields + ",\"margin\":\"wide\""), 4, 2), "margin"},
        {"a spacing that is a word", mapJson(layer, ts(imageFields + ",\"spacing\":\"wide\""), 4, 2), "spacing"},
        {"a tile size that is a string", mapJson(layer, ts("\"image\":\"t.png\",\"tilewidth\":\"16\",\"tileheight\":16,\"tilecount\":8,\"columns\":4"), 4, 2), "whole number of pixels"},
        {"a tile size that is not the map's", mapJson(layer, ts("\"image\":\"t.png\",\"tilewidth\":8,\"tileheight\":16,\"tilecount\":8,\"columns\":4"), 4, 2), "one size"},
        {"no column count and no image size", mapJson(layer, ts("\"image\":\"t.png\",\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8"), 4, 2), "no column count"},
        {"an image narrower than a tile, and no column count", mapJson(layer, ts("\"image\":\"t.png\",\"imagewidth\":8,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16,\"tilecount\":8"), 4, 2), "column count is out of range"},
        {"no tile count and no image size", mapJson(layer, ts("\"image\":\"t.png\",\"tilewidth\":16,\"tileheight\":16,\"columns\":4"), 4, 2), "no tile count"},
        {"an image shorter than a tile, and no tile count", mapJson(layer, ts("\"image\":\"t.png\",\"imagewidth\":64,\"imageheight\":8,\"tilewidth\":16,\"tileheight\":16,\"columns\":4"), 4, 2), "tile count is out of range"},
        {"a layer with no data", withTiles(layerJson("L", 4, 2, "\"other\":1")), "no data"},
        {"a layer whose data is a number", withTiles(layerJson("L", 4, 2, "\"data\":5")), "no data"},
        {"string data with no encoding", withTiles(layerJson("L", 4, 2, "\"data\":\"AAAA\"")), "not base64"},
        {"gzip", withTiles(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"compression\":\"gzip\",\"data\":\"AAAA\"")), "gzip-compressed"},
        {"zstd", withTiles(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"compression\":\"zstd\",\"data\":\"AAAA\"")), "zstd-compressed"},
        {"a compression nobody reads", withTiles(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"compression\":\"lz4\",\"data\":\"AAAA\"")), "is not one that is read"},
        {"zlib that is not a stream", withTiles(layerJson("L", 4, 2, zlibHeader + "AAAAAAAAAAAA\"")), "not a valid stream"},
        {"zlib that is a short stream", withTiles(layerJson("L", 4, 2, zlibHeader + base64Encode(zlibStored(tileBytes({1, 2, 3}))) + "\"")), "inflates to"},
        {"plain data of the wrong size", withTiles(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"data\":\"" + base64Encode(tileBytes({1, 2, 3})) + "\"")), "the layer needs"},
        {"base64 that is not base64", withTiles(layerJson("L", 4, 2, "\"encoding\":\"base64\",\"data\":\"A*AA\"")), "not base64"},
        {"a layer with chunks", withTiles(layerJson("L", 4, 2, csvData(kGids), ",\"chunks\":[]")), "chunks"},
        {"a layer of no width", withTiles(layerJson("L", 0, 2, "\"data\":[]")), "whole numbers of tiles from 1"},
        {"a layer over the cell cap", withTiles(layerJson("L", 100000, 100000, "\"data\":[]")), "size cap"},
        {"an offset that is infinite", withTiles(layerJson("L", 4, 2, csvData(kGids), ",\"offsetx\":1e999")), "offset"},
        {"a rotated tile", withTiles(layerJson("L", 4, 2, "\"data\":[1,2,3,4,5,6,7,536870913]")), "diagonal"},
        {"a hexagonal rotation", withTiles(layerJson("L", 4, 2, "\"data\":[1,2,3,4,5,6,7,268435457]")), "hexagonal"},
        {"a gid no tileset has", withTiles(layerJson("L", 4, 2, "\"data\":[1,2,3,4,5,6,7,99]")), "no tileset has"},
        {"groups nested too deep", withTiles(deepGroups), "nested"},
        {"more tile layers than the cap", withTiles(manyLayers), "more than 1024"},
    };
    for (const Refusal& refusal : refusals) {
        TiledImport::Map map;
        std::string error;
        const bool refused = !TiledImport::Parse(refusal.json, dir.string(), map, error);
        CHECK_MSG(refused && mentions(error, refusal.phrase), std::string(refusal.what) + " is refused saying '" + refusal.phrase + "': " + (refused ? error : std::string("it was accepted")));
        CHECK_MSG(map.layers.empty() && map.tilesets.empty(), std::string(refusal.what) + " leaves nothing behind");
    }
    // With no folder named, the map's folder is the working directory: a relative source is read from it, and an ABSOLUTE source to a file that is there and valid is still refused.
    {
        TiledImport::Map map;
        std::string error;
        const std::string absolute = (dir / "t.tsj").generic_string();
        CHECK_MSG(!TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"" + absolute + "\"}", 4, 2), "", map, error) && mentions(error, "inside the map's folder"), "an absolute path to a tileset that is there is refused even with no folder named: " + error);
        const fs::path before = fs::current_path();
        fs::current_path(dir);
        const bool read = TiledImport::Parse(mapJson(layer, "{\"firstgid\":1,\"source\":\"t.tsj\"}", 4, 2), "", map, error);
        fs::current_path(before);
        CHECK_MSG(read && map.tilesets.size() == 1u, "and a relative one is read from the working directory: " + error);
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
}

static void testTiledWhatIsReadIsRead() {
    const std::string tileset = tilesetJson(1, "tiles");
    // A tileset that gives no column or tile count has them worked out from its image (64 x 32 of 16 pixel tiles: 4 columns, 8 tiles), and says its tile size.
    {
        const std::string worked = "{\"firstgid\":1,\"name\":\"T\",\"image\":\"t.png\",\"imagewidth\":64,\"imageheight\":32,\"tilewidth\":16,\"tileheight\":16}";
        const TiledImport::Map map = parseOk(mapJson(layerJson("L", 4, 2, csvData(kGids)), worked, 4, 2));
        CHECK_MSG(map.tilesets.size() == 1 && map.tilesets[0].columns == 4u && map.tilesets[0].tileCount == 8u && map.tilesets[0].tileWidth == 16u && map.tilesets[0].tileHeight == 16u,
                  "columns and the count come from the image, and the tile size is kept");
    }
    // A tile whose class is not one the engine knows is decoration: no table (and so no collider) from a tileset whose only class is "foo".
    {
        const TiledImport::Map map = parseOk(mapJson(layerJson("L", 4, 2, csvData(kGids)), tilesetJson(1, "tiles", "[{\"id\":0,\"class\":\"foo\"}]"), 4, 2));
        CHECK_MSG(map.tilesets.size() == 1 && map.tilesets[0].shapes.empty(), "a class the engine does not know classifies nothing");
    }
    // A layer's own visibility and offset are read; entries of "layers" that are not objects are skipped; a layer inside a group is read in file order.
    {
        const std::string hidden = layerJson("Hidden", 4, 2, csvData(kGids), ",\"visible\":false,\"offsetx\":32,\"offsety\":16");
        const TiledImport::Map map = parseOk(mapJson("5,\"junk\"," + hidden + ",{\"type\":\"group\",\"layers\":[" + layerJson("Inside", 4, 2, csvData(kGids)) + "]}", tileset, 4, 2));
        CHECK_MSG(map.layers.size() == 2 && map.layers[0].name == "Hidden" && map.layers[1].name == "Inside" && map.layers[1].sortKey == 1, "two tile layers, the one in the group second");
        CHECK_MSG(!map.layers[0].visible && map.layers[0].offsetX == 32.0f && map.layers[0].offsetY == 16.0f && map.layers[1].visible, "visibility and offsets are read");
        entt::registry registry;
        const auto made = TiledImport::Instantiate(registry, map);
        CHECK_MSG(made.size() == 2 && !registry.get<RenderableComponent>(made[0]).isVisible && registry.get<RenderableComponent>(made[1]).isVisible, "and a hidden layer makes a hidden entity");
    }
    // Tilesets and chunks that have no cells make no entity; one that does is named by its tileset when a layer has more than one, and by its place when a layer is chunked.
    {
        std::vector<uint32_t> gids(600u * 2u, 0);
        for (uint32_t column = 0; column < 600; ++column) gids[column] = 1;                  // tileset one along row 0, the whole width
        for (uint32_t column = 0; column < 10; ++column) gids[600u + column] = 9;            // tileset two, only in the first ten columns of row 1
        const TiledImport::Map map = parseOk(mapJson(layerJson("Wide", 600, 2, csvData(gids)), tilesetJson(1, "a") + "," + tilesetJson(9, "b"), 600, 2));
        entt::registry registry;
        const auto made = TiledImport::Instantiate(registry, map);
        size_t aChunks = 0, bChunks = 0;
        bool named = true;
        for (const entt::entity entity : made) {
            const std::string& name = registry.get<TagComponent>(entity).tag;
            if (name.find("[a]") != std::string::npos) ++aChunks;
            if (name.find("[b]") != std::string::npos) ++bChunks;
            named = named && name.find("Wide") == 0 && name.find("[") != std::string::npos && name.find("(") != std::string::npos;
        }
        CHECK_MSG(aChunks == 3u && bChunks == 1u && made.size() == 4u, "three chunks of the first tileset and ONE of the second (the other two chunks of it have no cell): " + std::to_string(aChunks) + " and " + std::to_string(bChunks));
        CHECK_MSG(named, "each named by its layer, its tileset and its chunk");
        // A layer that uses only the second of two tilesets makes entities for it alone, named for the layer only.
        std::vector<uint32_t> onlyB(8, 9);
        const TiledImport::Map second = parseOk(mapJson(layerJson("Only", 4, 2, csvData(onlyB)), tilesetJson(1, "a") + "," + tilesetJson(9, "b"), 4, 2));
        entt::registry registry2;
        const auto madeTwo = TiledImport::Instantiate(registry2, second);
        CHECK_MSG(madeTwo.size() == 1 && registry2.get<TagComponent>(madeTwo[0]).tag == "Only", "a layer of one tileset's tiles makes one entity named for the layer: " + (madeTwo.empty() ? std::string("none") : registry2.get<TagComponent>(madeTwo[0]).tag));
        // And a layer with no tile at all makes none.
        const TiledImport::Map empty = parseOk(mapJson(layerJson("Nothing", 4, 2, csvData(std::vector<uint32_t>(8, 0))), tileset, 4, 2));
        entt::registry registry3;
        CHECK_MSG(TiledImport::Instantiate(registry3, empty).empty(), "a layer of no tiles makes no entity");
    }
    // Text left in the result of an earlier call is not the answer to this one.
    {
        TiledImport::Map map = parseOk(mapJson(layerJson("L", 4, 2, csvData(kGids)), tileset, 4, 2));
        std::string error = "stale reason";
        CHECK(TiledImport::Parse(mapJson(layerJson("Again", 4, 2, csvData(kGids)), tileset, 4, 2), "assets/maps", map, error));
        CHECK_MSG(error.empty() && map.layers.size() == 1 && map.layers[0].name == "Again", "a call that works clears the reason of the one before and replaces its map");
        CHECK(!TiledImport::Parse("{not json", "assets/maps", map, error));
        CHECK_MSG(!error.empty() && map.layers.empty(), "and one that does not leaves no map");
    }
}

static void testBase64IsDecodedAsTheAlphabetSaysAndNothingElse() {
    std::vector<uint8_t> out = {9, 9, 9, 9, 9};
    CHECK_MSG(TiledImport::DecodeBase64("AAAA", out) && out == std::vector<uint8_t>({0, 0, 0}), "what was in the result is replaced");
    CHECK_MSG(TiledImport::DecodeBase64("AA AA\n\t\r", out) && out.size() == 3, "white space between the characters is skipped");
    CHECK_MSG(TiledImport::DecodeBase64("TWFu", out) && out == std::vector<uint8_t>({'M', 'a', 'n'}), "the alphabet is the standard one");
    CHECK_MSG(TiledImport::DecodeBase64("TWE=", out) && out == std::vector<uint8_t>({'M', 'a'}) && TiledImport::DecodeBase64("TQ==", out) && out == std::vector<uint8_t>({'M'}), "and padding takes its bytes");
    CHECK_MSG(!TiledImport::DecodeBase64("A*AA", out) && out.empty(), "a character outside the alphabet is refused, whatever was in the result");
    CHECK_MSG(!TiledImport::DecodeBase64("AA=A", out), "padding in the middle is refused");
    CHECK_MSG(!TiledImport::DecodeBase64("A===", out), "three of padding is refused");
    CHECK_MSG(!TiledImport::DecodeBase64("AAA", out) && !TiledImport::DecodeBase64("AAAAA", out), "a length that is not a whole number of groups is refused");
    CHECK_MSG(!TiledImport::DecodeBase64("AAAA", out, 2) && TiledImport::DecodeBase64("AAAA", out, 3), "and a result over the bound is refused before it is made");
}

int main() {
    testAFreshMapIsEmptyEverywhereAndDrawsNothing();
    testSetGrowsTheVectorAndRefusesTheOutside();
    testACellPacksItsIndexAndFlips();
    testResizeKeepsWhatStillFits();

    testCellZeroHangsFromTheOriginAndRowsRunDown();
    testCellFromLocalIsTheInverseOfCellRect();
    testARayFindsTheCellItLandsOn();

    testOneCellIsOneQuadInTheRightPlace();
    testTheWindingFacesTheCameraASpriteFaces();
    testTheTextureCornersAreTheAtlasCell();
    testFlipsSwapOneAxisAndLeaveTheOther();
    testEmptyCellsAreSkippedAndIndicesStayInRange();
    testACellPastTheAtlasIsNotDrawnAndIsCounted();
    testAnAtlasPastThirtyTwoBitsStillDrawsItsCells();
    testTheCapIsEnforcedWhereTheCellsAreAllocated();
    testADegenerateAtlasBakesNothing();

    testTheContentHashSeesWhatTheBakeReads();
    testTheShapeOfAnEmptyMapIsStillContent();

    testFirstSightUploadsAndASettledMapCostsNothing();
    testARenderableRecreatedInTheInspectorGetsTheMapBack();
    testAChangedMapReplacesBehindTheSameId();
    testAnEmptiedMapStopsDrawingAndKeepsItsSlot();
    testAMapThatNeverDrewNeverTouchesTheRegistry();
    testTwoMapsAreTwoKeysAndAReloadReusesASlot();

    testAMapSurvivesARoundTrip();
    testAShortOrLongCellsArrayIsToleratedAndAMissingOneIsEmpty();
    testAFileNamingAnOverCapSizeLoadsEmptyAtTheDefaultSize();

    testTheStateHashSeesTheCellsAndNotTheAtlas();
    testANeverWrittenMapAndOneFilledWithEmptiesHashAlike();
    testAnInactiveMapIsNeitherBakedNorUploaded();

    testTiledJsonCsvLayerBecomesCellsWithFlipsAndGids();
    testAnImportedMapIsSolidWhereItIsDrawn();
    testATileThatIsNotSquareCollidesAsASquareOfItsLongerSide();
    testAMapIsHeldToATotalOfCellsAndToWhatItWouldInstance();
    testTheImporterPlacesAndSizesWhatTheFileSays();
    testTheEntitiesOfALayerAreMadeByTilesetThenChunk();
    testATilesetFilesImageIsRelativeToTheTilesetFile();
    testAnImagePathThatNamesNoFileInsideTheFolderIsRefused();
    testTilesetClassesAreMatchedLikeAPersonTypesThemAndWhatIsNotKnownIsSaid();
    testTiledBase64ZlibLayerDecodesToTheSameCells();
    testTiledThingsTheAtlasCannotHoldAreRefusedByName();
    testTiledExternalTilesetsAreLoadedFromJsonAndRefusedFromXml();
    testTiledLayerOrderBecomesSortKey();
    testTiledTileClassesFillTheCollisionTableAndLayersSplitPerTilesetAndChunk();
    testTiledEveryRefusalSaysItsOwnReason();
    testTiledWhatIsReadIsRead();
    testBase64IsDecodedAsTheAlphabetSaysAndNothingElse();

    return test::summary("test_tilemap", 642);
}
