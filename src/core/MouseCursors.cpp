#include "core/MouseCursors.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

#include "core/Log.hpp"

namespace Supersonic {

const char* CursorImage::Problem() const {
    if (width == 0 || height == 0) return "it has no size";
    if (width > kMaxSide || height > kMaxSide) return "a side is longer than 128 pixels";
    if (rgba.size() != size_t{width} * height * 4) return "its bytes are not width x height x 4";
    if (hotX >= width || hotY >= height) return "its hotspot is outside it";
    return nullptr;
}

bool MouseCursors::Define(const std::string& name, const CursorImage& image) {
    if (name.empty() || name.front() == '*') {
        SUPERSONIC_LOG_ERROR("Cursor") << "A cursor cannot be named \"" << name << "\": a name is not empty and does not begin with '*'." << std::endl;
        return false;
    }
    if (const char* problem = image.Problem()) {
        SUPERSONIC_LOG_ERROR("Cursor") << "The image for cursor \"" << name << "\" cannot be one: " << problem << "." << std::endl;
        return false;
    }
    auto found = m_named.find(name);
    if (found == m_named.end()) {
        if (m_named.size() >= kMaxNamed) {
            SUPERSONIC_LOG_ERROR("Cursor") << "Cursor \"" << name << "\" is not defined: there are " << kMaxNamed << " already." << std::endl;
            return false;
        }
        found = m_named.emplace(name, Entry{}).first;
    } else if (found->second.image == image) {
        return true;   // the image that is there: nothing changes, so a game may define every frame
    }
    found->second.image = image;
    found->second.serial = m_nextSerial++;
    return true;
}

bool MouseCursors::Forget(const std::string& name) {
    if (m_named.erase(name) == 0) return false;
    if (m_current == name) m_current.clear();
    return true;
}

bool MouseCursors::Use(const std::string& name) {
    if (name.empty()) {
        m_current.clear();
        return true;
    }
    if (name == kImageName ? m_image.serial == 0 : m_named.count(name) == 0) {
        SUPERSONIC_LOG_ERROR("Cursor") << "There is no cursor \"" << name << "\"; the one shown stays." << std::endl;
        return false;
    }
    m_current = name;
    return true;
}

bool MouseCursors::SetImage(const CursorImage& image) {
    if (const char* problem = image.Problem()) {
        SUPERSONIC_LOG_ERROR("Cursor") << "The cursor image cannot be one: " << problem << "." << std::endl;
        return false;
    }
    if (m_image.serial == 0 || m_image.image != image) {
        m_image.image = image;
        m_image.serial = m_nextSerial++;
    }
    m_current = kImageName;
    return true;
}

const MouseCursors::Entry* MouseCursors::current() const {
    if (m_current.empty()) return nullptr;
    if (m_current == kImageName) return &m_image;
    const auto found = m_named.find(m_current);
    return found == m_named.end() ? nullptr : &found->second;
}

const CursorImage* MouseCursors::CurrentImage() const {
    const Entry* entry = current();
    return entry ? &entry->image : nullptr;
}

uint64_t MouseCursors::CurrentSerial() const {
    const Entry* entry = current();
    return entry ? entry->serial : 0;
}

namespace {

// A factor the screen asks for, never below 1 (a cursor is not shrunk), and 1 when it is not a number.
float atLeastOne(float factor) { return std::isfinite(factor) && factor > 1.0f ? factor : 1.0f; }

} // namespace

float HardwareCursorScale(float contentScale, float framebufferScale) {
    if (!(framebufferScale > 0.0f) || !std::isfinite(framebufferScale)) return atLeastOne(contentScale);
    return atLeastOne(contentScale / framebufferScale);
}

float SoftwareCursorScale(float contentScale) { return atLeastOne(contentScale); }

float CursorScaleFor(const CursorImage& image, float wanted) {
    const float asked = atLeastOne(wanted);
    float factor = std::round(asked * 4.0f) / 4.0f;
    const uint32_t longest = std::max(image.width, image.height);
    if (longest > 0) {
        const float cap = std::floor(static_cast<float>(CursorImage::kMaxShownSide) * 4.0f / static_cast<float>(longest)) / 4.0f;
        factor = std::min(factor, std::max(cap, 1.0f));
    }
    return std::max(factor, 1.0f);
}

CursorImage ScaleCursor(const CursorImage& image, float factor) {
    if (image.Problem() != nullptr || !(factor > 1.0f)) return image;

    CursorImage out;
    out.width = static_cast<uint32_t>(std::max(1L, std::lround(static_cast<double>(image.width) * factor)));
    out.height = static_cast<uint32_t>(std::max(1L, std::lround(static_cast<double>(image.height) * factor)));
    out.hotX = std::min(static_cast<uint32_t>(std::lround(static_cast<double>(image.hotX) * factor)), out.width - 1);
    out.hotY = std::min(static_cast<uint32_t>(std::lround(static_cast<double>(image.hotY) * factor)), out.height - 1);
    out.rgba.resize(size_t{out.width} * out.height * 4);

    const bool whole = factor == std::floor(factor);
    const double stepX = static_cast<double>(image.width) / out.width;
    const double stepY = static_cast<double>(image.height) / out.height;
    const auto source = [&](uint32_t x, uint32_t y) { return image.rgba.data() + (size_t{y} * image.width + x) * 4; };

    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            uint8_t* to = out.rgba.data() + (size_t{y} * out.width + x) * 4;
            if (whole) {
                const uint32_t n = static_cast<uint32_t>(factor);
                const uint8_t* from = source(x / n, y / n);
                std::copy(from, from + 4, to);
                continue;
            }
            // Where this pixel's middle is on the source, between the middles of its pixels.
            const double u = std::clamp((x + 0.5) * stepX - 0.5, 0.0, static_cast<double>(image.width - 1));
            const double v = std::clamp((y + 0.5) * stepY - 0.5, 0.0, static_cast<double>(image.height - 1));
            const uint32_t x0 = static_cast<uint32_t>(u);
            const uint32_t y0 = static_cast<uint32_t>(v);
            const uint32_t x1 = std::min(x0 + 1, image.width - 1);
            const uint32_t y1 = std::min(y0 + 1, image.height - 1);
            const double fx = u - x0;
            const double fy = v - y0;
            const uint8_t* corners[4] = {source(x0, y0), source(x1, y0), source(x0, y1), source(x1, y1)};
            const double weights[4] = {(1.0 - fx) * (1.0 - fy), fx * (1.0 - fy), (1.0 - fx) * fy, fx * fy};

            double alpha = 0.0;
            double colour[3] = {0.0, 0.0, 0.0};
            for (int i = 0; i < 4; ++i) {
                const double covered = weights[i] * corners[i][3];   // premultiplied: a transparent pixel has no colour to give
                alpha += covered;
                for (int c = 0; c < 3; ++c) colour[c] += covered * corners[i][c];
            }
            for (int c = 0; c < 3; ++c) to[c] = static_cast<uint8_t>(alpha > 0.0 ? std::lround(colour[c] / alpha) : 0);
            to[3] = static_cast<uint8_t>(std::lround(alpha));
        }
    }
    return out;
}

CursorImage PrepareCursorForSystem(CursorImage image) {
    for (size_t i = 3; i < image.rgba.size(); i += 4) {
        if (image.rgba[i] != 0) return image;
    }
    if (image.rgba.size() >= 4) image.rgba[3] = 1;
    return image;
}

// ---- The command cursors ----

namespace {

constexpr uint32_t kArtSide = 32;
constexpr int kArtMiddle = 16;

// Whether the pixel dx, dy from the middle is part of a command's drawing.
bool covered(CommandCursor kind, int dx, int dy) {
    const int ax = std::abs(dx);
    const int ay = std::abs(dy);
    const double distance = std::sqrt(static_cast<double>(dx * dx + dy * dy));
    switch (kind) {
    case CommandCursor::Move: {
        const bool shaft = (ax <= 1 && ay <= 10) || (ay <= 1 && ax <= 10);
        // A head at each end: a row wider each step back from its tip, 13 out.
        const bool head = (ay >= 8 && ay <= 13 && ax <= 13 - ay) || (ax >= 8 && ax <= 13 && ay <= 13 - ax);
        return shaft || head;
    }
    case CommandCursor::Attack: {
        const bool ring = distance >= 8.5 && distance <= 10.5;
        const bool ticks = (ax <= 1 && ay >= 11 && ay <= 13) || (ay <= 1 && ax >= 11 && ax <= 13);
        return ring || ticks || distance <= 2.0;
    }
    case CommandCursor::Build: {
        const bool frame = std::max(ax, ay) >= 9 && std::max(ax, ay) <= 10;
        const bool plus = (ax <= 1 && ay <= 5) || (ay <= 1 && ax <= 5);
        return frame || plus;
    }
    case CommandCursor::Blocked: {
        const bool ring = distance >= 9.0 && distance <= 12.0;
        const bool slash = distance < 10.0 && std::abs(dx - dy) <= 1;   // from the top left to the bottom right
        return ring || slash;
    }
    }
    return false;
}

std::array<uint8_t, 3> colourOf(CommandCursor kind) {
    switch (kind) {
    case CommandCursor::Move: return {60, 220, 90};
    case CommandCursor::Attack: return {240, 70, 50};
    case CommandCursor::Build: return {250, 200, 40};
    case CommandCursor::Blocked: break;
    }
    return {220, 40, 40};
}

} // namespace

const char* CommandCursorName(CommandCursor kind) {
    switch (kind) {
    case CommandCursor::Move: return "move";
    case CommandCursor::Attack: return "attack";
    case CommandCursor::Build: return "build";
    case CommandCursor::Blocked: break;
    }
    return "blocked";
}

CursorImage CommandCursorImage(CommandCursor kind) {
    CursorImage image;
    image.width = kArtSide;
    image.height = kArtSide;
    image.hotX = kArtMiddle;
    image.hotY = kArtMiddle;
    image.rgba.assign(size_t{kArtSide} * kArtSide * 4, 0);

    const auto inside = [kind](int x, int y) {
        return x >= 0 && y >= 0 && x < static_cast<int>(kArtSide) && y < static_cast<int>(kArtSide) && covered(kind, x - kArtMiddle, y - kArtMiddle);
    };
    const std::array<uint8_t, 3> colour = colourOf(kind);
    for (int y = 0; y < static_cast<int>(kArtSide); ++y) {
        for (int x = 0; x < static_cast<int>(kArtSide); ++x) {
            uint8_t* pixel = image.rgba.data() + (static_cast<size_t>(y) * kArtSide + static_cast<size_t>(x)) * 4;
            if (inside(x, y)) {
                std::copy(colour.begin(), colour.end(), pixel);
                pixel[3] = 255;
                continue;
            }
            // The dark edge: a clear pixel beside the drawing, so that it shows on a light ground.
            bool beside = false;
            for (int oy = -1; oy <= 1; ++oy) {
                for (int ox = -1; ox <= 1; ++ox) beside = beside || inside(x + ox, y + oy);
            }
            if (beside) pixel[3] = 255;
        }
    }
    return image;
}

void DefineCommandCursors(MouseCursors& cursors) {
    for (const CommandCursor kind : {CommandCursor::Move, CommandCursor::Attack, CommandCursor::Build, CommandCursor::Blocked}) {
        if (!cursors.Has(CommandCursorName(kind))) cursors.Define(CommandCursorName(kind), CommandCursorImage(kind));
    }
}

} // namespace Supersonic
