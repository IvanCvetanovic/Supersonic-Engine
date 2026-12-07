# The named defects of the S35 REVIEW PASS, one at a time: each is an exact text replaced once in one source file of a scratch worktree, the suites that can see them are built and run
# (ctest, a 300 second limit each), the file is put back, and the mutant's patch is kept. A mutant that no suite fails ("SURVIVED") is a finding: a test is written.
#
#   git worktree add --detach /tmp/w1-mut-review <commit>; cmake -S /tmp/w1-mut-review -B /tmp/w1-mut-review/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
#   WT=/tmp/w1-mut-review OUT=<dir> python3 run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
#
import subprocess, sys, os, json, time, re

ROOT = os.environ.get('WT', '/tmp/w1-mut-review')
OUT = os.environ.get('OUT', '/tmp/s35-review-mutants-out')
TARGETS = "test_tilecollision test_character test_tilemap test_serialize test_undo test_debugdraw test_shapecast".split()
CTEST_RE = '^(' + '|'.join(TARGETS) + ')$'

M = []
def mut(id, name, file, old, new, what):
    M.append((id, name, file, old, new, what))

TG = 'src/core/TileGrid.cpp'
TH = 'src/core/TileGrid.hpp'
PS = 'src/core/PhysicsSystem.cpp'
PQ = 'src/core/PhysicsQueries.cpp'
OW = 'src/core/OneWay.hpp'
MP = 'src/core/MovingPlatformSystem.cpp'
CC = 'src/core/CharacterController.cpp'
TI = 'src/core/TiledImport.cpp'
TIH = 'src/core/TiledImport.hpp'

# ---- the way out of a sunk shape (blocker) and the corner support ----
mut('R01', 'no-way-out', TG, "    if (!seamlessCell(context.map, context.collider, column, row, covered, wider.obb)) return;\n", "    return;\n    if (!seamlessCell(context.map, context.collider, column, row, covered, wider.obb)) return;\n", 'a shape sunk at a seam has no contact: it falls through the floor')
mut('R02', 'seamless-cell-not-extended', TG, "        any = true;\n        switch (face) {", "        any = true;\n        continue;\n        switch (face) {", 'the cell is asked again as it was: its way out is still the shared face')
mut('R03', 'staged-always-used', TG, "    if (context.touching > 0) return;\n    for (int i = 0; i < context.stagedCount; ++i)", "    for (int i = 0; i < context.stagedCount; ++i)", 'the second answer is added whenever it exists, not only when nothing else touches')
mut('R04', 'staged-added-at-once', TG, "    addCell(context, column, row, info, collide(wider), flip, covered, true);", "    addCell(context, column, row, info, collide(wider), flip, covered, false);", 'the second answer goes straight into the manifold, ahead of what else touches')
mut('R05', 'fallback-for-gaps', TG, "    if (!overlapping) return;\n    TileGrid::CellShape wider;", "    TileGrid::CellShape wider;", 'a refused speculative contact (a gap) is asked again too')
mut('R06', 'fallback-not-for-solids-only', TG, "    if (covered == 0u || info.shape != TileShape::Solid) return;", "    if (covered == 0u) return;", 'the way out is asked for slabs and slopes as well, with no extension for them')
mut('R07', 'corner-kept', TG, "        if (!seamRule(covered, column, row, contact.position, contact.normal, &corrected) || corrected) continue;", "        if (!seamRule(covered, column, row, contact.position, contact.normal, &corrected)) continue;", 'the corner of the next cell is a second support again')
mut('R08', 'corrected-never-flagged', TG, "        if (corrected != nullptr) *corrected = true;\n", "        (void)corrected;\n", 'the rule never says it corrected: the corner is kept')
mut('R09', 'staged-cap-1', TG, "static constexpr int kStaged = 32;", "static constexpr int kStaged = 1;", 'the held-back answers keep one point')
mut('R10', 'staged-contacts-not-counted-touching', TG, "            if (contact.penetration >= 0.0f) ++context.touching;", "            ++context.touching;", 'a gap counts as a touch: the way out is not asked when only gaps were found')

# ---- the reduced candidate list ----
mut('R11', 'full-list-drops-the-newcomer', TG, "    Compact();\n    m_candidates[m_count++] = contact;", "    return;\n    Compact();\n    m_candidates[m_count++] = contact;", 'a full list drops the point that arrives (the first version kept the first 32)')
mut('R12', 'compact-keeps-gaps', TG, "    int live = 0;\n    for (int i = 0; i < m_count; ++i) {\n        if (m_candidates[i].penetration >= 0.0f) m_candidates[live++] = m_candidates[i];\n    }\n    m_count = live;\n    if (m_count < kCandidates) return;\n\n    int chosen[4];", "    if (m_count < kCandidates) return;\n\n    int chosen[4];", 'the reduction keeps the gaps beside the touches')
mut('R13', 'compact-nearest-gap-last', TG, "            if (m_candidates[i].penetration > m_candidates[nearest].penetration) nearest = i;\n        }\n        m_candidates[0] = m_candidates[nearest];", "            if (m_candidates[i].penetration >= m_candidates[nearest].penetration) nearest = i;\n        }\n        m_candidates[0] = m_candidates[nearest];", 'on a tie of gaps the later one is kept, not the earlier')
mut('R14', 'compact-order-lost', TG, "    for (int i = 1; i < 4; ++i) {   // by index: the order they were added in\n        for (int j = i; j > 0 && chosen[j] < chosen[j - 1]; --j) std::swap(chosen[j], chosen[j - 1]);\n    }\n", "", 'the four kept are left in the order they were chosen in, not the order they were added in')
mut('R15', 'compact-keeps-three', TG, "    for (int i = 0; i < kept; ++i) m_candidates[i] = reduced[i];\n    m_count = kept;", "    for (int i = 0; i < kept; ++i) m_candidates[i] = reduced[i];\n    m_count = kept - 1;", 'the reduction loses one of the four')
mut('R16', 'compact-all-gaps-keeps-none', TG, "        m_candidates[0] = m_candidates[nearest];\n        m_count = 1;\n        return;", "        m_count = 0;\n        return;", 'a list of gaps that fills is forgotten')

# ---- the relative velocity of a moving one-way map and the units ----
mut('R17', 'surface-velocity-not-subtracted', PS, "tileOptions.oneWay.surfaceVelocity = mapMoves ? intoGrid * grid.rigid->velocity * inverseScale : glm::vec3(0.0f);", "tileOptions.oneWay.surfaceVelocity = glm::vec3(0.0f);", 'a one-way map that rises reads its crate as rising through it')
mut('R18', 'surface-velocity-unscaled', PS, "tileOptions.oneWay.surfaceVelocity = mapMoves ? intoGrid * grid.rigid->velocity * inverseScale : glm::vec3(0.0f);", "tileOptions.oneWay.surfaceVelocity = mapMoves ? intoGrid * grid.rigid->velocity : glm::vec3(0.0f);", 'the map\'s velocity in metres where the mover\'s is in cells')
mut('R19', 'surface-spin-ignored', PS, "tileOptions.oneWay.surfaceSpin = mapMoves ? intoGrid * grid.rigid->angularVelocity : glm::vec3(0.0f);", "tileOptions.oneWay.surfaceSpin = glm::vec3(0.0f);", 'a one-way map that turns does not carry the speed of its turn into the rule')
mut('R20', 'rise-speed-in-metres-of-cells', PS, "tileOptions.oneWay.riseSpeed = OneWay::kRiseSpeed * inverseScale;", "tileOptions.oneWay.riseSpeed = OneWay::kRiseSpeed;", 'the rise speed is 0.01 cells a second, not 0.01 metres')
mut('R21', 'embed-limit-in-metres-of-cells', PS, "tileOptions.oneWay.embedLimit = std::max(solver.slop, OneWay::kEmbedLimit) * inverseScale;", "tileOptions.oneWay.embedLimit = std::max(solver.slop, OneWay::kEmbedLimit);", 'the embed limit is 3 cm of cells')
mut('R22', 'surface-centre-origin', PS, "tileOptions.oneWay.surfaceCentre = toGrid(grid.centre);", "tileOptions.oneWay.surfaceCentre = glm::vec3(0.0f);", 'the spin of a one-way map is taken about the map\'s origin, not the centre the solver uses')
mut('R23', 'rise-speed-argument-ignored', OW, "    if (!(along <= riseSpeed)) return false;", "    (void)riseSpeed;\n    if (!(along <= kRiseSpeed)) return false;", 'AcceptsContact takes the rise speed and ignores it')

# ---- the part hook of a cast ----
mut('R24', 'accept-part-ignored', PQ, "    if (target.kind != QueryShape::Kind::TileGrid || options.acceptPart == nullptr) return castAgainstOnce", "    if (true || target.kind != QueryShape::Kind::TileGrid || options.acceptPart == nullptr) return castAgainstOnce", 'a map is one hit again: a refused cell takes the map with it')
mut('R25', 'refused-cell-not-skipped', PQ, "        refused[refusedCount++] = hit.part;", "        refusedCount++;", 'the same cell is found again and again: nothing behind it is reached')
mut('R26', 'refusal-bound-off-by-one', PQ, "        if (refusedCount >= ShapeCastOptions::kMaxRefusedParts) return false;", "        if (refusedCount > ShapeCastOptions::kMaxRefusedParts) return false;", 'a seventeenth refused cell is stored past the array')
mut('R27', 'skip-ignored-in-overlap', PQ, "    if (overlapAgainstPlaced(target, probe, overlap, skipCells, skipCount) && overlap.depth > options.initialOverlapDepth) {", "    if (overlapAgainstPlaced(target, probe, overlap) && overlap.depth > options.initialOverlapDepth) {", 'a cell the character is inside and was refused is reported as the overlap again')
mut('R28', 'skip-ignored-in-sweep', PQ, "                if (skipCells[i] == row * target.tiles->width + column) return;", "                if (false) return;", 'a refused cell is swept again')
mut('R29', 'skip-ignored-in-narrowphase', TG, "                if (options.skipCells[i] == cell) return;", "                if (options.skipCells[i] == cell && false) return;", 'the narrowphase does not leave a refused cell out')
mut('R30', 'controller-part-hook-unset', CC, "    caster.options.acceptPart = &acceptPartHit;\n", "    (void)&acceptPartHit;\n", 'the controller does not give the cast its one-way decision per cell')
mut('R31', 'part-hook-accepts-all', CC, "    return state->registry == nullptr || !passesOneWay(*state, candidate);", "    (void)state;\n    (void)candidate;\n    return true;", 'the controller\'s part hook refuses nothing')

# ---- the platform that is not driven, Attach ----
mut('R32', 'halt-does-nothing', MP, "    rigid->velocity = glm::vec3(0.0f);\n    rigid->angularVelocity = glm::vec3(0.0f);\n}", "}", 'a platform that is not driven keeps its last velocity')
mut('R33', 'halt-keeps-spin', MP, "    rigid->angularVelocity = glm::vec3(0.0f);\n}", "}", 'Halt zeroes the velocity and not the spin')
mut('R34', 'nan-waypoint-drives', MP, "        for (size_t i = 0; drivable && i < platform.waypoints.size(); ++i) drivable = finite3(platform.waypoints[i]);\n", "", 'a waypoint that is not a number is followed')
mut('R35', 'halt-moves-non-kinematic', MP, "    if (rigid == nullptr || !rigid->isKinematic) return;\n    rigid->velocity", "    if (rigid == nullptr) return;\n    rigid->velocity", 'Halt zeroes a dynamic body\'s velocity')
mut('R36', 'attach-kinematic-always', MP, "    return registry.get<RigidBodyComponent>(entity).isKinematic;", "    registry.get<RigidBodyComponent>(entity).isKinematic = true;\n    return true;", 'a dynamic body is made kinematic by the menu')
mut('R37', 'attach-resets-path', MP, "    if (!registry.all_of<MovingPlatformComponent>(entity)) {\n        auto& platform", "    {\n        auto& platform", 'attaching again replaces the author\'s path')

# ---- the importer ----
mut('R38', 'scale-z-one', TI, "transform.scale = glm::vec3(unitX, unitY, std::max(unitX, unitY));", "transform.scale = glm::vec3(unitX, unitY, 1.0f);", 'a tile smaller than a unit is drawn at its size and collided as a whole unit')
mut('R39', 'scale-z-min', TI, "transform.scale = glm::vec3(unitX, unitY, std::max(unitX, unitY));", "transform.scale = glm::vec3(unitX, unitY, std::min(unitX, unitY));", 'a tile that is not square collides as its shorter side')
mut('R40', 'map-cells-not-accumulated', TI, "        totalCells += width * height;\n", "", 'the layers of a map are not counted together')
mut('R41', 'map-cells-off-by-one', TI, "        if (totalCells > kMaxMapCells) {", "        if (totalCells >= kMaxMapCells) {", 'a map of exactly the cap is refused')
mut('R42', 'entity-cap-off-by-one', TI, "    if (cost.entities > kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {\n        SUPERSONIC_LOG_ERROR", "    if (cost.entities >= kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {\n        SUPERSONIC_LOG_ERROR", 'Instantiate refuses exactly the most entities it allows')
mut('R43', 'instantiate-cap-removed', TI, "    if (cost.entities > kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {\n        SUPERSONIC_LOG_ERROR", "    if (false) {\n        SUPERSONIC_LOG_ERROR", 'Instantiate makes a map past the caps')
mut('R44', 'parse-cost-check-removed', TI, "    if (cost.entities > kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {\n        return fail", "    if (false) {\n        return fail", 'Parse takes a map that would make thousands of chunk-sized tilemaps')
mut('R45', 'measure-cells-by-count-not-chunk', TI, "            cost.cells += static_cast<uint64_t>(piece.width) * piece.height;", "            cost.cells += 1; (void)piece;", 'Measure counts a chunk as one cell')
mut('R46', 'owner-search-off-by-one', TI, "        if (map.tilesets[middle].firstGid <= gid) low = middle + 1;", "        if (map.tilesets[middle].firstGid < gid) low = middle + 1;", 'the first gid of a tileset belongs to the one before it')
mut('R47', 'pieces-not-ordered', TI, "        std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.tileset != b.tileset ? a.tileset < b.tileset : a.chunkIndex < b.chunkIndex; });\n", "", 'the entities are made in the order the chunks were walked, not by tileset and chunk')
mut('R48', 'slot-not-released', TI, "            for (const size_t slot : slots) slotOf[out[slot].tileset] = -1;\n", "", 'the next chunk adds to the last one\'s tilemap')
mut('R49', 'resolve-allows-climb', TI, "                if (parts.empty()) return false;\n                parts.pop_back();", "                if (!parts.empty()) parts.pop_back();", 'an image may climb out of the map\'s folder')
mut('R50', 'image-from-map-folder', TI, "const std::string sourceDirectory = slash == std::string::npos ? std::string() : source.substr(0, slash);", "const std::string sourceDirectory; (void)slash;", 'a tileset file\'s image is joined to the map\'s folder')
mut('R51', 'class-case-sensitive', TI, "        if (c >= 'A' && c <= 'Z') letters += static_cast<char>(c - 'A' + 'a');\n        else if", "        if (false) {}\n        else if", 'a class in capitals is no class')
mut('R52', 'class-separators-kept', TI, "        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) letters += c;", "        else letters += c;", '"one-way" and "Slope 45" are not the classes')
mut('R53', 'unknown-class-silent', TI, "    if (!unknown.empty()) {\n        SUPERSONIC_LOG_WARN", "    if (false) {\n        SUPERSONIC_LOG_WARN", 'a class that is not known is not said')
mut('R54', 'past-the-end-silent', TI, "    if (!pastTheEnd.empty()) {\n        SUPERSONIC_LOG_WARN", "    if (false) {\n        SUPERSONIC_LOG_WARN", 'an entry for a tile that is not there is not said')

# ---- boundaries the review found no case for (tests only; the engine's code was already like this) ----
mut('X01', 'tile-branch-stable-order-dropped', PS, "            tileOptions.stableContactOrder = settings.stableContactOrder;\n", "", 'the tile branch does not hand CollideHullHull the setting')
mut('X09', 'layer-offset-up', TI, "-static_cast<float>(piece.rowStart) * unitY - layer.offsetY / pixelsPerUnit", "-static_cast<float>(piece.rowStart) * unitY + layer.offsetY / pixelsPerUnit", 'a layer offset in y runs up')
mut('X11', 'atlas-rows-floor', TI, "piece.tilemap.atlasRows = (tileset.tileCount + tileset.columns - 1) / tileset.columns;", "piece.tilemap.atlasRows = tileset.tileCount / tileset.columns;", 'ten tiles in four columns are two rows')
mut('X12', 'chunk-x-unscaled', TI, "transform.position = glm::vec3(static_cast<float>(piece.columnStart) * unitX + layer.offsetX / pixelsPerUnit,", "transform.position = glm::vec3(static_cast<float>(piece.columnStart) + layer.offsetX / pixelsPerUnit,", 'a chunk\'s x is its first column, not the tile size times it')
mut('X20', 'json-tileset-source-refused', TI, "            if (!endsWith(source, \".tsj\") && !endsWith(source, \".json\")) return fail", "            if (!endsWith(source, \".tsj\")) return fail", 'a tileset that is a .json file is refused')
mut('Y07', 'slab-band-half', TG, "            case TileShape::OneWayTop: inside = v >= 0.75f; break;", "            case TileShape::OneWayTop: inside = v >= 0.5f; break;", 'a one-way slab is half a cell for a point')
mut('X18', 'seam-cos-wide-2', TH, "static constexpr float kSeamCos = 0.99f;", "static constexpr float kSeamCos = 0.9f;", 'a normal 26 degrees off a covered face is on it')
mut('Y10', 'controller-tile-normal-world-up', CC, "platformNormal = worldDirectionOf(registry, candidate.entity, glm::vec3(0.0f, 1.0f, 0.0f));", "platformNormal = glm::vec3(0.0f, 1.0f, 0.0f);", 'a turned one-way tile map is solid from the world\'s up')

def sh(cmd, timeout=3000):
    p = subprocess.run(cmd, shell=True, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr

def apply(m):
    id, name, file, old, new, what = m
    path = os.path.join(ROOT, file)
    src = open(path).read()
    if src.count(old) != 1:
        return None, 'old text found %d times' % src.count(old)
    open(path, 'w').write(src.replace(old, new, 1))
    return path, ''

def restore(file):
    sh('git checkout -q -- %s' % file)

def main():
    only = set(sys.argv[2:]) if len(sys.argv) > 2 else None
    mode = sys.argv[1] if len(sys.argv) > 1 else 'run'
    os.makedirs(OUT, exist_ok=True)
    for m in M:
        id, name, file, old, new, what = m
        if only and id not in only: continue
        path, why = apply(m)
        if path is None:
            print('%s %s: NOT APPLIED (%s)' % (id, name, why), flush=True)
            with open(OUT + '/results.jsonl', 'a') as f:
                f.write(json.dumps({'id': id, 'name': name, 'status': 'not applied', 'why': why}) + '\n')
            continue
        if mode == 'dry':
            restore(file)
            print('%s %s: applies' % (id, name), flush=True)
            continue
        t0 = time.time()
        sh('git diff -- %s > %s/%s-%s.patch' % (file, OUT, id, name))
        rc, out = sh('ninja -C build -j2 %s 2>&1 | tail -n 30' % ' '.join(TARGETS), timeout=3000)
        built = 'FAILED' not in out and 'error:' not in out
        if not built:
            status, failing = 'does not compile', []
        else:
            rc, out = sh("ctest --test-dir build -R '%s' --timeout 300 2>&1 | tail -n 40" % CTEST_RE, timeout=3000)
            failing = sorted(set(re.findall(r'(test_\w+)\s+\.*\s*\*{3}(?:Failed|Exception|Timeout|SEGFAULT|Not Run)', out)))
            failing += [x for x in re.findall(r'\d+ - (test_\w+) \(', out) if x not in failing]
            failing = sorted(set(failing))
            status = 'killed' if failing else 'SURVIVED'
        restore(file)
        r = {'id': id, 'name': name, 'status': status, 'failing': failing, 'what': what, 'seconds': int(time.time() - t0)}
        print('%s %s: %s %s (%ds)' % (id, name, status, ','.join(failing), time.time() - t0), flush=True)
        with open(OUT + '/results.jsonl', 'a') as f:
            f.write(json.dumps(r) + '\n')
main()
