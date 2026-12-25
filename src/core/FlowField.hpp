#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "core/NavCostMap.hpp"

namespace Supersonic {

// The search of a flow field: an integer Dijkstra outward from every goal at once, over a row-major array of costs, that can be
// run a fixed number of cells at a time (HS3).
//
// THE RULES are NavGrid's: eight neighbours, ten per straight step and fourteen per diagonal, a step priced by the cost of the cell
// it LEAVES, a diagonal refused when either of the two cells it passes between is a wall, a total past NavCostMap::kMaxDistance
// refused. The distances are the shortest ones, so they are a function of the costs and the goals alone and not of how the work was
// cut into pieces.
//
// THE QUEUE is a radix heap: 33 buckets by the highest bit in which a key differs from the last one taken, so it needs no window
// sized by the dearest step (the reason Dial's array was dropped) and no tree node per distance. Equal keys leave in the order they
// were pushed. The keys taken never decrease, which is what a radix heap requires and Dijkstra gives.
class FlowSearch {
public:
    // Starts a search of `goals` over `costs` (width * height values, row-major, zero a wall). `distances` is resized and set to
    // unreachable, and each goal that is inside and not on a wall to zero; those are appended to `accepted` in the order given,
    // once each. The costs are read by Step too, so they must not change until the search is done.
    void Begin(const NavCostMap::Cost* costs, uint32_t width, uint32_t height, const std::vector<NavCell>& goals,
               std::vector<uint32_t>& distances, std::vector<NavCell>* accepted = nullptr);

    // Settles at most `maxCells` cells (a settled cell has its final distance and has been expanded) and returns how many.
    // `costs` and `distances` are those Begin was given. A stale queue entry is skipped and not counted.
    uint32_t Step(const NavCostMap::Cost* costs, std::vector<uint32_t>& distances, uint32_t maxCells);

    bool Done() const { return m_settled == m_reached; }
    uint32_t Reached() const { return m_reached; }   // cells with a distance so far
    uint32_t Settled() const { return m_settled; }   // cells whose distance is final

    void Release();   // frees the queue

private:
    struct Entry {
        uint32_t key;
        uint32_t index;
    };
    void Push(uint32_t key, uint32_t index);
    Entry Pop();

    std::array<std::vector<Entry>, 33> m_buckets;
    uint32_t m_last{0};      // the key of the last entry taken
    size_t m_head{0};        // the next entry of bucket 0, which holds keys equal to m_last
    size_t m_queued{0};
    uint32_t m_width{0};
    uint32_t m_height{0};
    uint32_t m_reached{0};
    uint32_t m_settled{0};
};

// One field: the distances to a set of goals over one frozen cost map (HS3).
//
// Begin, then Step until Complete. A FIELD THAT IS NOT COMPLETE ANSWERS UNREACHABLE EVERYWHERE, so a half-built field is never
// visible to a unit, and what a unit does never depends on how far a budget got. FlowFieldCache (core/FlowFieldCache.hpp) keeps
// fields like this one and spends a budget on them.
class FlowField {
public:
    // Starts a field over `costs`, which must not change while the field lives (share a copy: fields built from one version of a
    // map can share one). Nothing is searched until Step. A null or unsized map gives a field with nothing reachable.
    void Begin(std::shared_ptr<const NavCostMap> costs, std::vector<NavCell> goals);

    // Settles at most `maxCells` cells and returns how many. Completes the field when the search is done.
    uint32_t Step(uint32_t maxCells);
    bool Complete() const { return m_complete; }

    uint32_t Width() const { return m_costs ? m_costs->Width() : 0; }
    uint32_t Height() const { return m_costs ? m_costs->Height() : 0; }

    // NavCostMap::kUnreachable outside, on a wall, where nothing reaches, and everywhere while incomplete.
    uint32_t DistanceAt(uint32_t x, uint32_t y) const;

    // The eight-way step toward the goals, as NavGrid::FlowAt: the strictly closer neighbour in a fixed order, over the costs the
    // field was built on; (0, 0) at a goal, where unreachable, and while incomplete.
    glm::ivec2 FlowAt(uint32_t x, uint32_t y) const;

    // WHICH WAY TO HEAD, as a unit vector in cell axes (x to the right, y to the next row; NavBounds::Direction puts it in the
    // world), so a unit glides instead of walking an eight-way staircase. (0, 0) exactly where FlowAt is.
    //
    // It is the direction of steepest descent of the distances, a 3 by 3 Sobel difference in integers in which a neighbour that
    // cannot be entered counts as the cell itself, with a component toward a straight neighbour that cannot be entered dropped
    // (slide along the wall, not into it). It stands only if every cell a unit could cross into by it FROM ANYWHERE IN THE CELL
    // (the side cells ahead and the diagonal one) is open, past no wall's corner, and strictly closer to a goal; else it is
    // FlowAt's step if that holds, else the step to the closest straight neighbour. So a unit that takes the direction of the
    // cell it is in, from any place in any reachable cell, in steps shorter than a cell, enters no wall and arrives. The one
    // cell that has to go diagonally past two cells no closer than itself (mud on both sides) is made up for by its side cells,
    // whose directions are held to lead below ITS distance, so a unit that clips one is sent on and not back. Only the
    // normalisation is floating point: two integers over the square root of the sum of their squares.
    //
    // It follows the field's own angle, not a straight line to the goal: with ten-and-fourteen steps a mostly-east goal on open
    // ground reads as (80, 32) normalised, 21.8 degrees, until the goal is due east or diagonal. Beside walls and mud it is more
    // often one of the eight ways, which is the price of the guarantee above.
    glm::vec2 FlowDirection(uint32_t x, uint32_t y) const;

    const std::shared_ptr<const NavCostMap>& Costs() const { return m_costs; }
    const std::vector<NavCell>& Goals() const { return m_goals; }   // as given to Begin
    uint32_t Reached() const { return m_search.Reached(); }
    uint32_t Settled() const { return m_search.Settled(); }

private:
    std::shared_ptr<const NavCostMap> m_costs;
    std::vector<NavCell> m_goals;
    std::vector<uint32_t> m_distances;
    FlowSearch m_search;
    bool m_complete{false};
};

// The eight-way step from (x, y) over `costs` and `distances` (row-major, width * height): what NavGrid::FlowAt and
// FlowField::FlowAt both answer.
glm::ivec2 FlowStepAt(const NavCostMap::Cost* costs, const uint32_t* distances, uint32_t width, uint32_t height, uint32_t x,
                      uint32_t y);

// FlowField::FlowDirection over arrays, as FlowStepAt is.
glm::vec2 FlowDirectionAt(const NavCostMap::Cost* costs, const uint32_t* distances, uint32_t width, uint32_t height, uint32_t x,
                          uint32_t y);

} // namespace Supersonic
