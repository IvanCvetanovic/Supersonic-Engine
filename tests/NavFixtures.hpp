#pragma once

// What test_nav and test_determinism share about navigation grids (S24): grids made from a seed by an
// integer generator of this file's own, grids drawn as pictures, and a checker that walks a path
// cell by cell with the rules written out a third time (the grid's own Build and FindPath are the other
// two), so a path is never believed because the code that made it says so.
//
// THE GENERATOR IS OWN, never std::uniform_*: those distributions are implementation-defined, so a
// seed would give another grid under another standard library and a pinned value read from one would be a
// finding on the next. SplitMix64 is a handful of 64-bit integer operations, the same on every compiler.
// Its first output for seed 0 is the published 0xE220A8397B1DCDAF (test_nav pins it).

#include "core/Components.hpp"
#include "core/NavGrid.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace navfix {

using Supersonic::NavGrid;
using Cell = NavGrid::Cell;

struct SplitMix64 {
    uint64_t state;
    explicit SplitMix64(uint64_t seed) : state(seed) {}

    uint64_t next() {
        state += 0x9E3779B97F4A7C15ull;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    // In [0, n), from the high half of the output. n is small here; a modulo of 32 bits has a bias
    // no test of this repository can see, and it is the same on every machine, which is the point.
    uint32_t below(uint32_t n) { return static_cast<uint32_t>((next() >> 32) % n); }
};

// A grid of `width` by `height` where each cell, in row-major order, is a wall with probability
// `wallPercent`, else mud of a cost in [2, mudMax] with probability `mudPercent`, else ordinary ground.
inline NavGrid RandomGrid(uint32_t width, uint32_t height, uint64_t seed, uint32_t wallPercent,
                          uint32_t mudPercent, uint32_t mudMax) {
    NavGrid grid;
    grid.Resize(width, height);
    SplitMix64 rng(seed);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t roll = rng.below(100);
            if (roll < wallPercent) {
                grid.SetCost(x, y, NavGrid::kBlocked);
            } else if (roll < wallPercent + mudPercent) {
                grid.SetCost(x, y, static_cast<NavGrid::Cost>(2 + rng.below(mudMax - 1)));
            }
        }
    }
    return grid;
}

// The same, with mud spread over the WHOLE range a cost can take: each mud cell draws a number of bits from 1 to 16 and then a cost of
// that many bits at most, so costs of every magnitude between 2 and 65,535 turn up in a small grid (RandomGrid's mud is a few units, which
// leaves every bug that needs a cost in the hundreds or the tens of thousands unvisited: a step priced in 16 bits wraps at 6,554).
inline NavGrid RandomGridWide(uint32_t width, uint32_t height, uint64_t seed, uint32_t wallPercent, uint32_t mudPercent) {
    NavGrid grid;
    grid.Resize(width, height);
    SplitMix64 rng(seed);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t roll = rng.below(100);
            if (roll < wallPercent) {
                grid.SetCost(x, y, NavGrid::kBlocked);
            } else if (roll < wallPercent + mudPercent) {
                const uint32_t bits = 1 + rng.below(16);
                const uint32_t span = (1u << bits) - 1u < 65534u ? (1u << bits) - 1u : 65534u;   // 1 to 65,534
                grid.SetCost(x, y, static_cast<NavGrid::Cost>(2 + rng.below(span)));              // 2 to 65,535
            }
        }
    }
    return grid;
}

// '#' is a wall, '.' ordinary ground, a digit 2 to 9 mud of that cost. Row 0 first.
inline NavGrid FromPicture(const std::vector<std::string>& rows) {
    NavGrid grid;
    grid.Resize(static_cast<uint32_t>(rows.front().size()), static_cast<uint32_t>(rows.size()));
    for (uint32_t y = 0; y < rows.size(); ++y) {
        for (uint32_t x = 0; x < rows[y].size(); ++x) {
            const char c = rows[y][x];
            if (c == '#') grid.SetCost(x, y, NavGrid::kBlocked);
            else if (c >= '2' && c <= '9') grid.SetCost(x, y, static_cast<NavGrid::Cost>(c - '0'));
        }
    }
    return grid;
}

inline std::vector<Cell> AllCells(const NavGrid& grid) {
    std::vector<Cell> cells;
    for (uint32_t y = 0; y < grid.Height(); ++y) {
        for (uint32_t x = 0; x < grid.Width(); ++x) cells.push_back(Cell{x, y});
    }
    return cells;
}

// The grid with a path drawn on it: S the first cell, G the last, * between them, # a wall, a digit
// for mud and . for ground. What a pinned path is read from.
inline std::string PathPicture(const NavGrid& grid, const std::vector<Cell>& path) {
    std::string out = "\n";
    for (uint32_t y = 0; y < grid.Height(); ++y) {
        for (uint32_t x = 0; x < grid.Width(); ++x) {
            char c = '.';
            if (grid.Blocked(x, y)) c = '#';
            else if (grid.CostAt(x, y) > 1) c = static_cast<char>('0' + (grid.CostAt(x, y) < 10 ? grid.CostAt(x, y) : 9));
            for (size_t i = 0; i < path.size(); ++i) {
                if (path[i].x != x || path[i].y != y) continue;
                c = i == 0 ? 'S' : (i + 1 == path.size() ? 'G' : '*');
                break;
            }
            out += c;
        }
        out += '\n';
    }
    return out;
}

// A path walked by the rules, independently of the grid's code: every cell inside the grid and open,
// every step to a neighbour (one cell, not zero), a diagonal only when both orthogonal cells are open,
// and the cost the sum of `step * Cost(the cell the step leaves)`.
struct Walked {
    bool ok{false};
    uint64_t cost{0};
    std::string why;
};

inline Walked Walk(const NavGrid& grid, const std::vector<Cell>& cells) {
    Walked walked;
    if (cells.empty()) {
        walked.why = "no cells";
        return walked;
    }
    for (size_t i = 0; i < cells.size(); ++i) {
        const Cell& cell = cells[i];
        if (!grid.Contains(cell.x, cell.y) || grid.Blocked(cell.x, cell.y)) {
            walked.why = "cell " + std::to_string(i) + " is a wall or outside";
            return walked;
        }
        if (i == 0) continue;

        const Cell& from = cells[i - 1];
        const int64_t dx = static_cast<int64_t>(cell.x) - static_cast<int64_t>(from.x);
        const int64_t dy = static_cast<int64_t>(cell.y) - static_cast<int64_t>(from.y);
        if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0)) {
            walked.why = "step " + std::to_string(i) + " is not to a neighbour";
            return walked;
        }
        const bool diagonal = dx != 0 && dy != 0;
        if (diagonal && (grid.Blocked(cell.x, from.y) || grid.Blocked(from.x, cell.y))) {
            walked.why = "step " + std::to_string(i) + " cuts a corner";
            return walked;
        }
        walked.cost += static_cast<uint64_t>(diagonal ? NavGrid::kDiagonalStep : NavGrid::kStraightStep) *
                       grid.CostAt(from.x, from.y);
    }
    walked.ok = true;
    return walked;
}

// FNV-1a over explicit bytes, least significant first, so that a pinned value is a function of the
// numbers folded in and of nothing about the machine's byte order or the compiler's struct layout.
struct Fnv {
    uint64_t hash{14695981039346656037ull};

    void byte(uint8_t b) {
        hash ^= b;
        hash *= 1099511628211ull;
    }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(v >> (8 * i)));
    }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) byte(static_cast<uint8_t>(v >> (8 * i)));
    }
};

// ---- colliders to stamp (test_nav's stamp options, and the scene whose cells must never move) -----------------------

inline entt::entity AddBox(entt::registry& registry, const glm::vec3& position, const glm::vec3& size,
                           uint32_t layer = Supersonic::CollisionLayer::kDefault,
                           const glm::vec3& rotation = glm::vec3(0.0f), const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<Supersonic::TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    auto& box = registry.emplace<Supersonic::BoxColliderComponent>(entity);
    box.size = size;
    box.layer = layer;
    return entity;
}

inline entt::entity AddSphere(entt::registry& registry, const glm::vec3& position, float radius,
                              uint32_t layer = Supersonic::CollisionLayer::kDefault, float scale = 1.0f) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<Supersonic::TransformComponent>(entity);
    transform.position = position;
    transform.scale = glm::vec3(scale);
    auto& sphere = registry.emplace<Supersonic::SphereColliderComponent>(entity);
    sphere.radius = radius;
    sphere.layer = layer;
    return entity;
}

inline entt::entity AddCapsule(entt::registry& registry, const glm::vec3& position, float radius, float height,
                               uint32_t layer = Supersonic::CollisionLayer::kDefault,
                               const glm::vec3& rotation = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<Supersonic::TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    auto& capsule = registry.emplace<Supersonic::CapsuleColliderComponent>(entity);
    capsule.radius = radius;
    capsule.height = height;
    capsule.layer = layer;
    return entity;
}

// A hull collider whose source is the engine's own Cube primitive (no file), at a scale.
inline entt::entity AddCubeHull(entt::registry& registry, const glm::vec3& position, const glm::vec3& scale,
                                uint32_t layer = Supersonic::CollisionLayer::kDefault) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<Supersonic::TransformComponent>(entity);
    transform.position = position;
    transform.scale = scale;
    auto& hull = registry.emplace<Supersonic::ConvexHullColliderComponent>(entity);
    hull.sourcePrimitive = "Cube";
    hull.layer = layer;
    return entity;
}

// The scene the DEFAULT stamp is held to: the same twelve-by-twelve grid, the same colliders, in a world a
// level might have - boxes (one turned 45 degrees, one scaled), two spheres (one scaled), a trigger that is walked
// into, and a capsule and a hull that the default does not stamp. test_nav pins the hash of what the default call
// leaves and the same number was read from the code as it stood before the stamp options existed
// (docs/planning/2026-12-21-s24-mutants/README.md says how), so the options are held to changing nothing by default.
inline void BuildStampScene(entt::registry& registry) {
    AddBox(registry, glm::vec3(3.0f, 0.5f, 3.0f), glm::vec3(2.0f, 1.0f, 2.0f));
    AddBox(registry, glm::vec3(8.0f, 0.5f, 3.0f), glm::vec3(2.0f, 1.0f, 2.0f), Supersonic::CollisionLayer::kDefault,
           glm::vec3(0.0f, 0.785398163f, 0.0f));
    AddSphere(registry, glm::vec3(3.0f, 0.5f, 8.0f), 1.2f);
    AddSphere(registry, glm::vec3(8.0f, 0.5f, 8.0f), 0.8f, Supersonic::CollisionLayer::kDefault, 1.5f);
    const entt::entity trigger = AddBox(registry, glm::vec3(6.0f, 0.5f, 6.0f), glm::vec3(3.0f, 1.0f, 3.0f));
    registry.get<Supersonic::BoxColliderComponent>(trigger).isTrigger = true;
    AddBox(registry, glm::vec3(6.0f, 0.5f, 10.5f), glm::vec3(1.0f), Supersonic::CollisionLayer::kDefault,
           glm::vec3(0.0f), glm::vec3(3.2f, 1.0f, 1.0f));
    AddCapsule(registry, glm::vec3(10.5f, 1.0f, 1.5f), 0.5f, 2.0f);
    AddCubeHull(registry, glm::vec3(1.5f, 0.5f, 6.5f), glm::vec3(1.0f));
    Supersonic::TransformSystem::UpdateWorldTransforms(registry);
}

} // namespace navfix
