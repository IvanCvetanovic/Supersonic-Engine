#include "core/VisionGrid.hpp"

#include <algorithm>

namespace Supersonic {

namespace {

// A 64-bit scramble (splitmix64), for digests that are a sum over the cells: order does not matter, and a change is taken out and the new one put in.
uint64_t scramble(uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

uint64_t layerTerm(size_t cell, int32_t value) {
    if (value == 0) return 0;
    return scramble((static_cast<uint64_t>(cell) << 32) | static_cast<uint32_t>(value));
}

uint64_t exploredTerm(size_t cell) { return scramble(static_cast<uint64_t>(cell) + 1u); }

uint32_t clampRadius(uint32_t radius) { return std::min(radius, VisionGrid::kMaxRadius); }

// ---- bytes, little end first, the same on every machine -----------------------------------------------------------------------------

void put(std::string& out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xffu));
}

bool take(const std::string& in, size_t& at, int bytes, uint64_t& out) {
    if (at > in.size() || in.size() - at < static_cast<size_t>(bytes)) return false;
    out = 0;
    for (int i = 0; i < bytes; ++i) out |= static_cast<uint64_t>(static_cast<unsigned char>(in[at + i])) << (8 * i);
    at += static_cast<size_t>(bytes);
    return true;
}

// Runs of equal values: how many, then the value.
template <class T>
void putRuns(std::string& out, const std::vector<T>& values, int bytes) {
    size_t i = 0;
    while (i < values.size()) {
        size_t end = i + 1;
        while (end < values.size() && values[end] == values[i] && end - i < 0xffffffffu) ++end;
        put(out, end - i, 4);
        put(out, static_cast<uint64_t>(values[i]), bytes);
        i = end;
    }
}

template <class T>
bool takeRuns(const std::string& in, size_t& at, std::vector<T>& values, int bytes) {
    size_t i = 0;
    while (i < values.size()) {
        uint64_t run = 0;
        uint64_t value = 0;
        if (!take(in, at, 4, run) || !take(in, at, bytes, value)) return false;
        if (run == 0 || run > values.size() - i) return false;
        std::fill_n(values.begin() + static_cast<std::ptrdiff_t>(i), run, static_cast<T>(value));
        i += run;
    }
    return true;
}

} // namespace

bool VisionGrid::Reset(uint32_t width, uint32_t height, uint32_t teams) {
    const uint64_t cells = static_cast<uint64_t>(width) * height;
    const bool fits = width > 0 && height > 0 && cells <= kMaxCells && teams > 0 && teams <= kMaxTeams;
    m_width = fits ? width : 0;
    m_height = fits ? height : 0;
    m_teams = fits ? teams : 0;
    const size_t count = fits ? static_cast<size_t>(cells) : 0;
    m_ground.assign(count, 0);
    m_solid.assign(count, 0);
    m_counts.assign(count * m_teams, 0);
    m_exploredWords = (count + 63) / 64;
    m_explored.assign(m_exploredWords * m_teams, 0);
    m_exploredDigest.assign(m_teams, 0);
    m_solidCells = 0;
    m_groundDigest = 0;
    m_solidDigest = 0;
    return fits;
}

void VisionGrid::SetGround(int32_t x, int32_t y, int32_t mm) {
    if (!Contains(x, y)) return;
    const size_t i = index(x, y);
    const int32_t value = std::clamp(mm, -kMaxHeightMm, kMaxHeightMm);
    m_groundDigest += layerTerm(i, value) - layerTerm(i, m_ground[i]);
    m_ground[i] = value;
}

void VisionGrid::SetSolid(int32_t x, int32_t y, int32_t mm) {
    if (!Contains(x, y)) return;
    const size_t i = index(x, y);
    const int32_t value = std::clamp(mm, 0, kMaxHeightMm);
    if ((m_solid[i] > 0) != (value > 0)) m_solidCells += value > 0 ? 1 : -1;
    m_solidDigest += layerTerm(i, value) - layerTerm(i, m_solid[i]);
    m_solid[i] = value;
}

int32_t VisionGrid::GroundAt(int32_t x, int32_t y) const { return Contains(x, y) ? m_ground[index(x, y)] : 0; }

int32_t VisionGrid::SolidAt(int32_t x, int32_t y) const { return Contains(x, y) ? m_solid[index(x, y)] : 0; }

bool VisionGrid::LineOfSight(int32_t fromX, int32_t fromY, int32_t toX, int32_t toY, int32_t eyeMm, const Rect& own) const {
    if (!Contains(fromX, fromY) || !Contains(toX, toY)) return false;
    if (fromX == toX && fromY == toY) return true;

    const int64_t dx = static_cast<int64_t>(toX) - fromX;
    const int64_t dy = static_cast<int64_t>(toY) - fromY;
    const int64_t across = dx < 0 ? -dx : dx;
    const int64_t down = dy < 0 ? -dy : dy;
    const int64_t n = std::max(across, down);
    if (n > kMaxSightCells) return false;

    const int64_t eyeAbove = std::clamp(eyeMm, 0, kMaxHeightMm);
    const int64_t eye = static_cast<int64_t>(m_ground[index(fromX, fromY)]) + eyeAbove;
    const size_t target = index(toX, toY);
    const int64_t top = static_cast<int64_t>(m_ground[target]) + (own.Contains(toX, toY) ? 0 : m_solid[target]);
    const int64_t rise = top + eyeAbove - eye;   // the aim is the target's top plus the same eye

    // THE GROUND, where the line crosses each column (or row) of the longer axis. At step k of n the line is at `minor * k / n` on the other axis, so the height there, times
    // n, is a whole number: compared with the line's height times n, nothing is divided. Both cells lie in the box between the two ends, so on the grid.
    const bool alongX = across >= down;
    const int64_t major = alongX ? dx : dy;
    const int64_t minor = alongX ? dy : dx;
    const int64_t step = major < 0 ? -1 : 1;
    for (int64_t k = 1; k < n; ++k) {
        int64_t whole = (minor * k) / n;
        int64_t rest = (minor * k) % n;
        if (rest < 0) {
            --whole;
            rest += n;
        }
        const int64_t a = (alongX ? fromX : fromY) + step * k;
        const int64_t b = (alongX ? fromY : fromX) + whole;
        const auto groundAt = [&](int64_t m) {
            return static_cast<int64_t>(m_ground[alongX ? index(static_cast<int32_t>(a), static_cast<int32_t>(m))
                                                        : index(static_cast<int32_t>(m), static_cast<int32_t>(a))]);
        };
        int64_t height = groundAt(b) * (n - rest);
        if (rest != 0) height += groundAt(b + 1) * rest;
        if (height > eye * n + rise * k) return false;
    }

    if (m_solidCells == 0) return true;

    // WHAT STANDS in every cell the segment touches: NavGrid::LineOfSight's walk, a corner touching all four.
    const int64_t length = dx * dx + dy * dy;
    const auto hides = [&](int64_t x, int64_t y) {
        if ((x == fromX && y == fromY) || (x == toX && y == toY)) return false;
        const size_t i = index(static_cast<int32_t>(x), static_cast<int32_t>(y));
        if (m_solid[i] <= 0 || own.Contains(static_cast<int32_t>(x), static_cast<int32_t>(y))) return false;
        const int64_t along = (x - fromX) * dx + (y - fromY) * dy;   // the line's parameter at the cell's middle, times the length squared
        return (static_cast<int64_t>(m_ground[i]) + m_solid[i] - eye) * length > rise * along;
    };
    const int64_t stepX = dx < 0 ? -1 : 1;
    const int64_t stepY = dy < 0 ? -1 : 1;
    int64_t x = fromX;
    int64_t y = fromY;
    int64_t ix = 0;
    int64_t iy = 0;
    while (ix < across || iy < down) {
        const int64_t viaX = (2 * ix + 1) * down;
        const int64_t viaY = (2 * iy + 1) * across;
        if (viaX == viaY) {
            if (hides(x + stepX, y) || hides(x, y + stepY)) return false;
            x += stepX;
            y += stepY;
            ++ix;
            ++iy;
        } else if (viaX < viaY) {
            x += stepX;
            ++ix;
        } else {
            y += stepY;
            ++iy;
        }
        if (hides(x, y)) return false;
    }
    return true;
}

int32_t VisionGrid::DiscHalfWidth(uint32_t radius, int32_t dy) {
    const int32_t r = static_cast<int32_t>(clampRadius(radius));
    const int32_t limit = r * r + r - dy * dy;
    int32_t width = 0;
    while ((width + 1) * (width + 1) <= limit) ++width;
    return width;
}

uint32_t VisionGrid::DiscSize(uint32_t radius) {
    const int32_t r = static_cast<int32_t>(clampRadius(radius));
    uint32_t cells = 0;
    for (int32_t dy = -r; dy <= r; ++dy) cells += static_cast<uint32_t>(2 * DiscHalfWidth(radius, dy) + 1);
    return cells;
}

void VisionGrid::Look(int32_t x, int32_t y, uint32_t radius, int32_t eyeMm, const Rect& own, std::vector<uint64_t>& bits) const {
    const int32_t r = static_cast<int32_t>(clampRadius(radius));
    bits.assign((DiscSize(radius) + 63) / 64, 0);
    if (!Contains(x, y)) return;
    size_t bit = 0;
    for (int32_t dy = -r; dy <= r; ++dy) {
        const int32_t half = DiscHalfWidth(radius, dy);
        for (int32_t dx = -half; dx <= half; ++dx, ++bit) {
            if (LineOfSight(x, y, x + dx, y + dy, eyeMm, own)) bits[bit / 64] |= uint64_t{1} << (bit % 64);
        }
    }
}

void VisionGrid::change(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits, int delta) {
    if (team >= m_teams) return;
    const int32_t r = static_cast<int32_t>(clampRadius(radius));
    size_t bit = 0;
    for (int32_t dy = -r; dy <= r; ++dy) {
        const int32_t half = DiscHalfWidth(radius, dy);
        for (int32_t dx = -half; dx <= half; ++dx, ++bit) {
            if (bit / 64 >= bits.size() || (bits[bit / 64] & (uint64_t{1} << (bit % 64))) == 0) continue;
            if (!Contains(x + dx, y + dy)) continue;
            uint16_t& count = m_counts[team * CellCount() + index(x + dx, y + dy)];
            count = static_cast<uint16_t>(count + delta);
            if (delta > 0) SetExplored(team, x + dx, y + dy);
        }
    }
}

void VisionGrid::Add(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits) {
    change(team, x, y, radius, bits, 1);
}

void VisionGrid::Remove(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits) {
    change(team, x, y, radius, bits, -1);
}

uint32_t VisionGrid::Count(uint32_t team, int32_t x, int32_t y) const {
    if (team >= m_teams || !Contains(x, y)) return 0;
    return m_counts[team * CellCount() + index(x, y)];
}

bool VisionGrid::Explored(uint32_t team, int32_t x, int32_t y) const {
    if (team >= m_teams || !Contains(x, y)) return false;
    const size_t i = index(x, y);
    return (m_explored[team * m_exploredWords + i / 64] & (uint64_t{1} << (i % 64))) != 0;
}

void VisionGrid::SetExplored(uint32_t team, int32_t x, int32_t y) {
    if (team >= m_teams || !Contains(x, y)) return;
    const size_t i = index(x, y);
    uint64_t& word = m_explored[team * m_exploredWords + i / 64];
    const uint64_t mask = uint64_t{1} << (i % 64);
    if ((word & mask) != 0) return;
    word |= mask;
    m_exploredDigest[team] += exploredTerm(i);
}

void VisionGrid::Write(std::string& out) const {
    put(out, m_width, 4);
    put(out, m_height, 4);
    put(out, m_teams, 4);
    putRuns(out, m_ground, 4);
    putRuns(out, m_solid, 4);
    putRuns(out, m_explored, 8);
}

bool VisionGrid::Read(const std::string& bytes, size_t& at) {
    size_t cursor = at;
    uint64_t width = 0;
    uint64_t height = 0;
    uint64_t teams = 0;
    if (!take(bytes, cursor, 4, width) || !take(bytes, cursor, 4, height) || !take(bytes, cursor, 4, teams)) return false;
    if (width != m_width || height != m_height || teams != m_teams) return false;
    std::vector<int32_t> ground(m_ground.size());
    std::vector<int32_t> solid(m_solid.size());
    std::vector<uint64_t> explored(m_explored.size());
    if (!takeRuns(bytes, cursor, ground, 4) || !takeRuns(bytes, cursor, solid, 4) || !takeRuns(bytes, cursor, explored, 8)) return false;

    m_ground.assign(m_ground.size(), 0);
    m_solid.assign(m_solid.size(), 0);
    m_solidCells = 0;
    m_groundDigest = 0;
    m_solidDigest = 0;
    for (uint32_t y = 0; y < m_height; ++y) {
        for (uint32_t x = 0; x < m_width; ++x) {
            const size_t i = index(static_cast<int32_t>(x), static_cast<int32_t>(y));
            SetGround(static_cast<int32_t>(x), static_cast<int32_t>(y), ground[i]);
            SetSolid(static_cast<int32_t>(x), static_cast<int32_t>(y), solid[i]);
        }
    }
    m_explored.assign(m_explored.size(), 0);
    m_exploredDigest.assign(m_teams, 0);
    for (uint32_t team = 0; team < m_teams; ++team) {
        for (uint32_t y = 0; y < m_height; ++y) {
            for (uint32_t x = 0; x < m_width; ++x) {
                const size_t i = index(static_cast<int32_t>(x), static_cast<int32_t>(y));
                if ((explored[team * m_exploredWords + i / 64] & (uint64_t{1} << (i % 64))) != 0) {
                    SetExplored(team, static_cast<int32_t>(x), static_cast<int32_t>(y));
                }
            }
        }
    }
    at = cursor;
    return true;
}

} // namespace Supersonic
