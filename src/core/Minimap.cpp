#include "core/Minimap.hpp"

#include <algorithm>
#include <cmath>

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
