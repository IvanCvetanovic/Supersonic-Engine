#include "core/Minimap.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Supersonic {

namespace {

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The size of the shown rectangle and the uv span of the picture in it, or false for a view that shows nothing.
bool shownPicture(const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax, glm::dvec2& size, glm::dvec2& span) {
    if (!finite(shown.min) || !finite(shown.max) || !finite(uvMin) || !finite(uvMax)) return false;
    size = glm::dvec2(shown.max) - glm::dvec2(shown.min);
    span = glm::dvec2(uvMax) - glm::dvec2(uvMin);
    return size.x > 0.0 && size.y > 0.0 && span.x != 0.0 && span.y != 0.0;
}

} // namespace

MinimapColour MinimapImage::At(uint32_t x, uint32_t y) const {
    if (x >= width || y >= height) return {};
    const size_t at = (static_cast<size_t>(y) * width + x) * 4;
    if (at + 4 > rgba.size()) return {};
    return {rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]};
}

MinimapArea MinimapArea::Of(const NavBounds& bounds, uint32_t width, uint32_t height) {
    MinimapArea area;
    area.origin = bounds.origin;
    area.extent = {static_cast<float>(width) * bounds.cellSize, static_cast<float>(height) * bounds.cellSize};
    area.plane = bounds.plane;
    return area;
}

bool MinimapArea::Usable() const {
    return finite(origin) && finite(extent) && extent.x > 0.0f && extent.y > 0.0f;
}

glm::dvec2 MinimapArea::Local(const glm::vec3& world) const {
    const double across = static_cast<double>(world.x) - origin.x;
    const double along = plane == NavBounds::Plane::XY ? static_cast<double>(origin.y) - world.y : static_cast<double>(world.z) - origin.z;
    return {across, along};
}

glm::vec3 MinimapArea::World(const glm::dvec2& local) const {
    const float x = static_cast<float>(origin.x + local.x);
    if (plane == NavBounds::Plane::XY) return {x, static_cast<float>(origin.y - local.y), origin.z};
    return {x, origin.y, static_cast<float>(origin.z + local.y)};
}

MinimapMapping::MinimapMapping(const MinimapArea& area, uint32_t width, uint32_t height) : m_area(area), m_width(width), m_height(height) {
    if (!area.Usable() || width == 0 || height == 0 || width > kMaxSide || height > kMaxSide) return;
    m_scale = std::min(width / static_cast<double>(area.extent.x), height / static_cast<double>(area.extent.y));
    const glm::dvec2 size = glm::dvec2(area.extent) * m_scale;
    m_min = (glm::dvec2(width, height) - size) * 0.5;
    m_max = m_min + size;
}

glm::dvec2 MinimapMapping::ToPicture(const glm::vec3& world) const { return m_min + m_area.Local(world) * m_scale; }

std::optional<glm::vec3> MinimapMapping::ToWorld(const glm::dvec2& pixel, bool clamp) const {
    if (!Valid() || std::isnan(pixel.x) || std::isnan(pixel.y)) return std::nullopt;
    glm::dvec2 at = pixel;
    if (clamp) {
        at = {std::clamp(at.x, m_min.x, m_max.x), std::clamp(at.y, m_min.y, m_max.y)};
    } else if (!(at.x >= m_min.x && at.x <= m_max.x && at.y >= m_min.y && at.y <= m_max.y)) {
        return std::nullopt;
    }
    return m_area.World((at - m_min) / m_scale);
}

namespace {

// Source over, straight alpha, in whole numbers.
void over(uint8_t* to, const uint8_t* colour) {
    const uint32_t alpha = colour[3];
    if (alpha == 0) return;
    if (alpha == 255) {
        std::memcpy(to, colour, 4);
        return;
    }
    const uint32_t below = static_cast<uint32_t>(to[3]) * (255 - alpha);
    const uint32_t both = alpha * 255 + below;   // the result's alpha, times 255
    for (int i = 0; i < 3; ++i) to[i] = static_cast<uint8_t>((colour[i] * alpha * 255 + to[i] * below + both / 2) / both);
    to[3] = static_cast<uint8_t>((both + 127) / 255);
}

// The pixels of a picture whose middle is on the map: x0..x1 by y0..y1, inclusive (empty when the map is thinner than a pixel).
struct MapPixels {
    int x0{0}, x1{-1}, y0{0}, y1{-1};

    explicit MapPixels(const MinimapMapping& mapping)
        : x0(std::max(0, static_cast<int>(std::ceil(mapping.Min().x - 0.5)))),
          x1(std::min(static_cast<int>(mapping.Width()) - 1, static_cast<int>(std::floor(mapping.Max().x - 0.5)))),
          y0(std::max(0, static_cast<int>(std::ceil(mapping.Min().y - 0.5)))),
          y1(std::min(static_cast<int>(mapping.Height()) - 1, static_cast<int>(std::floor(mapping.Max().y - 0.5)))) {}

    bool Empty() const { return x1 < x0 || y1 < y0; }
    bool Has(int x, int y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    // The map's pixel at a position on the map (its far edges belong to the last pixels).
    glm::ivec2 At(const glm::dvec2& p) const {
        return {static_cast<int>(std::clamp(std::floor(p.x), static_cast<double>(x0), static_cast<double>(x1))),
                static_cast<int>(std::clamp(std::floor(p.y), static_cast<double>(y0), static_cast<double>(y1)))};
    }
};

// The part of the segment a-b inside [low, high] (Liang-Barsky); false when there is none.
bool clipSegment(glm::dvec2& a, glm::dvec2& b, const glm::dvec2& low, const glm::dvec2& high) {
    const glm::dvec2 along = b - a;
    const std::array<double, 4> step{-along.x, along.x, -along.y, along.y};
    const std::array<double, 4> room{a.x - low.x, high.x - a.x, a.y - low.y, high.y - a.y};
    double enter = 0.0;
    double leave = 1.0;
    for (int side = 0; side < 4; ++side) {
        if (step[side] == 0.0) {
            if (room[side] < 0.0) return false;
            continue;
        }
        const double t = room[side] / step[side];
        if (step[side] < 0.0) enter = std::max(enter, t);
        else leave = std::min(leave, t);
    }
    if (enter > leave) return false;
    b = a + along * leave;
    a = a + along * enter;
    return true;
}

void markLine(std::vector<uint8_t>& mask, uint32_t width, glm::ivec2 from, const glm::ivec2& to) {
    const int dx = std::abs(to.x - from.x);
    const int dy = -std::abs(to.y - from.y);
    const int sx = from.x < to.x ? 1 : -1;
    const int sy = from.y < to.y ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        mask[static_cast<size_t>(from.y) * width + static_cast<size_t>(from.x)] = 1;
        if (from == to) return;
        const int twice = 2 * error;
        if (twice >= dy) {
            error += dy;
            from.x += sx;
        }
        if (twice <= dx) {
            error += dx;
            from.y += sy;
        }
    }
}

} // namespace

namespace MinimapBuilder {

void Compose(const MinimapMapping& mapping, const MinimapStyle& style, const std::vector<MinimapLayer>& layers, const std::vector<MinimapDot>& dots,
             const std::vector<MinimapOutline>& outlines, MinimapImage& out) {
    if (!mapping.Valid()) {
        out = {};
        return;
    }
    const uint32_t width = mapping.Width();
    const uint32_t height = mapping.Height();
    out.width = width;
    out.height = height;
    out.rgba.resize(static_cast<size_t>(width) * height * 4);
    for (size_t i = 0; i < out.rgba.size(); i += 4) std::memcpy(&out.rgba[i], style.outside.data(), 4);
    const MapPixels map(mapping);
    if (map.Empty()) return;
    const auto pixel = [&](int x, int y) { return &out.rgba[(static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4]; };

    for (int y = map.y0; y <= map.y1; ++y) {
        for (int x = map.x0; x <= map.x1; ++x) over(pixel(x, y), style.ground.data());
    }

    for (const MinimapLayer& layer : layers) {
        const MinimapImage* image = layer.image;
        if (!image || image->width == 0 || image->height == 0 || image->rgba.size() != static_cast<size_t>(image->width) * image->height * 4) continue;
        if (!layer.area.Usable() || layer.area.plane != mapping.Area().plane) continue;
        // Where the map's corner is in the layer, so that a pixel's place in the layer is worked in doubles from there.
        const glm::dvec2 corner = layer.area.Local(mapping.Area().origin);
        for (int y = map.y0; y <= map.y1; ++y) {
            const double along = (corner.y + (y + 0.5 - mapping.Min().y) / mapping.Scale()) / layer.area.extent.y;
            if (!(along >= 0.0 && along <= 1.0)) continue;
            const uint32_t ty = std::min(static_cast<uint32_t>(along * image->height), image->height - 1);
            for (int x = map.x0; x <= map.x1; ++x) {
                const double across = (corner.x + (x + 0.5 - mapping.Min().x) / mapping.Scale()) / layer.area.extent.x;
                if (!(across >= 0.0 && across <= 1.0)) continue;
                const uint32_t tx = std::min(static_cast<uint32_t>(across * image->width), image->width - 1);
                over(pixel(x, y), &image->rgba[(static_cast<size_t>(ty) * image->width + tx) * 4]);
            }
        }
    }

    for (const MinimapDot& dot : dots) {
        if (!finite(dot.position)) continue;
        const glm::dvec2 at = mapping.ToPicture(dot.position);
        const int r = dot.radius;
        // Too far off the picture to reach it, before anything becomes an int.
        if (!(at.x >= -r - 1.0 && at.x <= width + r + 1.0 && at.y >= -r - 1.0 && at.y <= height + r + 1.0)) continue;
        const bool onMap = at.x >= mapping.Min().x && at.x <= mapping.Max().x && at.y >= mapping.Min().y && at.y <= mapping.Max().y;
        const glm::ivec2 centre = onMap ? map.At(at) : glm::ivec2(static_cast<int>(std::floor(at.x)), static_cast<int>(std::floor(at.y)));
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (dx * dx + dy * dy <= r * r + r && map.Has(centre.x + dx, centre.y + dy)) over(pixel(centre.x + dx, centre.y + dy), dot.colour.data());
            }
        }
    }

    std::vector<uint8_t> mask;
    for (const MinimapOutline& outline : outlines) {
        const size_t points = outline.points.size();
        if (points < 2) continue;
        mask.assign(static_cast<size_t>(width) * height, 0);
        for (size_t i = 0; i < (points == 2 ? 1 : points); ++i) {
            const glm::vec3& from = outline.points[i];
            const glm::vec3& to = outline.points[(i + 1) % points];
            if (!finite(from) || !finite(to)) continue;
            glm::dvec2 a = mapping.ToPicture(from);
            glm::dvec2 b = mapping.ToPicture(to);
            if (clipSegment(a, b, mapping.Min(), mapping.Max())) markLine(mask, width, map.At(a), map.At(b));
        }
        for (int y = map.y0; y <= map.y1; ++y) {
            for (int x = map.x0; x <= map.x1; ++x) {
                if (mask[static_cast<size_t>(y) * width + static_cast<size_t>(x)] != 0) over(pixel(x, y), outline.colour.data());
            }
        }
    }
}

} // namespace MinimapBuilder

MinimapTerrainStyle MinimapTerrainStyle::Default() {
    MinimapTerrainStyle style;
    style.bands = {{0, {62, 90, 58, 255}},
                   {4000, {104, 122, 66, 255}},
                   {10000, {140, 116, 80, 255}},
                   {18000, {150, 146, 140, 255}},
                   {26000, {232, 232, 236, 255}}};
    return style;
}

namespace {

MinimapColour bandColour(const std::vector<MinimapBand>& bands, int32_t heightMm) {
    size_t next = 0;
    while (next < bands.size() && bands[next].heightMm <= heightMm) ++next;
    if (next == 0) return bands.front().colour;
    if (next == bands.size()) return bands.back().colour;
    const MinimapBand& below = bands[next - 1];
    const int64_t span = int64_t{bands[next].heightMm} - below.heightMm;   // above zero: below <= height < the next
    const int64_t up = int64_t{heightMm} - below.heightMm;
    MinimapColour colour{};
    for (int i = 0; i < 4; ++i) colour[i] = static_cast<uint8_t>((below.colour[i] * (span - up) + bands[next].colour[i] * up + span / 2) / span);
    return colour;
}

} // namespace

namespace MinimapBuilder {

void ColourHeights(const std::vector<int32_t>& heightMm, const std::vector<uint8_t>& covered, uint32_t width, uint32_t height, const glm::vec2& spacing,
                   const MinimapTerrainStyle& style, MinimapImage& out) {
    out = {};
    const size_t count = static_cast<size_t>(width) * height;
    if (count == 0 || heightMm.size() != count || covered.size() != count || !finite(spacing) || !(spacing.x > 0.0f) || !(spacing.y > 0.0f)) return;
    out.width = width;
    out.height = height;
    out.rgba.resize(count * 4);
    // The height's change over one world unit at pixel i along one axis (its index there `at` of `length`, its neighbours `stride` apart).
    const auto slope = [&](size_t i, uint32_t at, uint32_t length, size_t stride, double step) {
        const bool before = at > 0 && covered[i - stride] != 0;
        const bool after = at + 1 < length && covered[i + stride] != 0;
        if (!before && !after) return 0.0;
        const int64_t low = heightMm[before ? i - stride : i];
        const int64_t high = heightMm[after ? i + stride : i];
        return static_cast<double>(high - low) / ((before && after ? 2.0 : 1.0) * step * 1000.0);
    };
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(y) * width + x;
            MinimapColour colour = style.none;
            if (covered[i] != 0 && !style.bands.empty()) {
                colour = bandColour(style.bands, heightMm[i]);
                // Lit from the top left: a rise to the right or downward faces the light.
                double lean = slope(i, x, width, 1, spacing.x) + slope(i, y, height, width, spacing.y);
                if (std::isnan(lean)) lean = 0.0;
                const int factor = 256 + static_cast<int>(std::clamp(std::floor(lean * style.reliefPercent * 256.0 / 100.0 + 0.5), -128.0, 128.0));
                for (int channel = 0; channel < 3; ++channel) colour[channel] = static_cast<uint8_t>(std::min(255, (colour[channel] * factor + 128) >> 8));
            }
            std::memcpy(&out.rgba[i * 4], colour.data(), 4);
        }
    }
}

} // namespace MinimapBuilder

namespace MinimapPicker {

std::optional<glm::vec3> ScreenToWorld(const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax, const glm::vec2& screen,
                                       bool clamp) {
    glm::dvec2 size(0.0);
    glm::dvec2 span(0.0);
    if (!mapping.Valid() || !shownPicture(shown, uvMin, uvMax, size, span) || std::isnan(screen.x) || std::isnan(screen.y)) return std::nullopt;
    glm::dvec2 at = glm::dvec2(screen);
    const glm::dvec2 low(shown.min);
    const glm::dvec2 high(shown.max);
    if (clamp) {
        at = {std::clamp(at.x, low.x, high.x), std::clamp(at.y, low.y, high.y)};
    } else if (!(at.x >= low.x && at.x <= high.x && at.y >= low.y && at.y <= high.y)) {
        return std::nullopt;
    }
    const glm::dvec2 uv = glm::dvec2(uvMin) + (at - low) / size * span;
    return mapping.ToWorld(uv * glm::dvec2(mapping.Width(), mapping.Height()), clamp);
}

std::optional<glm::vec2> WorldToScreen(const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax, const glm::vec3& world) {
    glm::dvec2 size(0.0);
    glm::dvec2 span(0.0);
    if (!mapping.Valid() || !shownPicture(shown, uvMin, uvMax, size, span) || !finite(world)) return std::nullopt;
    const glm::dvec2 uv = mapping.ToPicture(world) / glm::dvec2(mapping.Width(), mapping.Height());
    return glm::vec2(glm::dvec2(shown.min) + (uv - glm::dvec2(uvMin)) / span * size);
}

} // namespace MinimapPicker

} // namespace Supersonic
