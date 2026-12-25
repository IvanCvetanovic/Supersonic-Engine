// Formations (card HS7): the shapes, the groups and who takes which slot, the leader that the group follows, breaking and reforming, and the state a
// checkpoint and the oracle see. CPU only, no device.
//
// Positions on an XZ ground are (x, z).

#include "TestHarness.hpp"

#include "core/Formations.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

std::string text(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

std::string text(const std::vector<FormationSlot>& slots) {
    std::string out;
    for (const FormationSlot& slot : slots) out += text(slot.offset) + "/" + std::to_string(slot.rank) + " ";
    return out;
}

struct Expected {
    float x;
    float y;
    uint32_t rank;
};

// Whether a table is the expected one, to a micrometre. The oracle of every pinned table below; testTheTableComparisonCanFail shows it can say no.
bool sameTable(const std::vector<FormationSlot>& slots, const std::vector<Expected>& expected) {
    if (slots.size() != expected.size()) return false;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (std::fabs(slots[i].offset.x - expected[i].x) > 1e-5f || std::fabs(slots[i].offset.y - expected[i].y) > 1e-5f) return false;
        if (slots[i].rank != expected[i].rank) return false;
    }
    return true;
}

FormationTemplate shaped(FormationShape shape, float spacing, uint32_t columns = 0) {
    FormationTemplate out;
    out.shape = shape;
    out.spacing = spacing;
    out.columns = columns;
    return out;
}

void table(const char* what, const FormationTemplate& shape, uint32_t count, const std::vector<Expected>& expected) {
    const std::vector<FormationSlot> slots = FormationSlots(shape, count);
    CHECK_MSG(sameTable(slots, expected), std::string(what) + ": " + text(slots));
}

// ---- the slot tables ----------------------------------------------------------------------------------------------------------------------

void testTheSlotTables() {
    table("a line of four", shaped(FormationShape::Line, 2.0f), 4, {{-3, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {3, 0, 0}});
    table("a line of three files", shaped(FormationShape::Line, 2.0f, 3), 5, {{-2, 0.8f, 0}, {0, 0.8f, 0}, {2, 0.8f, 0}, {-1, -1.2f, 1}, {1, -1.2f, 1}});
    table("a column of four", shaped(FormationShape::Column, 1.5f), 4, {{0, 2.25f, 0}, {0, 0.75f, 1}, {0, -0.75f, 2}, {0, -2.25f, 3}});
    table("a double column", shaped(FormationShape::Column, 2.0f, 2), 4, {{-1, 1, 0}, {1, 1, 0}, {-1, -1, 1}, {1, -1, 1}});
    table("a box of nine", shaped(FormationShape::Box, 1.0f), 9,
          {{-1, 1, 0}, {0, 1, 0}, {1, 1, 0}, {-1, 0, 1}, {0, 0, 1}, {1, 0, 1}, {-1, -1, 2}, {0, -1, 2}, {1, -1, 2}});
    table("a box of five", shaped(FormationShape::Box, 2.0f), 5, {{-2, 0.8f, 0}, {0, 0.8f, 0}, {2, 0.8f, 0}, {-1, -1.2f, 1}, {1, -1.2f, 1}});
    table("a box of ten is four across", shaped(FormationShape::Box, 1.0f), 10,
          {{-1.5f, 0.8f, 0}, {-0.5f, 0.8f, 0}, {0.5f, 0.8f, 0}, {1.5f, 0.8f, 0}, {-1.5f, -0.2f, 1}, {-0.5f, -0.2f, 1}, {0.5f, -0.2f, 1}, {1.5f, -0.2f, 1},
           {-0.5f, -1.2f, 2}, {0.5f, -1.2f, 2}});
    const float w6 = 8.0f / 3.0f;
    table("a wedge of six", shaped(FormationShape::Wedge, 2.0f), 6,
          {{0, w6, 0}, {-1, w6 - 2, 1}, {1, w6 - 2, 1}, {-2, w6 - 4, 2}, {0, w6 - 4, 2}, {2, w6 - 4, 2}});
    table("a wedge of five", shaped(FormationShape::Wedge, 2.0f), 5, {{0, 2.4f, 0}, {-1, 0.4f, 1}, {1, 0.4f, 1}, {-1, -1.6f, 2}, {1, -1.6f, 2}});
    const float r4 = std::sqrt(2.0f);
    table("a circle of four", shaped(FormationShape::Circle, 2.0f), 4, {{0, r4, 0}, {r4, 0, 0}, {0, -r4, 0}, {-r4, 0, 0}});
    const float h = 0.8660254f;
    table("a circle of six", shaped(FormationShape::Circle, 1.0f), 6, {{0, 1, 0}, {h, 0.5f, 0}, {h, -0.5f, 0}, {0, -1, 0}, {-h, -0.5f, 0}, {-h, 0.5f, 0}});
    table("a circle of one", shaped(FormationShape::Circle, 3.0f), 1, {{0, 0, 0}});
    table("a circle of two", shaped(FormationShape::Circle, 2.0f), 2, {{0, 1, 0}, {0, -1, 0}});
    for (const FormationShape shape : {FormationShape::Line, FormationShape::Column, FormationShape::Wedge, FormationShape::Box, FormationShape::Circle}) {
        table("one unit stands on the leader", shaped(shape, 1.5f), 1, {{0, 0, 0}});
    }

    FormationTemplate custom;
    custom.shape = FormationShape::Custom;
    custom.spacing = kNan;   // not read
    custom.offsets = {{0.0f, 3.0f}, {1.0f, -1.0f}, {-1.0f, -1.0f}, {0.0f, 0.0f}};
    table("a custom shape as written", custom, 3, {{0, 3, 0}, {1, -1, 1}, {-1, -1, 1}});
    table("a custom shape, all of it", custom, 4, {{0, 3, 0}, {1, -1, 2}, {-1, -1, 2}, {0, 0, 1}});
}

void testEveryShapeKeepsItsSpacing() {
    for (const FormationShape shape : {FormationShape::Line, FormationShape::Column, FormationShape::Wedge, FormationShape::Box, FormationShape::Circle}) {
        for (uint32_t count : {2u, 3u, 7u, 12u, 30u, 101u}) {
            const std::vector<FormationSlot> slots = FormationSlots(shaped(shape, 1.25f), count);
            CHECK(slots.size() == count);
            float closest = 1e9f;
            glm::vec2 mean(0.0f);
            for (size_t i = 0; i < slots.size(); ++i) {
                mean += slots[i].offset;
                for (size_t j = i + 1; j < slots.size(); ++j) closest = std::min(closest, glm::length(slots[i].offset - slots[j].offset));
            }
            mean /= static_cast<float>(count);
            const std::string name = "shape " + std::to_string(static_cast<int>(shape)) + " of " + std::to_string(count);
            CHECK_MSG(std::fabs(closest - 1.25f) < 1e-4f, name + ": the closest two are " + std::to_string(closest) + " apart");
            CHECK_MSG(glm::length(mean) < 1e-3f, name + ": the middle is at " + text(mean));
        }
    }
}

void testWhatIsNotAShape() {
    for (const float spacing : {0.0f, -1.0f, kNan, kInf}) CHECK(FormationSlots(shaped(FormationShape::Line, spacing), 3).empty());
    CHECK(FormationSlots(shaped(FormationShape::Line, 1.0f), 0).empty());
    FormationTemplate custom;
    custom.shape = FormationShape::Custom;
    custom.offsets = {{0.0f, 0.0f}, {1.0f, 0.0f}};
    CHECK(FormationSlots(custom, 3).empty());
    custom.offsets = {{0.0f, 0.0f}, {kNan, 0.0f}, {1.0f, 0.0f}};
    CHECK(FormationSlots(custom, 3).empty());
    CHECK(FormationSlots(custom, 1).size() == 1);   // only the slots it uses are read
}

void testTheTableComparisonCanFail() {
    const std::vector<Expected> line = {{-3, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {3, 0, 0}};
    CHECK(sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), line));
    std::vector<Expected> moved = line;
    moved[2].x = 1.001f;
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), moved));
    std::vector<Expected> ranked = line;
    ranked[3].rank = 1;
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), ranked));
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 3), line));
}

// ---- in the world ----------------------------------------------------------------------------------------------------------------------------

void testRightIsAViewersRight() {
    // Facing +Z on the XZ ground, a unit's right is -X; facing +X on XY, its right is -Y. A slot ahead is along the heading.
    const glm::vec2 xz = FormationSlotPosition(NavBounds::Plane::XZ, {10.0f, 20.0f}, {0.0f, 1.0f}, {2.0f, 3.0f});
    CHECK_MSG(glm::length(xz - glm::vec2(8.0f, 23.0f)) < 1e-5f, text(xz));
    const glm::vec2 xy = FormationSlotPosition(NavBounds::Plane::XY, {10.0f, 20.0f}, {1.0f, 0.0f}, {2.0f, 3.0f});
    CHECK_MSG(glm::length(xy - glm::vec2(13.0f, 18.0f)) < 1e-5f, text(xy));
    const glm::vec2 turned = FormationSlotPosition(NavBounds::Plane::XZ, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f});
    CHECK_MSG(glm::length(turned - glm::vec2(0.0f, 1.0f)) < 1e-5f, text(turned));
}

} // namespace

static void runTests() {
    testTheSlotTables();
    testEveryShapeKeepsItsSpacing();
    testWhatIsNotAShape();
    testTheTableComparisonCanFail();
    testRightIsAViewersRight();
}

TEST_MAIN("test_formations", 1)
