#!/usr/bin/env python3
"""An independent reference of the S24 navigation rules, in Python, for cross-checking the C++.

Same integer rules as src/core/NavGrid.cpp: eight neighbours in kNeighbours order, a diagonal refused when
either orthogonal neighbour is blocked, a step costs step * Cost(cell it LEAVES), a total past kMaxDistance
is refused. The open list orders by (f, h, push sequence): the same pop order as the C++ ordered-bucket map.
"""
import heapq
import sys

MASK = (1 << 64) - 1
BLOCKED = 0
UNREACHABLE = 0xFFFFFFFF
MAXDIST = UNREACHABLE - 1
NEIGHBOURS = [(0, -1, 10), (-1, 0, 10), (1, 0, 10), (0, 1, 10),
              (-1, -1, 14), (1, -1, 14), (-1, 1, 14), (1, 1, 14)]


class SplitMix64:
    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def below(self, n):
        return (self.next() >> 32) % n


class Grid:
    def __init__(self, w, h, fill=1):
        self.w, self.h = w, h
        self.c = [fill] * (w * h)

    def cost(self, x, y):
        if x < 0 or y < 0 or x >= self.w or y >= self.h:
            return BLOCKED
        return self.c[y * self.w + x]

    def blocked(self, x, y):
        return self.cost(x, y) == BLOCKED

    def set(self, x, y, v):
        self.c[y * self.w + x] = v


def random_grid(w, h, seed, wall_pct, mud_pct, mud_max):
    rng = SplitMix64(seed)
    g = Grid(w, h)
    for y in range(h):
        for x in range(w):
            r = rng.below(100)
            if r < wall_pct:
                g.set(x, y, BLOCKED)
            elif r < wall_pct + mud_pct:
                g.set(x, y, 2 + rng.below(mud_max - 1))
    return g


def from_picture(rows):
    """'#' wall, '.' ground, a digit 2-9 mud of that cost."""
    g = Grid(len(rows[0]), len(rows))
    for y, row in enumerate(rows):
        for x, ch in enumerate(row):
            g.set(x, y, 0 if ch == '#' else (1 if ch == '.' else int(ch)))
    return g


def edge_ok(g, x, y, dx, dy):
    if g.blocked(x + dx, y + dy):
        return False
    if dx != 0 and dy != 0:
        if g.blocked(x + dx, y) or g.blocked(x, y + dy):
            return False
    return True


def dijkstra(g, goal):
    """Distances after Build({goal}): from the goal outward, charging step * Cost(the farther cell)."""
    dist = [UNREACHABLE] * (g.w * g.h)
    if g.blocked(*goal):
        return dist
    dist[goal[1] * g.w + goal[0]] = 0
    heap = [(0, goal[1] * g.w + goal[0])]
    while heap:
        d, i = heapq.heappop(heap)
        if dist[i] != d:
            continue
        x, y = i % g.w, i // g.w
        for dx, dy, step in NEIGHBOURS:
            nx, ny = x + dx, y + dy
            if g.blocked(nx, ny):
                continue
            if dx != 0 and dy != 0 and (g.blocked(x + dx, y) or g.blocked(x, y + dy)):
                continue
            step_cost = step * g.cost(nx, ny)
            if d > MAXDIST - step_cost:
                continue
            cand = d + step_cost
            ni = ny * g.w + nx
            if cand >= dist[ni]:
                continue
            dist[ni] = cand
            heapq.heappush(heap, (cand, ni))
    return dist


def octile(ax, ay, bx, by):
    dx, dy = abs(ax - bx), abs(ay - by)
    return 14 * min(dx, dy) + 10 * (max(dx, dy) - min(dx, dy))


def astar(g, start, goal):
    """Returns (found, cost, cells, expanded, generated)."""
    if g.blocked(*start) or g.blocked(*goal):
        return (False, UNREACHABLE, [], 0, 0)
    W = g.w
    gs = {}
    parent = {}
    si = start[1] * W + start[0]
    gi = goal[1] * W + goal[0]
    gs[si] = 0
    parent[si] = si
    seq = 0
    heap = [(octile(*start, *goal), octile(*start, *goal), seq, si, 0)]
    generated, expanded = 1, 0
    while heap:
        f, h, _, i, gv = heapq.heappop(heap)
        if gs[i] != gv:
            continue
        expanded += 1
        if i == gi:
            cells = []
            j = i
            while True:
                cells.append((j % W, j // W))
                if j == si:
                    break
                j = parent[j]
            cells.reverse()
            return (True, gv, cells, expanded, generated)
        x, y = i % W, i // W
        from_cost = g.cost(x, y)
        for dx, dy, step in NEIGHBOURS:
            if not edge_ok(g, x, y, dx, dy):
                continue
            nx, ny = x + dx, y + dy
            sc = step * from_cost
            if gv > MAXDIST - sc:
                continue
            cand = gv + sc
            ni = ny * W + nx
            if ni in gs and cand >= gs[ni]:
                continue
            gs[ni] = cand
            parent[ni] = i
            seq += 1
            hh = octile(nx, ny, *goal)
            heapq.heappush(heap, (cand + hh, hh, seq, ni, cand))
            generated += 1
    return (False, UNREACHABLE, [], expanded, generated)


from fractions import Fraction


def touched_cells(ax, ay, bx, by):
    """Every cell whose CLOSED unit square meets the closed segment between the two cell centres (slab method,
    exact rationals: a different algorithm from the C++ supercover walker and from the C++ test's cross products)."""
    px, py = Fraction(ax), Fraction(ay)
    dx, dy = Fraction(bx - ax), Fraction(by - ay)
    cells = []
    for cy in range(min(ay, by), max(ay, by) + 1):
        for cx in range(min(ax, bx), max(ax, bx) + 1):
            lo, hi = Fraction(0), Fraction(1)
            ok = True
            for p, d, c in ((px, dx, cx), (py, dy, cy)):
                a, b = Fraction(c) - Fraction(1, 2), Fraction(c) + Fraction(1, 2)
                if d == 0:
                    if p < a or p > b:
                        ok = False
                        break
                else:
                    t1, t2 = (a - p) / d, (b - p) / d
                    if t1 > t2:
                        t1, t2 = t2, t1
                    lo, hi = max(lo, t1), min(hi, t2)
                    if lo > hi:
                        ok = False
                        break
            if ok:
                cells.append((cx, cy))
    return cells


def digital_line(ax, ay, bx, by):
    """The cells of the digital line: along the longer axis exactly, the other rounded half up."""
    adx, ady = abs(bx - ax), abs(by - ay)
    n = max(adx, ady)
    sx = 1 if bx >= ax else -1
    sy = 1 if by >= ay else -1
    if n == 0:
        return [(ax, ay)]
    return [(ax + sx * ((2 * i * adx + n) // (2 * n)), ay + sy * ((2 * i * ady + n) // (2 * n))) for i in range(n + 1)]


def line_price(g, ax, ay, bx, by):
    cells = digital_line(ax, ay, bx, by)
    total = 0
    for (x0, y0), (x1, y1) in zip(cells, cells[1:]):
        step = 14 if (x0 != x1 and y0 != y1) else 10
        total += step * g.cost(x0, y0)
    return total


def los(g, a, b):
    if g.blocked(*a) or g.blocked(*b):
        return False, 0
    for c in touched_cells(a[0], a[1], b[0], b[1]):
        if g.blocked(*c):
            return False, 0
    return True, line_price(g, a[0], a[1], b[0], b[1])


def smooth(g, cells):
    n = len(cells)
    if n <= 2:
        return list(cells)
    P = [0]
    for k in range(n - 1):
        P.append(P[-1] + line_price(g, *cells[k], *cells[k + 1]))
    out = [cells[0]]
    i = 0
    while i < n - 1:
        pick = i + 1
        for j in range(n - 1, i + 1, -1):
            ok, price = los(g, cells[i], cells[j])
            if ok and price <= P[j] - P[i]:
                pick = j
                break
        out.append(cells[pick])
        i = pick
    return out


def picture(g, cells):
    on = {c: k for k, c in enumerate(cells)}
    out = []
    for y in range(g.h):
        row = ''
        for x in range(g.w):
            if g.blocked(x, y):
                row += '#'
            elif cells and (x, y) == cells[0]:
                row += 'S'
            elif cells and (x, y) == cells[-1]:
                row += 'G'
            elif (x, y) in on:
                row += '*'
            else:
                row += str(g.cost(x, y)) if g.cost(x, y) > 1 else '.'
        out.append(row)
    return '\n'.join(out)


def selfcheck():
    bad = 0
    for seed in range(1, 13):
        g = random_grid(10, 8, seed, 22, 18, 7)
        for gy in range(g.h):
            for gx in range(g.w):
                d = dijkstra(g, (gx, gy))
                for sy in range(g.h):
                    for sx in range(g.w):
                        found, cost, cells, _, _ = astar(g, (sx, sy), (gx, gy))
                        want = d[sy * g.w + sx]
                        if found != (want != UNREACHABLE) or (found and cost != want):
                            bad += 1
    print('astar vs dijkstra disagreements:', bad)
    return bad



class Fnv:
    def __init__(self):
        self.h = 14695981039346656037

    def u32(self, v):
        for i in range(4):
            self.h ^= (v >> (8 * i)) & 0xFF
            self.h = (self.h * 1099511628211) & MASK


def f32(v):
    """A double rounded to the nearest float32, which is what one IEEE single operation leaves. The product of two float32 is exact in a
    double and so is the sum of two of similar size, so rounding the double once is the single rounding the C++ makes."""
    import struct
    return struct.unpack('<f', struct.pack('<f', v))[0]


def cell_center_bits(origin, cell_size, x, y):
    """NavBounds::CellCenter on the ground plane, every operation in float32 as the C++ does it with FP contraction off:
    across = float(x + 0.5) * cellSize rounded, then origin + across rounded (the y component is origin.y + 0, exact)."""
    import struct
    ox, oy, oz = (f32(v) for v in origin)
    cell = f32(cell_size)
    across = f32(f32(x + 0.5) * cell)
    along = f32(f32(y + 0.5) * cell)
    return [struct.unpack('<I', struct.pack('<f', v))[0] for v in (f32(ox + across), oy, f32(oz + along))]


def hashes():
    """The three pinned hashes of tests/test_determinism.cpp (testThePathsOfSeededGridsHashToTheSameNumberOnEveryBuild).

    The first float hash is over a grid placed with an origin and a cell size that are EXACT in binary (-3.5, 0.25, 12.25 and 0.75: every
    sum and product is exactly representable), so it is the same whether or not a compiler fuses a multiply and an add. The second is over
    an origin and a cell size that are not (-3.3, 0.7, 12.1 and 0.1), where the fused result and the rounded one differ in the last bit: it
    is the one that notices a build that contracts."""
    specs = [(21, 16, 12, 22, 18, 9), (22, 24, 24, 28, 10, 5), (23, 30, 20, 15, 30, 9),
             (24, 17, 31, 35, 12, 4), (25, 40, 25, 25, 20, 7), (26, 9, 9, 10, 10, 3)]
    integers, floats, rounded = Fnv(), Fnv(), Fnv()
    origin, cell_size = (-3.5, 0.25, 12.25), 0.75
    origin2, cell_size2 = (-3.3, 0.7, 12.1), 0.1
    paths = found_n = shortened = folded = 0
    for (seed, w, h, wall, mud, mm) in specs:
        g = random_grid(w, h, seed, wall, mud, mm)
        open_cells = [(x, y) for y in range(h) for x in range(w) if not g.blocked(x, y)]
        rng = SplitMix64(seed * 17)
        for _ in range(40):
            a = open_cells[rng.below(len(open_cells))]
            b = open_cells[rng.below(len(open_cells))]
            f, cost, cells, expanded, generated = astar(g, a, b)
            kept = smooth(g, cells)
            paths += 1
            found_n += f
            shortened += len(kept) < len(cells)
            folded += len(cells)
            integers.u32(1 if f else 0)
            integers.u32(cost)
            integers.u32(len(cells))
            for (x, y) in cells:
                integers.u32(x)
                integers.u32(y)
            integers.u32(expanded)
            integers.u32(generated)
            integers.u32(len(kept))
            for (x, y) in kept:
                integers.u32(x)
                integers.u32(y)
            for (x, y) in kept:
                # CellCenter on the ground plane: origin + (across, 0, along), each operation rounded to float32
                for bits in cell_center_bits(origin, cell_size, x, y):
                    floats.u32(bits)
                for bits in cell_center_bits(origin2, cell_size2, x, y):
                    rounded.u32(bits)
    print("paths", paths, "found", found_n, "shortened", shortened, "cells folded", folded)
    print("integer path hash  %016x" % integers.h)
    print("waypoint float hash %016x" % floats.h)
    print("waypoint float hash, origin and cell not exact in binary: %016x" % rounded.h)


def pins():
    """Prints every number tests/test_nav.cpp pins that this reference can compute, for a reviewer to compare."""
    A = from_picture(["." * 9] * 6)
    B = from_picture([".........", ".........", "....###..", "....###..", ".........", "........."])
    C = from_picture(["....#....", "....#....", "....#.5..", "....#....", "........."])
    for name, g, s, t in (("A", A, (0, 0), (8, 5)), ("B", B, (0, 3), (8, 3)), ("C", C, (0, 0), (8, 4)), ("C back", C, (8, 4), (0, 0))):
        f, c, cells, e, gn = astar(g, s, t)
        print(name, "cost", c, "cells", len(cells), "expanded", e, "generated", gn)
        print(picture(g, cells))
        print("  smoothed:", smooth(g, cells))
    for n in (7, 9):
        tot = sum(len(touched_cells(ax, ay, bx, by)) for ay in range(n) for ax in range(n) for by in range(n) for bx in range(n))
        print("cells touched, summed over every pair of an open %d x %d grid:" % (n, n), tot)
    g = random_grid(9, 9, 41, 15, 25, 6)
    cells = [(x, y) for y in range(9) for x in range(9) if not g.blocked(x, y)]
    pairs = sight = psum = asym = 0
    for a in cells:
        for b in cells:
            pairs += 1
            ok, p = los(g, a, b)
            if ok:
                sight += 1
                psum += p
                if p != los(g, b, a)[1]:
                    asym += 1
    print("seed 41 9x9: pairs", pairs, "sight", sight, "priceSum", psum, "asymmetric", asym)
    specs = [(1, 7, 6, 20, 15, 5), (2, 8, 8, 25, 20, 9), (3, 9, 7, 30, 10, 4), (4, 10, 9, 15, 30, 9), (5, 11, 11, 35, 15, 6), (6, 12, 8, 20, 25, 9)]
    tot = short = hops = 0
    for (seed, w, h, wall, mud, mm) in specs:
        gg = random_grid(w, h, seed, wall, mud, mm)
        cs = [(x, y) for y in range(h) for x in range(w) if not gg.blocked(x, y)]
        rng = SplitMix64(seed * 13)
        for _ in range(200):
            a = cs[rng.below(len(cs))]
            b = cs[rng.below(len(cs))]
            f, c, cl, e, gn = astar(gg, a, b)
            if not f:
                continue
            tot += 1
            sm = smooth(gg, cl)
            short += len(sm) < len(cl)
            hops += len(sm) - 1
    print("seeded paths", tot, "shortened", short, "hops", hops)


def review():
    """The numbers of the review pass's cases in tests/test_nav.cpp, from the rules in this file and not from the C++."""
    # (1) A route that costs exactly kMaxDistance with a dead-end pocket whose cells are dearer than the route can afford: a corridor
    # along row 0 (6,553 cells of 65,535, one of 45,873, two of 1), row 1 a wall but for (6552,1) at 45,874 and the two cells the
    # last diagonal needs, row 2 a wall but for (6552,2). The pocket's second cell is reached at 4,294,967,290 and has a heuristic of 34,
    # so its f passes 2^32 and a search that keeps f in 32 bits expands it where this one never does.
    last = 6555
    g = Grid(last + 1, 3, 0)
    for x in range(last - 2):
        g.set(x, 0, 65535)
    g.set(last - 2, 0, 45873)
    g.set(last - 1, 0, 1)
    g.set(last, 0, 1)
    g.set(last - 1, 1, 1)
    g.set(last, 1, 1)
    g.set(last - 3, 1, 45874)
    g.set(last - 3, 2, 1)
    found, cost, cells, expanded, generated = astar(g, (0, 0), (last, 1))
    print("pocket scene: found", found, "cost", cost, "cells", len(cells), "expanded", expanded, "generated", generated)
    # (2) What a line along a row of a million cells at 65,535 costs: a million minus one steps of ten times that.
    steps = (1 << 20) - 1
    print("row of 2^20 cells at 65535, end to end:", steps * 10 * 65535)
    # (3) Every cost: a step off a cell of cost v is 10 v straight and 14 v diagonal (nothing to compute: written here so the reference says it)
    print("a straight step off cost 65535:", 10 * 65535, "a diagonal one:", 14 * 65535)


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == 'selfcheck':
        sys.exit(1 if selfcheck() else 0)
    if len(sys.argv) > 1 and sys.argv[1] == 'pins':
        pins()
    if len(sys.argv) > 1 and sys.argv[1] == 'hashes':
        hashes()
    if len(sys.argv) > 1 and sys.argv[1] == 'review':
        review()
