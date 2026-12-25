#include "core/VisionSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Log.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

namespace {

// Whole millimetres of a number of metres, clamped to what the grid holds; not a number is 0. The one place a height becomes a whole number.
int32_t millimetres(float metres) {
    const double mm = static_cast<double>(metres) * 1000.0;
    if (std::isnan(mm)) return 0;
    const double limit = VisionGrid::kMaxHeightMm;
    return static_cast<int32_t>(std::floor(std::clamp(mm, -limit, limit) + 0.5));
}

// A cell coordinate from a position along an axis, kept well inside what an int holds.
int32_t cellOf(double cells) {
    if (std::isnan(cells)) return -1'000'000;
    return static_cast<int32_t>(std::clamp(cells, -1'000'000.0, 10'000'000.0));
}

bool usable(const VisionConfig& config) {
    const NavBounds& bounds = config.bounds;
    if (!(bounds.cellSize > 0.0f) || !std::isfinite(bounds.cellSize)) return false;
    if (!std::isfinite(bounds.origin.x) || !std::isfinite(bounds.origin.y) || !std::isfinite(bounds.origin.z)) return false;
    if (config.width == 0 || config.height == 0 || static_cast<uint64_t>(config.width) * config.height > VisionGrid::kMaxCells) return false;
    if (config.teams == 0 || config.teams > VisionGrid::kMaxTeams) return false;
    return config.period > 0 && config.period <= VisionSystem::kMaxPeriod;
}

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

float floatOf(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

bool same(const VisionConfig& a, const VisionConfig& b) {
    return bitsOf(a.bounds.origin.x) == bitsOf(b.bounds.origin.x) && bitsOf(a.bounds.origin.y) == bitsOf(b.bounds.origin.y) &&
           bitsOf(a.bounds.origin.z) == bitsOf(b.bounds.origin.z) && bitsOf(a.bounds.cellSize) == bitsOf(b.bounds.cellSize) &&
           a.bounds.plane == b.bounds.plane && a.width == b.width && a.height == b.height && a.teams == b.teams && a.period == b.period;
}

bool sameRect(const VisionRect& a, const VisionRect& b) {
    if (a.Empty() || b.Empty()) return a.Empty() == b.Empty();
    return a.minX == b.minX && a.minY == b.minY && a.maxX == b.maxX && a.maxY == b.maxY;
}

bool overlaps(const VisionRect& a, const VisionRect& b) {
    return !a.Empty() && !b.Empty() && a.minX <= b.maxX && b.minX <= a.maxX && a.minY <= b.maxY && b.minY <= a.maxY;
}

// Where a root is is its own position, to the bit; a child's is composed from what its parents are now (as SpatialIndex).
glm::vec3 positionOf(const entt::registry& registry, entt::entity entity) {
    const auto* link = registry.try_get<HierarchyComponent>(entity);
    if (link == nullptr || link->parent == entt::null) return registry.get<TransformComponent>(entity).position;
    return glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]);
}

// The cells a footprint covers: on each axis those whose middle lies within the half extent of the position, or the one under it when none does; clipped to the grid.
VisionRect footprint(const VisionConfig& config, const glm::vec3& position, const glm::vec2& half) {
    const double cell = config.bounds.cellSize;
    const double across = static_cast<double>(position.x) - config.bounds.origin.x;
    const double along = config.bounds.plane == NavBounds::Plane::XY ? -(static_cast<double>(position.y) - config.bounds.origin.y)
                                                                    : static_cast<double>(position.z) - config.bounds.origin.z;
    if (!std::isfinite(across) || !std::isfinite(along)) return {};
    const auto axis = [cell](double middle, float extent, uint32_t cells, int32_t& low, int32_t& high) {
        const double reach = extent > 0.0f && std::isfinite(extent) ? extent : 0.0;
        low = cellOf(std::ceil((middle - reach) / cell - 0.5));
        high = cellOf(std::floor((middle + reach) / cell - 0.5));
        if (low > high) low = high = cellOf(std::floor(middle / cell));
        low = std::max(low, 0);
        high = std::min(high, static_cast<int32_t>(cells) - 1);
        return low <= high;
    };
    VisionRect rect;
    if (!axis(across, half.x, config.width, rect.minX, rect.maxX) || !axis(along, half.y, config.height, rect.minY, rect.maxY)) return {};
    return rect;
}

// What a watcher is now, from its components.
struct Now {
    uint64_t key{0};
    entt::entity entity{entt::null};
    uint32_t team{0};
    bool placed{false};
    int32_t x{0};
    int32_t y{0};
    int32_t radius{-1};
    int32_t eyeMm{0};
    VisionRect own{};
};

Now readWatcher(const entt::registry& registry, const VisionConfig& config, entt::entity entity, const VisionComponent& vision) {
    Now now;
    now.key = SpatialKey(registry, entity);
    now.entity = entity;
    now.team = vision.team;
    const glm::vec3 position = positionOf(registry, entity);
    uint32_t x = 0;
    uint32_t y = 0;
    now.placed = config.bounds.CellAt(position, config.width, config.height, x, y);
    now.x = now.placed ? static_cast<int32_t>(x) : 0;
    now.y = now.placed ? static_cast<int32_t>(y) : 0;
    if (vision.sightRange > 0.0f) {
        const double cells = std::floor(static_cast<double>(vision.sightRange) / config.bounds.cellSize + 0.5);
        now.radius = static_cast<int32_t>(std::min(cells, static_cast<double>(VisionGrid::kMaxRadius)));
    }
    now.eyeMm = std::max(millimetres(vision.eyeHeight), 0);
    if (const auto* blocker = registry.try_get<VisionBlockerComponent>(entity); blocker != nullptr && millimetres(blocker->height) > 0) {
        now.own = footprint(config, position, blocker->halfExtent);
    }
    return now;
}

uint64_t digestOf(const std::vector<uint64_t>& bits) {
    uint64_t digest = 1469598103934665603ull;
    for (uint64_t word : bits) {
        for (int i = 0; i < 8; ++i) digest = (digest ^ ((word >> (8 * i)) & 0xffu)) * 1099511628211ull;
    }
    return digest;
}

// A wall's part in the walls' digest (a sum, so a change takes the old one out and puts the new one in).
uint64_t wallTerm(size_t cell, int32_t mm) {
    if (mm == 0) return 0;
    uint64_t z = (static_cast<uint64_t>(cell) << 32) | static_cast<uint32_t>(mm);
    z = (z + 0x9e3779b97f4a7c15ull) * 0xbf58476d1ce4e5b9ull;
    return z ^ (z >> 29);
}

// ---- bytes, little end first ------------------------------------------------------------------------------------------------------

void put(std::string& out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xffu));
}

void putRect(std::string& out, const VisionRect& rect) {
    put(out, static_cast<uint32_t>(rect.minX), 4);
    put(out, static_cast<uint32_t>(rect.minY), 4);
    put(out, static_cast<uint32_t>(rect.maxX), 4);
    put(out, static_cast<uint32_t>(rect.maxY), 4);
}

struct Reader {
    const std::string& in;
    size_t at{0};
    bool ok{true};

    uint64_t take(int bytes) {
        if (!ok || in.size() - at < static_cast<size_t>(bytes)) {
            ok = false;
            return 0;
        }
        uint64_t value = 0;
        for (int i = 0; i < bytes; ++i) value |= static_cast<uint64_t>(static_cast<unsigned char>(in[at + i])) << (8 * i);
        at += static_cast<size_t>(bytes);
        return value;
    }
    int32_t i32() { return static_cast<int32_t>(static_cast<uint32_t>(take(4))); }
    VisionRect rect() {
        VisionRect r;
        r.minX = i32();
        r.minY = i32();
        r.maxX = i32();
        r.maxY = i32();
        return r;
    }
    // A count of records of at least `smallest` bytes each, refused when the bytes left cannot hold them.
    size_t count(size_t smallest) {
        const uint64_t n = take(4);
        if (ok && n > (in.size() - at) / smallest) ok = false;
        return ok ? static_cast<size_t>(n) : 0;
    }
};

constexpr uint32_t kMagic = 0x31534956u;   // "VIS1"

} // namespace

const std::vector<VisionState::Seen>& VisionState::VisibleTo(uint32_t team) const {
    static const std::vector<Seen> none;
    return team < m_visible.size() ? m_visible[team] : none;
}

void VisionState::FoldInto(StateHash::Mixer& out) const {
    out.Named("originX").F32(m_config.bounds.origin.x);
    out.Named("originY").F32(m_config.bounds.origin.y);
    out.Named("originZ").F32(m_config.bounds.origin.z);
    out.Named("cellSize").F32(m_config.bounds.cellSize);
    out.Named("plane").U64(m_config.bounds.plane == NavBounds::Plane::XY ? 1u : 0u);
    out.Named("width").U64(m_config.width);
    out.Named("height").U64(m_config.height);
    out.Named("teams").U64(m_config.teams);
    out.Named("period").U64(m_config.period);
    out.Named("updates").U64(m_updates);
    out.Named("ground").U64(m_grid.GroundDigest());
    out.Named("solid").U64(m_grid.SolidDigest());
    out.Named("walls").U64(m_wallsDigest);
    for (uint32_t team = 0; team < m_config.teams; ++team) out.Named("explored", team).U64(m_grid.ExploredDigest(team));

    const auto rect = [&](const char* minX, const char* minY, const char* maxX, const char* maxY, uint64_t i, const VisionRect& r) {
        const bool empty = r.Empty();
        out.Named(minX, i).I64(empty ? -1 : r.minX);
        out.Named(minY, i).I64(empty ? -1 : r.minY);
        out.Named(maxX, i).I64(empty ? -1 : r.maxX);
        out.Named(maxY, i).I64(empty ? -1 : r.maxY);
    };
    out.Named("watchers").U64(m_watchers.size());
    for (size_t i = 0; i < m_watchers.size(); ++i) {
        const Watcher& w = m_watchers[i];
        out.Named("key", i).U64(w.key);
        out.Named("team", i).U64(w.team);
        out.Named("placed", i).Bool(w.placed);
        out.Named("x", i).I64(w.x);
        out.Named("y", i).I64(w.y);
        out.Named("radius", i).I64(w.radius);
        out.Named("eye", i).I64(w.eyeMm);
        out.Named("stale", i).Bool(w.stale);
        out.Named("seen", i).U64(w.digest);
        rect("ownMinX", "ownMinY", "ownMaxX", "ownMaxY", i, w.own);
    }
    out.Named("blockers").U64(m_blockers.size());
    for (size_t i = 0; i < m_blockers.size(); ++i) {
        out.Named("blocker", i).U64(m_blockers[i].key);
        out.Named("blockerHeight", i).I64(m_blockers[i].heightMm);
        rect("blockerMinX", "blockerMinY", "blockerMaxX", "blockerMaxY", i, m_blockers[i].cells);
    }
    for (size_t team = 0; team < m_visible.size(); ++team) {
        out.Named("visible", team).U64(m_visible[team].size());
        for (size_t i = 0; i < m_visible[team].size(); ++i) out.Named("visibleKey", i).U64(m_visible[team][i].key);
    }
}

std::string VisionState::ToBytes() const {
    std::string out;
    put(out, kMagic, 4);
    put(out, bitsOf(m_config.bounds.origin.x), 4);
    put(out, bitsOf(m_config.bounds.origin.y), 4);
    put(out, bitsOf(m_config.bounds.origin.z), 4);
    put(out, bitsOf(m_config.bounds.cellSize), 4);
    put(out, m_config.bounds.plane == NavBounds::Plane::XY ? 1u : 0u, 1);
    put(out, m_config.width, 4);
    put(out, m_config.height, 4);
    put(out, m_config.teams, 4);
    put(out, m_config.period, 4);
    put(out, m_updates, 8);
    m_grid.Write(out);
    for (size_t i = 0; i < m_walls.size();) {
        size_t end = i + 1;
        while (end < m_walls.size() && m_walls[end] == m_walls[i]) ++end;
        put(out, end - i, 4);
        put(out, static_cast<uint32_t>(m_walls[i]), 4);
        i = end;
    }
    put(out, m_watchers.size(), 4);
    for (const Watcher& w : m_watchers) {
        put(out, w.key, 8);
        put(out, entt::to_integral(w.entity), 4);
        put(out, w.team, 4);
        put(out, w.placed ? 1u : 0u, 1);
        put(out, static_cast<uint32_t>(w.x), 4);
        put(out, static_cast<uint32_t>(w.y), 4);
        put(out, static_cast<uint32_t>(w.radius), 4);
        put(out, static_cast<uint32_t>(w.eyeMm), 4);
        putRect(out, w.own);
        put(out, w.stale ? 1u : 0u, 1);
        put(out, w.bits.size(), 4);
        for (uint64_t word : w.bits) put(out, word, 8);
    }
    put(out, m_blockers.size(), 4);
    for (const Blocker& b : m_blockers) {
        put(out, b.key, 8);
        putRect(out, b.cells);
        put(out, static_cast<uint32_t>(b.heightMm), 4);
    }
    for (const std::vector<Seen>& list : m_visible) {
        put(out, list.size(), 4);
        for (const Seen& seen : list) {
            put(out, seen.key, 8);
            put(out, entt::to_integral(seen.entity), 4);
        }
    }
    return out;
}

bool VisionState::FromBytes(const std::string& bytes) {
    Reader in{bytes};
    if (in.take(4) != kMagic) return false;
    VisionState read;
    read.m_config.bounds.origin.x = floatOf(static_cast<uint32_t>(in.take(4)));
    read.m_config.bounds.origin.y = floatOf(static_cast<uint32_t>(in.take(4)));
    read.m_config.bounds.origin.z = floatOf(static_cast<uint32_t>(in.take(4)));
    read.m_config.bounds.cellSize = floatOf(static_cast<uint32_t>(in.take(4)));
    const uint64_t plane = in.take(1);
    read.m_config.bounds.plane = plane == 1 ? NavBounds::Plane::XY : NavBounds::Plane::XZ;
    read.m_config.width = static_cast<uint32_t>(in.take(4));
    read.m_config.height = static_cast<uint32_t>(in.take(4));
    read.m_config.teams = static_cast<uint32_t>(in.take(4));
    read.m_config.period = static_cast<uint32_t>(in.take(4));
    read.m_updates = in.take(8);
    if (!in.ok || plane > 1 || !usable(read.m_config)) return false;
    const VisionConfig& config = read.m_config;
    if (!read.m_grid.Reset(config.width, config.height, config.teams)) return false;
    if (!read.m_grid.Read(bytes, in.at)) return false;

    read.m_walls.assign(read.m_grid.CellCount(), 0);
    for (size_t i = 0; i < read.m_walls.size();) {
        const uint64_t run = in.take(4);
        const int32_t mm = in.i32();
        if (!in.ok || run == 0 || run > read.m_walls.size() - i || mm < 0 || mm > VisionGrid::kMaxHeightMm) return false;
        for (uint64_t k = 0; k < run; ++k, ++i) {
            read.m_walls[i] = mm;
            read.m_wallsDigest += wallTerm(i, mm);
        }
    }

    const size_t watchers = in.count(46);
    for (size_t i = 0; i < watchers && in.ok; ++i) {
        Watcher w;
        w.key = in.take(8);
        w.entity = static_cast<entt::entity>(static_cast<uint32_t>(in.take(4)));
        w.team = static_cast<uint32_t>(in.take(4));
        w.placed = in.take(1) != 0;
        w.x = in.i32();
        w.y = in.i32();
        w.radius = in.i32();
        w.eyeMm = in.i32();
        w.own = in.rect();
        w.stale = in.take(1) != 0;
        const size_t words = in.count(8);
        for (size_t k = 0; k < words && in.ok; ++k) w.bits.push_back(in.take(8));
        if (!in.ok) return false;
        if (!read.m_watchers.empty() && w.key <= read.m_watchers.back().key) return false;
        if (w.radius < -1 || w.radius > static_cast<int32_t>(VisionGrid::kMaxRadius) || w.eyeMm < 0 || w.eyeMm > VisionGrid::kMaxHeightMm) return false;
        if (w.placed && !read.m_grid.Contains(w.x, w.y)) return false;
        const bool watching = w.placed && w.radius >= 0 && w.team < config.teams;
        if (!w.bits.empty()) {
            if (!watching || w.bits.size() != (VisionGrid::DiscSize(static_cast<uint32_t>(w.radius)) + 63) / 64) return false;
            read.m_grid.Add(w.team, w.x, w.y, static_cast<uint32_t>(w.radius), w.bits);
            w.digest = digestOf(w.bits);
        }
        read.m_watchers.push_back(std::move(w));
    }

    const size_t blockers = in.count(28);
    for (size_t i = 0; i < blockers && in.ok; ++i) {
        Blocker b;
        b.key = in.take(8);
        b.cells = in.rect();
        b.heightMm = in.i32();
        if (!in.ok || (!read.m_blockers.empty() && b.key <= read.m_blockers.back().key)) return false;
        if (b.cells.Empty() || !read.m_grid.Contains(b.cells.minX, b.cells.minY) || !read.m_grid.Contains(b.cells.maxX, b.cells.maxY)) return false;
        if (b.heightMm <= 0 || b.heightMm > VisionGrid::kMaxHeightMm) return false;
        read.m_blockers.push_back(b);
    }

    read.m_visible.assign(config.teams, {});
    for (std::vector<Seen>& list : read.m_visible) {
        const size_t seen = in.count(12);
        for (size_t i = 0; i < seen && in.ok; ++i) {
            Seen one;
            one.key = in.take(8);
            one.entity = static_cast<entt::entity>(static_cast<uint32_t>(in.take(4)));
            if (!list.empty() && one.key <= list.back().key) return false;
            list.push_back(one);
        }
    }
    if (!in.ok || in.at != bytes.size()) return false;
    *this = std::move(read);
    return true;
}

namespace {

// The solid layer of the cells of `rect` again: the game's walls, and the tallest blocker over each.
void rebuild(VisionGrid& grid, const std::vector<int32_t>& walls, const std::vector<VisionState::Blocker>& blockers, const VisionRect& rect) {
    if (rect.Empty()) return;
    for (int32_t y = rect.minY; y <= rect.maxY; ++y)
        for (int32_t x = rect.minX; x <= rect.maxX; ++x) grid.SetSolid(x, y, walls[static_cast<size_t>(y) * grid.Width() + static_cast<size_t>(x)]);
    for (const VisionState::Blocker& blocker : blockers) {
        if (!overlaps(blocker.cells, rect)) continue;
        for (int32_t y = std::max(rect.minY, blocker.cells.minY); y <= std::min(rect.maxY, blocker.cells.maxY); ++y)
            for (int32_t x = std::max(rect.minX, blocker.cells.minX); x <= std::min(rect.maxX, blocker.cells.maxX); ++x)
                grid.SetSolid(x, y, std::max(grid.SolidAt(x, y), blocker.heightMm));
    }
}

// Every watcher whose disc reaches into `rect` looks again on its turn.
void markStale(std::vector<VisionState::Watcher>& watchers, const VisionRect& rect) {
    for (VisionState::Watcher& w : watchers) {
        if (!w.placed || w.radius < 0) continue;
        if (overlaps(VisionRect{w.x - w.radius, w.y - w.radius, w.x + w.radius, w.y + w.radius}, rect)) w.stale = true;
    }
}

std::vector<VisionState::Blocker> readBlockers(const entt::registry& registry, const VisionConfig& config) {
    std::vector<VisionState::Blocker> blockers;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, transform, blocker] : registry.view<const TransformComponent, const VisionBlockerComponent>().each()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const int32_t height = millimetres(blocker.height);
        if (height <= 0) continue;
        const VisionRect cells = footprint(config, positionOf(registry, entity), blocker.halfExtent);
        if (cells.Empty()) continue;
        blockers.push_back({SpatialKey(registry, entity), cells, height});
    }
    std::sort(blockers.begin(), blockers.end(), [](const VisionState::Blocker& a, const VisionState::Blocker& b) { return a.key < b.key; });
    return blockers;
}

} // namespace

bool VisionSystem::Configure(entt::registry& registry, const VisionConfig& config) {
    if (!usable(config)) return false;
    if (const VisionState* state = Find(registry); state != nullptr && same(state->m_config, config)) return true;
    VisionState state;
    state.m_config = config;
    if (!state.m_grid.Reset(config.width, config.height, config.teams)) return false;
    state.m_walls.assign(state.m_grid.CellCount(), 0);
    state.m_visible.assign(config.teams, {});
    registry.ctx().insert_or_assign<VisionState>(std::move(state));
    return true;
}

void VisionSystem::Remove(entt::registry& registry) { registry.ctx().erase<VisionState>(); }

const VisionState* VisionSystem::Find(const entt::registry& registry) { return registry.ctx().find<const VisionState>(); }

bool VisionSystem::SetWall(entt::registry& registry, uint32_t x, uint32_t y, float height) {
    VisionState* state = registry.ctx().find<VisionState>();
    if (state == nullptr || x >= state->m_config.width || y >= state->m_config.height) return false;
    const size_t cell = static_cast<size_t>(y) * state->m_config.width + x;
    const int32_t mm = std::max(millimetres(height), 0);
    state->m_wallsDigest += wallTerm(cell, mm) - wallTerm(cell, state->m_walls[cell]);
    state->m_walls[cell] = mm;
    const VisionRect rect{static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(x), static_cast<int32_t>(y)};
    rebuild(state->m_grid, state->m_walls, state->m_blockers, rect);
    markStale(state->m_watchers, rect);
    return true;
}

uint32_t VisionSystem::StampTerrain(entt::registry& registry, uint32_t layerMask) {
    VisionState* state = registry.ctx().find<VisionState>();
    if (state == nullptr) return 0;
    const VisionConfig& config = state->m_config;
    if (config.bounds.plane != NavBounds::Plane::XZ) return 0;
    const double cell = config.bounds.cellSize;
    std::vector<int32_t> ground(state->m_grid.CellCount(), 0);
    std::vector<bool> covered(state->m_grid.CellCount(), false);
    const bool anyInactive = Activation::Any(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    for (auto [entity, transform, terrain] : registry.view<const TransformComponent, const HeightfieldColliderComponent>().each()) {
        if (terrain.isTrigger || (layerMask != 0xFFFFFFFFu && (terrain.layer & layerMask) == 0u)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        // The solver collides such an entity as the box, capsule or sphere it also has.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent>(entity)) continue;
        const Heightfield* field = cache.Read(terrain);
        if (field == nullptr) continue;
        // The terrain's place, as the solver and NavSystem::StampHeightfield read it: translation, the columns' directions, the largest column length for all three axes.
        const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
        const glm::vec3 origin(world[3]);
        glm::vec3 axes[3];
        float largest = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column(world[axis]);
            const float length = glm::length(column);
            axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
            largest = std::max(largest, length);
        }
        const float scale = largest > 1e-6f ? largest : 1.0f;
        const bool upright = axes[1].y >= 1.0f - 1e-6f && std::fabs(axes[0].y) <= 1e-3f && std::fabs(axes[2].y) <= 1e-3f &&
                             std::fabs(glm::dot(axes[0], axes[2])) <= 1e-3f && glm::dot(glm::cross(axes[0], axes[1]), axes[2]) > 0.0f;
        if (!upright) {
            SUPERSONIC_LOG_WARN("VisionSystem") << "a terrain that is tilted, mirrored or sheared is not stamped: only an upright one is.";
            continue;
        }
        size_t i = 0;
        for (uint32_t y = 0; y < config.height; ++y) {
            for (uint32_t x = 0; x < config.width; ++x, ++i) {
                const glm::vec3 delta(static_cast<float>(config.bounds.origin.x + (x + 0.5) * cell) - origin.x, 0.0f,
                                      static_cast<float>(config.bounds.origin.z + (y + 0.5) * cell) - origin.z);
                const float localX = glm::dot(delta, axes[0]) / scale;
                const float localZ = glm::dot(delta, axes[2]) / scale;
                float height = 0.0f;
                if (!field->HeightAt(localX, localZ, height)) continue;
                const int32_t mm = millimetres(origin.y + scale * (axes[0].y * localX + axes[1].y * height + axes[2].y * localZ));
                ground[i] = covered[i] ? std::max(ground[i], mm) : mm;
                covered[i] = true;
            }
        }
    }
    const uint64_t before = state->m_grid.GroundDigest();
    uint32_t under = 0;
    size_t i = 0;
    for (uint32_t y = 0; y < config.height; ++y) {
        for (uint32_t x = 0; x < config.width; ++x, ++i) {
            state->m_grid.SetGround(static_cast<int32_t>(x), static_cast<int32_t>(y), ground[i]);
            under += covered[i] ? 1 : 0;
        }
    }
    if (state->m_grid.GroundDigest() != before) {
        markStale(state->m_watchers, VisionRect{0, 0, static_cast<int32_t>(config.width) - 1, static_cast<int32_t>(config.height) - 1});
    }
    return under;
}

void VisionSystem::Update(entt::registry& registry) {
    VisionState* found = registry.ctx().find<VisionState>();
    if (found == nullptr) return;
    VisionState& state = *found;
    const VisionConfig& config = state.m_config;
    state.m_events.clear();

    // THE BLOCKERS. Only the cells of those that came, went or changed are worked out again.
    std::vector<VisionState::Blocker> blockers = readBlockers(registry, config);
    std::vector<VisionRect> changed;
    {
        size_t i = 0;
        size_t j = 0;
        const std::vector<VisionState::Blocker>& old = state.m_blockers;
        while (i < old.size() || j < blockers.size()) {
            if (j == blockers.size() || (i < old.size() && old[i].key < blockers[j].key)) {
                changed.push_back(old[i++].cells);
            } else if (i == old.size() || blockers[j].key < old[i].key) {
                changed.push_back(blockers[j++].cells);
            } else {
                if (!sameRect(old[i].cells, blockers[j].cells) || old[i].heightMm != blockers[j].heightMm) {
                    changed.push_back(old[i].cells);
                    changed.push_back(blockers[j].cells);
                }
                ++i;
                ++j;
            }
        }
    }
    state.m_blockers = std::move(blockers);
    for (const VisionRect& rect : changed) {
        rebuild(state.m_grid, state.m_walls, state.m_blockers, rect);
        markStale(state.m_watchers, rect);
    }

    // THE WATCHERS, as they are now.
    std::vector<Now> now;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, transform, vision] : registry.view<const TransformComponent, const VisionComponent>().each()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        now.push_back(readWatcher(registry, config, entity, vision));
    }
    std::sort(now.begin(), now.end(), [](const Now& a, const Now& b) { return a.key < b.key; });
    uint32_t watching = 0;
    for (Now& n : now) {
        if (n.radius >= 0 && n.placed && n.team < config.teams && ++watching > kMaxWatchers) n.radius = -1;
    }

    const auto look = [&](const Now& n) {
        VisionState::Watcher w;
        w.key = n.key;
        w.entity = n.entity;
        w.team = n.team;
        w.placed = n.placed;
        w.x = n.x;
        w.y = n.y;
        w.radius = n.radius;
        w.eyeMm = n.eyeMm;
        w.own = n.own;
        if (n.placed && n.radius >= 0 && n.team < config.teams) {
            state.m_grid.Look(n.x, n.y, static_cast<uint32_t>(n.radius), n.eyeMm, n.own, w.bits);
            state.m_grid.Add(n.team, n.x, n.y, static_cast<uint32_t>(n.radius), w.bits);
            w.digest = digestOf(w.bits);
        }
        return w;
    };
    const auto takeBack = [&](const VisionState::Watcher& w) {
        if (!w.bits.empty()) state.m_grid.Remove(w.team, w.x, w.y, static_cast<uint32_t>(w.radius), w.bits);
    };

    std::vector<VisionState::Watcher> next;
    next.reserve(now.size());
    {
        size_t i = 0;
        size_t j = 0;
        std::vector<VisionState::Watcher>& old = state.m_watchers;
        while (i < old.size() || j < now.size()) {
            if (j == now.size() || (i < old.size() && old[i].key < now[j].key)) {
                takeBack(old[i++]);   // gone, switched off, or without its component
            } else if (i == old.size() || now[j].key < old[i].key) {
                next.push_back(look(now[j++]));
            } else {
                VisionState::Watcher& w = old[i++];
                const Now& n = now[j++];
                const bool other = w.entity != n.entity || w.team != n.team || w.radius != n.radius || w.eyeMm != n.eyeMm;
                const bool moved = w.stale || w.placed != n.placed || w.x != n.x || w.y != n.y || !sameRect(w.own, n.own);
                if (other || (moved && (n.key + state.m_updates) % config.period == 0)) {
                    takeBack(w);
                    next.push_back(look(n));
                } else {
                    next.push_back(std::move(w));
                }
            }
        }
    }
    state.m_watchers = std::move(next);

    // WHAT EACH TEAM SEES of the others, from where they stand now, and what has changed since the last update.
    for (uint32_t team = 0; team < config.teams; ++team) {
        std::vector<VisionState::Seen> seen;
        for (const Now& n : now) {
            if (n.team == team) continue;
            const VisionRect cells = !n.own.Empty() ? n.own : (n.placed ? VisionRect{n.x, n.y, n.x, n.y} : VisionRect{});
            bool visible = false;
            for (int32_t y = cells.minY; y <= cells.maxY && !visible; ++y)
                for (int32_t x = cells.minX; x <= cells.maxX && !visible; ++x) visible = state.m_grid.Visible(team, x, y);
            if (visible) seen.push_back({n.key, n.entity});
        }
        const std::vector<VisionState::Seen>& old = state.m_visible[team];
        const auto lost = [&](const VisionState::Seen& one) {
            state.m_events.push_back({team, one.key, registry.valid(one.entity) ? one.entity : entt::null, false});
        };
        size_t i = 0;
        size_t j = 0;
        while (i < old.size() || j < seen.size()) {
            if (j == seen.size() || (i < old.size() && old[i].key < seen[j].key)) {
                lost(old[i++]);
            } else if (i == old.size() || seen[j].key < old[i].key) {
                state.m_events.push_back({team, seen[j].key, seen[j].entity, true});
                ++j;
            } else {
                if (old[i].entity != seen[j].entity) {   // the key was given to another entity
                    lost(old[i]);
                    state.m_events.push_back({team, seen[j].key, seen[j].entity, true});
                }
                ++i;
                ++j;
            }
        }
        state.m_visible[team] = std::move(seen);
    }
    ++state.m_updates;
}

bool VisionSystem::IsVisible(const entt::registry& registry, uint32_t team, uint32_t x, uint32_t y) {
    const VisionState* state = Find(registry);
    return state != nullptr && x < state->m_config.width && y < state->m_config.height &&
           state->m_grid.Visible(team, static_cast<int32_t>(x), static_cast<int32_t>(y));
}

bool VisionSystem::IsVisibleAt(const entt::registry& registry, uint32_t team, const glm::vec3& world) {
    const VisionState* state = Find(registry);
    uint32_t x = 0;
    uint32_t y = 0;
    return state != nullptr && state->m_config.bounds.CellAt(world, state->m_config.width, state->m_config.height, x, y) && IsVisible(registry, team, x, y);
}

bool VisionSystem::IsExplored(const entt::registry& registry, uint32_t team, uint32_t x, uint32_t y) {
    const VisionState* state = Find(registry);
    return state != nullptr && x < state->m_config.width && y < state->m_config.height &&
           state->m_grid.Explored(team, static_cast<int32_t>(x), static_cast<int32_t>(y));
}

bool VisionSystem::IsExploredAt(const entt::registry& registry, uint32_t team, const glm::vec3& world) {
    const VisionState* state = Find(registry);
    uint32_t x = 0;
    uint32_t y = 0;
    return state != nullptr && state->m_config.bounds.CellAt(world, state->m_config.width, state->m_config.height, x, y) && IsExplored(registry, team, x, y);
}

bool VisionSystem::Sees(const entt::registry& registry, uint32_t team, entt::entity target) {
    const VisionState* state = Find(registry);
    if (state == nullptr || team >= state->m_config.teams || !registry.valid(target)) return false;
    const auto* vision = registry.try_get<VisionComponent>(target);
    if (vision == nullptr) return false;
    if (vision->team == team) return true;
    const std::vector<VisionState::Seen>& seen = state->VisibleTo(team);
    const uint64_t key = SpatialKey(registry, target);
    const auto found = std::lower_bound(seen.begin(), seen.end(), key, [](const VisionState::Seen& one, uint64_t k) { return one.key < k; });
    return found != seen.end() && found->key == key && found->entity == target;
}

bool VisionSystem::CanSee(const entt::registry& registry, entt::entity observer, entt::entity target) {
    const VisionState* state = Find(registry);
    if (state == nullptr || !registry.valid(observer) || !registry.valid(target)) return false;
    const auto* eyes = registry.try_get<VisionComponent>(observer);
    if (eyes == nullptr || !registry.all_of<TransformComponent>(observer) || !registry.all_of<TransformComponent>(target)) return false;
    if (Activation::Any(registry) && (!Activation::IsActive(registry, observer) || !Activation::IsActive(registry, target))) return false;
    const VisionConfig& config = state->m_config;
    const Now from = readWatcher(registry, config, observer, *eyes);
    if (!from.placed || from.radius < 0) return false;

    VisionRect cells;
    const glm::vec3 position = positionOf(registry, target);
    if (const auto* blocker = registry.try_get<VisionBlockerComponent>(target); blocker != nullptr && millimetres(blocker->height) > 0) {
        cells = footprint(config, position, blocker->halfExtent);
    } else {
        uint32_t x = 0;
        uint32_t y = 0;
        if (config.bounds.CellAt(position, config.width, config.height, x, y)) {
            cells = {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(x), static_cast<int32_t>(y)};
        }
    }
    const int64_t reach = static_cast<int64_t>(from.radius) * from.radius + from.radius;
    for (int32_t y = cells.minY; y <= cells.maxY; ++y) {
        for (int32_t x = cells.minX; x <= cells.maxX; ++x) {
            const int64_t dx = x - from.x;
            const int64_t dy = y - from.y;
            if (dx * dx + dy * dy <= reach && state->m_grid.LineOfSight(from.x, from.y, x, y, from.eyeMm, from.own)) return true;
        }
    }
    return false;
}

const std::vector<VisionEvent>& VisionSystem::Events(const entt::registry& registry) {
    static const std::vector<VisionEvent> none;
    const VisionState* state = Find(registry);
    return state != nullptr ? state->m_events : none;
}

} // namespace Supersonic
