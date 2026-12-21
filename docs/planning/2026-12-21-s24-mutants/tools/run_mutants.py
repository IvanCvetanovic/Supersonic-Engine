#!/usr/bin/env python3
"""S24's mutation pass: one defect at a time, in a scratch worktree, against the three suites that hold navigation.

    python3 run_mutants.py --repo <checkout> --build <its Release build tree> --scratch <a scratch worktree at the same commit>
                           [--only M01,M05] [--patches <dir to write the .patch files>] [--list]

For each mutant it (1) applies one textual replacement to a source file of the SCRATCH worktree (the text must occur exactly once, so a
mutant cannot silently apply to the wrong place or to nothing), (2) writes the unified diff to <patches>/<id>.patch, (3) compiles ONLY
that translation unit with the flags the real build used (taken from `ninja -t commands`, the precompiled header and -Werror included, so a
mutant that merely trips a warning is not counted as caught), (4) links the already built test objects of test_nav, test_determinism and
test_replay against the mutated object ahead of libSupersonicCore.a, (5) runs each from the checkout's root and records what failed, and
(6) puts the scratch file back. A mutant that no suite fails is printed SURVIVED: a finding, to be answered with a test or with the reason
it cannot be seen (an EQUIVALENT mutant).

The checkout itself is never written. The scratch worktree is `git worktree add --detach <dir> <commit>`; remove it when done.
Nothing here is a gate: it is the tool that produced docs/planning/2026-12-21-s24-mutants/README.md's table.
"""
import argparse
import difflib
import os
import re
import shlex
import subprocess
import sys

NAV = "src/core/NavGrid.cpp"
SYS = "src/core/NavSystem.cpp"

# (id, file, old text, new text, what it breaks). `old` must occur exactly once in the file.
MUTANTS = [
    ("M01", NAV, "open[{ static_cast<uint64_t>(g) + h, h }].entries.push_back(Entry{ index, g });",
     "open[{ static_cast<uint64_t>(g) + h, 0xFFFFFFFFu - h }].entries.push_back(Entry{ index, g });",
     "A*: among equal f the cell FARTHER from the goal is expanded first (the open list's second key reversed)"),
    ("M02", NAV, "const Entry entry = bucket.entries[bucket.head++];\n        if (bucket.head == bucket.entries.size()) open.erase(top);",
     "const Entry entry = bucket.entries.back();\n        bucket.entries.pop_back();\n        if (bucket.entries.empty()) open.erase(top);",
     "A*: a bucket is last-in first-out instead of first-in first-out (the tie-break among equal (f, h))"),
    ("M03", NAV, "if (Blocked(ux, y) || Blocked(x, uy)) continue;", "if (Blocked(ux, y) && Blocked(x, uy)) continue;",
     "A*: a diagonal is refused only when BOTH orthogonal neighbours are walls (the corner rule weakened)"),
    ("M04", NAV, "const uint32_t stepCost = neighbour.step * leaving;", "const uint32_t stepCost = neighbour.step * CostAt(ux, uy) + 0 * leaving;",
     "A*: a step is charged the cost of the cell ENTERED, not the cell left (enter-cost against the field's leave-cost)"),
    ("M05", NAV, "if (entry.g > kMaxDistance - stepCost) continue;", "if (entry.g >= kMaxDistance - stepCost) continue;",
     "A*: the overflow guard refuses the one step that lands exactly on kMaxDistance"),
    ("M06", NAV, "if (entry.g != buffers.m_g[entry.index]) continue;", "if (false) continue;",
     "A*: a stale open-list entry is expanded as well as skipped"),
    ("M07", NAV, "return kDiagonalStep * shorter + kStraightStep * (longer - shorter);", "return 2 * (kDiagonalStep * shorter + kStraightStep * (longer - shorter));",
     "A*: the heuristic is twice the octile distance (inadmissible: a dearer path can be taken first)"),
    ("M08", NAV, "candidate >= buffers.m_g[neighbourIndex]", "candidate > buffers.m_g[neighbourIndex]",
     "A*: a cell found again at the SAME cost is re-pushed and re-parented (a push on a not strictly better g)"),
    ("M09", NAV, "sx * ((2 * i * across + steps) / (2 * steps))", "sx * ((2 * i * across + steps - 1) / (2 * steps))",
     "digital line: a half rounds DOWN along x instead of up (the price of a shallow line)"),
    ("M10", NAV, "            if (Blocked(static_cast<uint32_t>(x + sx), static_cast<uint32_t>(y))) return false;\n            if (Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y + sy))) return false;\n",
     "", "line of sight: a line through a lattice corner no longer looks at the two side cells (a corner is clipped)"),
    ("M11", NAV, "} else if (viaX < viaY) {", "} else if (viaX <= viaY) {",
     "line of sight: the tie goes to the x branch (the equal case is handled first, so this one should be EQUIVALENT)"),
    ("M12", NAV, "price <= along[j] - along[at]", "price < along[j] - along[at]",
     "smoothing: a shortcut that costs exactly what it replaces is refused"),
    ("M13", NAV, "for (size_t j = cells.size() - 1; j > at + 1; --j) {", "for (size_t j = at + 2; j < cells.size(); ++j) {",
     "smoothing: the NEAREST qualifying cell is taken, not the farthest"),
    ("M14", NAV, "if (LineOfSight(cells[at], cells[j], &price) && price <= along[j] - along[at]) {", "if (LineOfSight(cells[at], cells[j], &price)) {",
     "smoothing: sight is enough, the price is not asked (a path across a mud pond)"),
    ("M15", SYS, "const bool filterLayers = options.layerMask != CollisionLayer::kAll;", "const bool filterLayers = true;",
     "stamp: all ones is read as bits, so a collider on layer 0 is dropped by the default"),
    ("M16", SYS, "if (options.minHeight > -kInfinity && heightCentre + heightHalf <= options.minHeight) return;",
     "if (options.minHeight > -kInfinity && heightCentre + heightHalf < options.minHeight) return;",
     "stamp: the window is closed at the bottom, so a floor whose top is the window's floor blocks"),
    ("M17", SYS, "if (options.maxHeight < kInfinity && heightCentre - heightHalf >= options.maxHeight) return;",
     "if (options.maxHeight < kInfinity && !(heightCentre - heightHalf < options.maxHeight)) return;",
     "stamp: the window is written as a positive test, so a NaN bound excludes everything"),
    ("M18", SYS, "shape = options.hulls->Get(mesh->primitiveType, mesh->filePath);", "(void)mesh;",
     "stamp: a hull with no source of its own does not fall back to the entity's mesh"),
    ("M19", SYS, "std::max(capsule.height * 0.5f, capsule.radius)", "capsule.height * 0.5f",
     "stamp: a capsule shorter than its two caps is stamped narrower than a sphere"),
    ("M20", SYS, "        if (!onLayer(sphere.layer)) continue;\n", "",
     "stamp: a sphere ignores the layer mask"),
    ("M21", SYS, "const NavGrid* grid = NavSystem::Published(registry, name);", "const NavGrid* grid = NavSystem::Published(registry, \"Nav\");",
     "oracle seam: every contributor reads the grid published under \"Nav\", whatever its own name"),
    ("M22", SYS, "if (grid) out.U64(grid->Hash());", "if (grid) out.U64(static_cast<uint64_t>(grid->CellCount()));",
     "oracle seam: the contributor folds the grid's size and not its costs (a wall is invisible)"),
    ("M23", SYS, "const NavGrid::Cell start{ fromX, fromY };\n    const NavGrid::Cell goal{ toX, toY };", "const NavGrid::Cell start{ toX, toY };\n    const NavGrid::Cell goal{ fromX, fromY };",
     "FindRoute: the route is searched from the goal to the start"),
    ("M24", SYS, "route.waypoints = bounds.CellCenters(route.smoothed);", "route.waypoints = bounds.CellCenters(path.cells);",
     "FindRoute: the waypoints are the middles of the unsmoothed cells"),
    ("M25", SYS, "shapes.AddCircle(bounds.CellCenter(cells.back().x, cells.back().y)", "shapes.AddCircle(bounds.CellCenter(cells.front().x, cells.front().y)",
     "DrawPath: the ring is round the first cell, not the last"),
    ("M26", NAV, "if (buffers.m_stamp.size() != count) {", "if (buffers.m_stamp.empty()) {",
     "A*: a buffer made for a grid of another size is not rebuilt"),
    ("M27", NAV, "if (cells.size() <= 2) return cells;", "if (cells.size() < 2) return cells;",
     "smoothing: two cells go through the loop (should be EQUIVALENT: the loop keeps both)"),
    ("M28", NAV, "if (!Contains(start.x, start.y) || !Contains(goal.x, goal.y)) return result;", "if (!Contains(start.x, start.y)) return result;",
     "A*: a goal outside the grid is not refused by the first check (should be EQUIVALENT: Blocked() reads outside as a wall)"),
    # THE REVIEW PASS (21 December 2026): defects the first pass did not look at, each found by an independent reviewer as a mutant that every
    # suite passed. M29 to M31 are the stamp's offsets, M33 to M38 cost-dependent arithmetic and its widths, M39 what a compiler that fuses a
    # multiply-add does to CellCenter (the fma is written out, so it is a source mutant and not a compiler flag), M32 the finite guard of the window.
    ("M29", SYS, "WorldAabb(world.matrix, capsule.center,", "WorldAabb(world.matrix, glm::vec3(0.0f),",
     "stamp: a capsule's local centre offset is ignored"),
    ("M30", SYS, "const glm::vec3 localCenter = (shape->boundsMin() + shape->boundsMax()) * 0.5f;", "const glm::vec3 localCenter = glm::vec3(0.0f);",
     "stamp: a hull's mesh is taken to be centred on the entity's origin"),
    ("M31", SYS, "const glm::vec3 localHalf = (shape->boundsMax() - shape->boundsMin()) * 0.5f;", "const glm::vec3 localHalf = shape->boundsMax();",
     "stamp: a hull's half-size is its upper bound, not half its extent"),
    ("M32", SYS, "if (options.minHeight > -kInfinity && heightCentre + heightHalf <= options.minHeight) return;",
     "if (heightCentre + heightHalf <= options.minHeight) return;",
     "stamp: the window's bottom is compared even when it is minus infinity (a collider at minus infinity is dropped by the default)"),
    ("M32b", SYS, "if (options.maxHeight < kInfinity && heightCentre - heightHalf >= options.maxHeight) return;",
     "if (heightCentre - heightHalf >= options.maxHeight) return;",
     "stamp: the window's top is compared even when it is plus infinity (a collider at plus infinity is dropped by the default)"),
    ("M33", NAV, "const uint32_t stepCost = neighbour.step * leaving;",
     "const uint32_t stepCost = (neighbour.dx != 0 && neighbour.dy != 0) ? static_cast<uint16_t>(neighbour.step * leaving) : neighbour.step * leaving;",
     "A*: a diagonal step is priced in 16 bits (wraps for a cell dearer than 4,681)"),
    ("M34", NAV, "open[{ static_cast<uint64_t>(g) + h, h }].entries.push_back(Entry{ index, g });",
     "open[{ static_cast<uint32_t>(g + h), h }].entries.push_back(Entry{ index, g });",
     "A*: f is kept in 32 bits (an entry whose g + h passes 2^32 sorts as a small number)"),
    ("M35", NAV, "    uint64_t total = 0;\n    int64_t x = a.x;", "    uint32_t total = 0;\n    int64_t x = a.x;",
     "digital line: the price is summed in 32 bits (a line dearer than 2^32 wraps)"),
    ("M36", NAV, "std::vector<uint64_t> along(cells.size(), 0);", "std::vector<uint32_t> along(cells.size(), 0);",
     "smoothing: the running price is kept in 32 bits (a path dearer than 2^32 wraps)"),
    ("M37", NAV, "const uint32_t stepCost = neighbour.step * leaving;", "const uint32_t stepCost = static_cast<uint16_t>(neighbour.step * leaving);",
     "A*: every step is priced in 16 bits (wraps for a cell dearer than 6,553)"),
    ("M38", NAV, "const Cost leaving = CostAt(x, y);", "const Cost leaving = static_cast<uint8_t>(CostAt(x, y));",
     "A*: the cost of the cell left is read in 8 bits (a cell of 256 is a wall's price of nothing)"),
    ("M39", NAV, "    return origin + glm::vec3(across, 0.0f, along);\n",
     "    return glm::vec3(std::fma(static_cast<float>(x) + 0.5f, cellSize, origin.x), origin.y, std::fma(static_cast<float>(y) + 0.5f, cellSize, origin.z));\n",
     "CellCenter (ground plane): the multiply and the add are fused into one rounding, which is what a compiler that contracts does"),
]


# THE STATEMENT SWEEP: one statement of the new pure functions deleted at a time (`--sweep`). The id is S plus a number; `new` is empty
# unless the deletion would not compile (an unused variable under -Werror), where the statement is replaced by the nearest thing that does
# nothing. A deletion no suite fails is either a finding (a test is written) or has a reason it cannot be seen, written in README.md.
SWEEP = [
    # FindPath
    ("S01", NAV, "    if (!Contains(start.x, start.y) || !Contains(goal.x, goal.y)) return result;\n", "", "FindPath: the bounds check of the two ends"),
    ("S02", NAV, "    if (Blocked(start.x, start.y) || Blocked(goal.x, goal.y)) return result;\n", "", "FindPath: the wall check of the two ends"),
    ("S03", NAV, "        buffers.m_search = 0;\n    }\n    if (++buffers.m_search == 0) {", "    }\n    if (++buffers.m_search == 0) {", "FindPath: the search number is not reset when the scratch is rebuilt"),
    ("S04", NAV, "        buffers.m_parent.assign(count, 0);\n", "", "FindPath: the parent table is not rebuilt with the others"),
    ("S05", NAV, "        std::fill(buffers.m_stamp.begin(), buffers.m_stamp.end(), 0u);\n        buffers.m_search = 1;\n", "", "FindPath: the stamps are not cleared when the search number wraps"),
    ("S06", NAV, "    buffers.m_stamp[startIndex] = search;\n", "", "FindPath: the start is not stamped"),
    ("S07", NAV, "    buffers.m_g[startIndex] = 0;\n", "", "FindPath: the start's g is not written"),
    ("S08", NAV, "    buffers.m_parent[startIndex] = static_cast<uint32_t>(startIndex);\n", "", "FindPath: the start is not its own parent"),
    ("S09", NAV, "        if (bucket.head == bucket.entries.size()) open.erase(top);\n", "", "FindPath: a drained bucket is not erased"),
    ("S10", NAV, "        ++result.expanded;\n", "", "FindPath: expansions are not counted"),
    ("S11", NAV, "            result.found = true;\n", "", "FindPath: the goal's pop does not say found"),
    ("S12", NAV, "            result.cost = entry.g;\n", "", "FindPath: the goal's pop does not say the cost"),
    ("S13", NAV, "            std::reverse(result.cells.begin(), result.cells.end());\n", "", "FindPath: the cells are left goal first"),
    ("S14", NAV, "            if (nx < 0 || ny < 0) continue;\n\n            const auto ux = static_cast<uint32_t>(nx);\n            const auto uy = static_cast<uint32_t>(ny);\n            if (Blocked(ux, uy)) continue;   // outside the grid reads as blocked", "            const auto ux = static_cast<uint32_t>(nx);\n            const auto uy = static_cast<uint32_t>(ny);\n            if (Blocked(ux, uy)) continue;   // outside the grid reads as blocked", "FindPath: the negative-coordinate guard (Blocked reads outside as a wall)"),
    ("S15", NAV, "            if (Blocked(ux, uy)) continue;   // outside the grid reads as blocked\n", "", "FindPath: a wall is entered"),
    ("S16", NAV, "            if (neighbour.dx != 0 && neighbour.dy != 0) {\n                if (Blocked(ux, y) || Blocked(x, uy)) continue;\n            }\n", "", "FindPath: the corner rule"),
    ("S17", NAV, "            if (entry.g > kMaxDistance - stepCost) continue;\n", "", "FindPath: the overflow guard"),
    ("S18", NAV, "            buffers.m_stamp[neighbourIndex] = search;\n", "", "FindPath: a found cell is not stamped"),
    ("S19", NAV, "            buffers.m_g[neighbourIndex] = candidate;\n", "", "FindPath: a found cell's g is not written"),
    ("S20", NAV, "            buffers.m_parent[neighbourIndex] = entry.index;\n", "", "FindPath: a found cell's parent is not written"),
    ("S21", NAV, "            push(static_cast<uint32_t>(neighbourIndex), candidate, heuristic(ux, uy));\n", "", "FindPath: a found cell is not pushed"),
    ("S22", NAV, "        ++result.generated;\n", "", "FindPath: pushes are not counted"),
    # DigitalLinePrice
    ("S23", NAV, "        total += static_cast<uint64_t>(diagonal ? NavGrid::kDiagonalStep : NavGrid::kStraightStep) *\n                 grid.CostAt(static_cast<uint32_t>(x), static_cast<uint32_t>(y));\n", "        (void)diagonal; (void)grid;\n", "digital line: no step is priced"),
    ("S24", NAV, "        x = nextX;\n        y = nextY;\n    }\n    return total;", "        y = nextY;\n    }\n    return total;", "digital line: x is not advanced"),
    ("S25", NAV, "        x = nextX;\n        y = nextY;\n    }\n    return total;", "        x = nextX;\n    }\n    return total;", "digital line: y is not advanced"),
    # LineOfSight
    ("S26", NAV, "    if (price) *price = 0;\n", "", "line of sight: the price is not zeroed on a refusal"),
    ("S27", NAV, "    if (!Contains(a.x, a.y) || !Contains(b.x, b.y)) return false;\n", "", "line of sight: the bounds check of the two ends (Blocked reads outside as a wall)"),
    ("S28", NAV, "    if (Blocked(a.x, a.y) || Blocked(b.x, b.y)) return false;\n", "", "line of sight: the wall check of the two ends"),
    ("S29", NAV, "            x += sx;\n            y += sy;\n            ++ix;\n            ++iy;\n        } else if (viaX < viaY) {", "            ++ix;\n            ++iy;\n        } else if (viaX < viaY) {", "line of sight: a corner crossing does not move the walker"),
    ("S30", NAV, "        if (Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) return false;\n    }\n\n    if (price)", "    }\n\n    if (price)", "line of sight: the cell stepped into is not looked at"),
    ("S31", NAV, "    if (price) *price = DigitalLinePrice(*this, a, b);\n", "", "line of sight: the price is not given"),
    # Smooth
    ("S32", NAV, "    if (cells.size() <= 2) return cells;\n", "", "smoothing: the short-list early return"),
    ("S33", NAV, "    for (const Cell& cell : cells) {\n        if (!Contains(cell.x, cell.y) || Blocked(cell.x, cell.y)) return cells;\n    }\n", "", "smoothing: a list of unreadable cells is read"),
    ("S34", NAV, "        along[i + 1] = along[i] + DigitalLinePrice(*this, cells[i], cells[i + 1]);\n", "", "smoothing: the running price is never added up"),
    ("S35", NAV, "    kept.push_back(cells.front());\n", "", "smoothing: the first cell is not kept"),
    ("S36", NAV, "        kept.push_back(cells[next]);\n", "", "smoothing: the cell chosen is not kept"),
    ("S37", NAV, "        at = next;\n", "", "smoothing: the anchor does not move (does not terminate)"),
    # CellCenters
    ("S39", NAV, "    centers.reserve(cells.size());\n", "", "CellCenters: no reserve (performance only)"),
    # FindRoute and DrawPath
    ("S40", SYS, "    if (!bounds.CellAt(from, grid.Width(), grid.Height(), fromX, fromY)) return route;\n", "    (void)from;\n", "FindRoute: the start's cell check"),
    ("S41", SYS, "    if (!bounds.CellAt(to, grid.Width(), grid.Height(), toX, toY)) return route;\n", "    (void)to;\n", "FindRoute: the goal's cell check"),
    ("S42", SYS, "    route.expanded = path.expanded;\n    route.generated = path.generated;\n", "", "FindRoute: the search's counts are not copied"),
    ("S43", SYS, "    if (!path.found) return route;\n", "", "FindRoute: a failed search is returned as found"),
    ("S44", SYS, "    route.cost = path.cost;\n", "", "FindRoute: the cost is not copied"),
    ("S45", SYS, "    route.smoothed = grid.Smooth(path.cells);\n    route.waypoints = bounds.CellCenters(route.smoothed);\n    route.cells = std::move(path.cells);\n", "    route.cells = std::move(path.cells);\n", "FindRoute: no smoothing, no waypoints"),
    ("S46", SYS, "    if (cells.empty()) return;\n\n    for (size_t i = 1;", "    for (size_t i = 1;", "DrawPath: the empty-list early return"),
    ("S47", SYS, "    for (size_t i = 1; i < cells.size(); ++i) {\n        shapes.AddLine(bounds.CellCenter(cells[i - 1].x, cells[i - 1].y), bounds.CellCenter(cells[i].x, cells[i].y), colour);\n    }\n", "", "DrawPath: the lines between the cells"),
    ("S48", SYS, "    shapes.AddCircle(bounds.CellCenter(cells.back().x, cells.back().y), bounds.cellSize / 3.0f, colour, 12, normal);\n", "    (void)normal;\n", "DrawPath: the ring on the end"),
    # The oracle seam
    ("S49", SYS, "        if (directory) directory->grids.erase(name);\n", "", "Publish: a withdrawn name is not erased"),
    ("S50", SYS, "        return;\n    }\n    if (!directory) directory", "    }\n    if (!directory) directory", "Publish: a null grid is also stored (as a null entry)"),
    ("S51", SYS, "    if (!directory) directory = &registry.ctx().emplace<PublishedNavGrids>();\n", "", "Publish: the directory is not made"),
    ("S52", SYS, "    directory->grids[name] = grid;\n", "", "Publish: the grid is not stored"),
    ("S53", SYS, "    if (!directory) return nullptr;\n    const auto found", "    const auto found", "Published: a registry with no directory"),
    ("S54", SYS, "    return found == directory->grids.end() ? nullptr : found->second;", "    return found->second;", "Published: a name nothing holds"),
    # The stamp
    ("S55", SYS, "        if (box.isTrigger) continue;\n", "", "stamp: a box trigger is stamped"),
    ("S56", SYS, "        if (!onLayer(box.layer)) continue;\n", "", "stamp: a box ignores the layer mask"),
    ("S57", SYS, "        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n        glm::vec3 center, half;\n        WorldAabb(world.matrix, box.center", "        glm::vec3 center, half;\n        WorldAabb(world.matrix, box.center", "stamp: an inactive box is stamped"),
    ("S58", SYS, "        if (sphere.isTrigger) continue;\n", "", "stamp: a sphere trigger is stamped"),
    ("S70", SYS, "        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n\n        // A sphere stamped as the BOX AROUND IT", "\n        // A sphere stamped as the BOX AROUND IT", "stamp: an inactive sphere is stamped"),
    ("S59", SYS, "            if (capsule.isTrigger) continue;\n", "", "stamp: a capsule trigger is stamped"),
    ("S60", SYS, "            if (!onLayer(capsule.layer)) continue;\n", "", "stamp: a capsule ignores the layer mask"),
    ("S61", SYS, "            if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n            glm::vec3 center, half;\n            WorldAabb(world.matrix, capsule.center", "            glm::vec3 center, half;\n            WorldAabb(world.matrix, capsule.center", "stamp: an inactive capsule is stamped"),
    ("S62", SYS, "            if (hull.isTrigger) continue;\n", "", "stamp: a hull trigger is stamped"),
    ("S63", SYS, "            if (!onLayer(hull.layer)) continue;\n", "", "stamp: a hull ignores the layer mask"),
    ("S64", SYS, "            if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n\n            const ConvexDecomposition* shape", "\n            const ConvexDecomposition* shape", "stamp: an inactive hull is stamped"),
    ("S65", SYS, "            if (!shape || !shape->valid()) continue;\n", "", "stamp: a hull that cannot be built is stamped"),
    ("S66", SYS, "        if (options.minHeight > -kInfinity && heightCentre + heightHalf <= options.minHeight) return;\n", "", "stamp: no bottom of the window"),
    ("S67", SYS, "        if (options.maxHeight < kInfinity && heightCentre - heightHalf >= options.maxHeight) return;\n", "", "stamp: no top of the window"),
    ("S68", SYS, "        if (!CellRange(bounds, grid, center, half, minX, minY, maxX, maxY)) return;\n", "        CellRange(bounds, grid, center, half, minX, minY, maxX, maxY);\n", "stamp: a collider off the grid is stamped at cell (0, 0)"),
    ("S69", SYS, "                ++blocked;\n", "", "stamp: the count of cells blocked is not kept"),
]

SUITES = [("test_nav", 60), ("test_determinism", 60), ("test_replay", 120)]   # each runs in about a second; a mutant that does not end is caught by its limit


def run(cmd, cwd=None, timeout=None, shell=False):
    return subprocess.run(cmd, cwd=cwd, shell=shell, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout)


def compile_command(build, source_rel, scratch, out_obj):
    """The real build's command for one translation unit, retargeted at the scratch copy and an object of our own."""
    obj = "CMakeFiles/SupersonicCore.dir/%s.o" % source_rel
    text = run(["ninja", "-t", "commands", obj], cwd=build).stdout.strip().splitlines()[-1]
    words = shlex.split(text)
    kept = []
    skip = 0
    for i, word in enumerate(words):
        if skip:
            skip -= 1
            continue
        if word in ("-MD",):
            continue
        if word in ("-MT", "-MF", "-o"):
            skip = 1
            continue
        if word == "-c":
            skip = 1
            continue
        kept.append(word)
    return kept + ["-o", out_obj, "-c", os.path.join(scratch, source_rel)]


def link_command(build, test, mutated_objs, out):
    # The same link line the build uses, with the mutated objects ahead of the archive so they win the symbols.
    commands = run(["ninja", "-t", "commands", "tests/" + test], cwd=build).stdout.strip().splitlines()
    link = [line for line in commands if line.startswith(": && /usr/bin/c++") and "tests/" + test + " " in line][-1]
    words = shlex.split(link.replace(": && ", "", 1).replace(" && :", ""))
    out_words = []
    inserted = False
    i = 0
    while i < len(words):
        if words[i] == "-o":
            out_words += ["-o", out]
            i += 2
            continue
        if not inserted and words[i].endswith("libSupersonicCore.a"):
            out_words += mutated_objs
            inserted = True
        out_words.append(words[i])
        i += 1
    return out_words


def first_failure(output):
    lines = output.splitlines()
    for i, line in enumerate(lines):
        if line.strip().startswith("FAIL "):
            detail = lines[i + 1].strip() if i + 1 < len(lines) else ""
            return "%s | %s" % (line.strip().replace(os.getcwd() + "/", ""), detail)
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--build", required=True)
    ap.add_argument("--scratch", required=True)
    ap.add_argument("--only", default="")
    ap.add_argument("--patches", default="")
    ap.add_argument("--work", default="/tmp/s24-mutant-work")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--sweep", action="store_true", help="run the statement-deletion sweep (S01...) instead of the mutants")
    args = ap.parse_args()
    if args.list:
        for ident, f, old, new, what in (SWEEP if args.sweep else MUTANTS):
            print("%s  %s  %s" % (ident, f, what))
        return 0

    repo = os.path.abspath(args.repo)
    build = os.path.join(repo, args.build)
    os.makedirs(args.work, exist_ok=True)
    only = set(x for x in args.only.split(",") if x)
    results = []
    for ident, rel, old, new, what in (SWEEP if args.sweep else MUTANTS):
        if only and ident not in only:
            continue
        path = os.path.join(args.scratch, rel)
        original = open(path).read()
        if original.count(old) != 1:
            print("%s: the text to replace occurs %d times, not once" % (ident, original.count(old)))
            return 2
        mutated = original.replace(old, new)
        diff = "".join(difflib.unified_diff(original.splitlines(True), mutated.splitlines(True), "a/" + rel, "b/" + rel))
        if args.patches:
            os.makedirs(args.patches, exist_ok=True)
            open(os.path.join(args.patches, ident + ".patch"), "w").write(diff)
        open(path, "w").write(mutated)
        try:
            obj = os.path.join(args.work, ident + ".o")
            cc = run(compile_command(build, rel, args.scratch, obj), cwd=build)
            if cc.returncode != 0:
                print("%s: DID NOT COMPILE (%s)\n%s" % (ident, what, cc.stdout[-1500:]))
                results.append((ident, what, "did not compile", ""))
                continue
            verdicts = []
            caught_any = False
            first = ""
            for suite, limit in SUITES:
                exe = os.path.join(args.work, "%s_%s" % (ident, suite))
                ld = run(link_command(build, suite, [obj], exe), cwd=build)
                if ld.returncode != 0:
                    verdicts.append("%s: LINK FAILED %s" % (suite, ld.stdout[-300:]))
                    continue
                try:
                    r = run([exe], cwd=repo, timeout=limit)
                    code, text = r.returncode, r.stdout
                except subprocess.TimeoutExpired:
                    code, text = 124, "FAIL timeout"
                os.remove(exe)
                m = re.search(r"%s: (\d+) checks, (\d+) failures" % suite, text)
                if code != 0:
                    caught_any = True
                    count = m.group(2) if m else ("timeout" if code == 124 else "exit %d" % code)
                    verdicts.append("%s: caught (%s)" % (suite, count))
                    if not first:
                        first = first_failure(text) or ("exit %d" % code)
                else:
                    verdicts.append("%s: passes" % suite)
            status = "caught" if caught_any else "SURVIVED"
            print("%s %-8s %s\n      %s\n      first: %s" % (ident, status, what, "; ".join(verdicts), first))
            sys.stdout.flush()
            results.append((ident, what, status, "; ".join(verdicts) + (" | first: " + first if first else "")))
            os.remove(obj)
        finally:
            open(path, "w").write(original)
    survived = [r for r in results if r[2] != "caught"]
    print("\n%d mutants run, %d caught, %d not caught: %s" % (len(results), len(results) - len(survived), len(survived), ", ".join(r[0] for r in survived)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
