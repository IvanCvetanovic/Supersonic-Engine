#pragma once

// THE MINIMAP (HS13): a picture of the map built from simulation data, not a second render of the scene, and a click on it turned back into a world point.
//
// This file is pure: the picture, the mapping between the world and the picture, the composer and the picker. No registry, no ImGui, no Vulkan. What reads the registry
// (the terrain bake, the unit dots, the fog layer, the camera's outline) is core/MinimapScene.hpp.
//
// PRESENTATION: nothing here is a component, saved, hashed or read by the simulation. A game composes a picture a few times a second (5 to 10 Hz), hands it to
// UIImageStore (Create once, Update after) and puts the handle in a UIImageComponent:
//
//     MinimapBuilder::Compose(mapping, style, layers, dots, outlines, image);
//     if (handle == 0) handle = store->Create(image.rgba.data(), image.width, image.height);
//     else store->Update(handle, image.rgba.data(), image.width, image.height);
//     registry.get<UIImageComponent>(minimapEntity).texture = handle;

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <glm/glm.hpp>

#include "core/NavGrid.hpp"
#include "core/UICanvas.hpp"

namespace Supersonic {

using MinimapColour = std::array<uint8_t, 4>;   // red, green, blue, alpha (straight, not premultiplied)

// An RGBA8 picture, row 0 first, as UIImageStore takes it.
struct MinimapImage {
    uint32_t width{0};
    uint32_t height{0};
    std::vector<uint8_t> rgba;

    // Transparent black off the picture.
    MinimapColour At(uint32_t x, uint32_t y) const;
};

// The rectangle of the world a map, or a layer of it, covers. `origin` is the corner NavBounds calls its origin: the least x and z on XZ, the least x and the GREATEST y
// on XY. `extent` is how far it goes across (+x) and along (+z; on XY, -y). On the picture across is right and along is down, so north (-z, or +y on XY) is up.
struct MinimapArea {
    glm::vec3 origin{0.0f};
    glm::vec2 extent{0.0f};
    NavBounds::Plane plane{NavBounds::Plane::XZ};

    // What a grid of width x height cells on `bounds` covers (the vision grid's, the navigation grid's).
    static MinimapArea Of(const NavBounds& bounds, uint32_t width, uint32_t height);

    // A finite origin and an extent above zero.
    bool Usable() const;

    // Across and along from the origin, in world units (the height off the plane is dropped).
    glm::dvec2 Local(const glm::vec3& world) const;
    // The point of the plane there: y is origin.y on XZ, z is origin.z on XY.
    glm::vec3 World(const glm::dvec2& local) const;
};

// Where an area lies on a picture of width x height pixels: ONE scale on both axes, so the world keeps its shape, the map centred and the rest of the picture outside it.
// Picture coordinates are continuous: pixel (x, y) covers [x, x+1) x [y, y+1), its middle at (x + 0.5, y + 0.5).
class MinimapMapping {
public:
    static constexpr uint32_t kMaxSide = 4096;

    MinimapMapping() = default;
    // Not valid for an area that is not usable or a side of 0 or over kMaxSide.
    MinimapMapping(const MinimapArea& area, uint32_t width, uint32_t height);

    bool Valid() const { return m_scale > 0.0; }
    const MinimapArea& Area() const { return m_area; }
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    double Scale() const { return m_scale; }   // pixels per world unit
    glm::dvec2 Min() const { return m_min; }   // the map on the picture, in pixels
    glm::dvec2 Max() const { return m_max; }

    // Where a world point is on the picture; off the map it is outside [Min, Max].
    glm::dvec2 ToPicture(const glm::vec3& world) const;
    // The point of the map at a picture position: nothing off the map (its edges count as on it) or for a position that is not a number, unless `clamp`, which takes
    // the nearest point of the map.
    std::optional<glm::vec3> ToWorld(const glm::dvec2& pixel, bool clamp = false) const;

private:
    MinimapArea m_area{};
    uint32_t m_width{0};
    uint32_t m_height{0};
    double m_scale{0.0};
    glm::dvec2 m_min{0.0};
    glm::dvec2 m_max{0.0};
};

// What a picture is made of, besides the map's own rectangle. Every colour is straight alpha and goes over what is already there (source over).

// A unit: a disc of the pixels with dx*dx + dy*dy <= r*r + r about the pixel its position is in (r = 0 is that one pixel, 1 is the three by three square).
struct MinimapDot {
    glm::vec3 position{0.0f};
    MinimapColour colour{255, 255, 255, 255};
    uint8_t radius{1};
};

// A closed line through world points (the camera's view on the ground). Fewer than two points draw nothing; two draw one line.
struct MinimapOutline {
    std::vector<glm::vec3> points;
    MinimapColour colour{255, 255, 255, 255};
};

// A picture over its own part of the world (the baked terrain, the fog), sampled at the middle of each of the map's pixels, nearest texel. It is skipped when it is
// null, empty, of another size than it says, or on another plane than the map.
struct MinimapLayer {
    const MinimapImage* image{nullptr};
    MinimapArea area{};
};

struct MinimapStyle {
    MinimapColour outside{0, 0, 0, 255};     // the letterbox
    MinimapColour ground{40, 40, 40, 255};   // the map under every layer
};

// How a height is coloured: bands by height (linear between two, flat past the ends, in the order given, which should rise), shaded by the slope as if lit from the
// picture's top left, and `none` where there is no ground (and for every pixel with no band at all).
struct MinimapBand {
    int32_t heightMm{0};
    MinimapColour colour{0, 0, 0, 255};
};

struct MinimapTerrainStyle {
    std::vector<MinimapBand> bands;
    // How hard the slope shades, in hundredths: a slope of 1 (45 degrees) along one axis changes the brightness by this much; 0 is flat colour.
    int32_t reliefPercent{35};
    MinimapColour none{30, 34, 40, 255};

    // Greens rising through brown and grey to snow, at 0, 4, 10, 18 and 26 metres.
    static MinimapTerrainStyle Default();
};

namespace MinimapBuilder {

// `out` becomes a picture of the mapping's size (empty for a mapping that is not valid): the letterbox colour; over the map (the pixels whose middle is on it) the
// ground colour, then the layers in order, then the dots in the order given, then the outlines. Dots and outlines never paint the letterbox, and an outline paints a
// pixel once however many of its edges cross it.
void Compose(const MinimapMapping& mapping, const MinimapStyle& style, const std::vector<MinimapLayer>& layers, const std::vector<MinimapDot>& dots,
             const std::vector<MinimapOutline>& outlines, MinimapImage& out);

// A picture of width x height pixels from a ground height in whole millimetres for each (row by row) and whether there is ground there (`covered`, not 0), the pixels
// `spacing` world units apart across and along (the slope is the height's change over that distance; where a neighbour has no ground the slope is taken from the other
// side alone, or none). `out` is empty for sizes that do not match, a side of 0, or a spacing that is not above zero.
void ColourHeights(const std::vector<int32_t>& heightMm, const std::vector<uint8_t>& covered, uint32_t width, uint32_t height, const glm::vec2& spacing,
                   const MinimapTerrainStyle& style, MinimapImage& out);

} // namespace MinimapBuilder

// A click to the world and back. `shown` is where the picture is drawn in the window (MinimapScene::ImageRect), `uvMin` and `uvMax` the part of the picture it shows
// (UIImageComponent's; a flipped pair mirrors it). Window positions are the pointer's (Input, ViewportInfo).
namespace MinimapPicker {

// The point of the world under a window position. Nothing outside `shown`, off the map, for a rectangle or a uv span of no size, or for a mapping that is not valid;
// with `clamp` (a drag that started on the minimap and left it), the nearest point of the rectangle and then of the map.
std::optional<glm::vec3> ScreenToWorld(const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax, const glm::vec2& screen,
                                       bool clamp = false);

// Where a world point is drawn in the window (a marker over the minimap); it may be outside `shown`.
std::optional<glm::vec2> WorldToScreen(const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax, const glm::vec3& world);

} // namespace MinimapPicker

} // namespace Supersonic
