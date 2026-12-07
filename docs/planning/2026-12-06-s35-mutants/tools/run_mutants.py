# The 92 named defects of card S35, one at a time: each is an exact text replaced once in one source file of a scratch worktree, the suites that can see S35 are built
# and run (ctest, a 300 second limit each), the file is put back, and the mutant's patch is kept. A mutant that no suite fails ("SURVIVED") is a finding: a test is written.
#
#   git worktree add --detach /tmp/w1-mut-s35 <commit>; cmake -S /tmp/w1-mut-s35 -B /tmp/w1-mut-s35/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_EDITOR=OFF -DSUPERSONIC_BUILD_HEADLESS=OFF
#   WT=/tmp/w1-mut-s35 OUT=<dir> python3 run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
#
import subprocess, sys, os, json, time, re

import os
ROOT = os.environ.get('WT', '/tmp/w1-mut-s35')          # the scratch worktree the mutants are made in (a detached checkout of the commit under test, built in WT/build)
OUT = os.environ.get('OUT', '/tmp/s35-mutants-out')      # where each mutant's patch and the results go
TARGETS = "test_tilecollision test_character test_tilemap test_serialize test_undo test_debugdraw test_physics test_queries test_shapecast test_determinism test_contacts test_heightfield test_simdriver GameScripts".split()
CTEST_RE = '^(' + '|'.join(t for t in TARGETS if t != 'GameScripts') + ')$'

# (id, name, file, old, new, what it breaks)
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
SH = 'src/core/StateHash.cpp'
CD = 'src/core/ComponentCodec.cpp'
TI = 'src/core/TiledImport.cpp'
SD = 'src/core/SimulationDriver.cpp'
DD = 'src/core/DebugDraw.cpp'

# ---- TileGrid ----
mut('T01', 'spread-never-flat', TG, "    bool flat = true;\n    for (int i = 1; i < m_count; ++i) {", "    bool flat = false;\n    for (int i = 1; i < m_count; ++i) {", 'the spread: every run is reduced to its deepest four, the first cells\' points on ties')
mut('T02', 'seam-rule-off', TG, "const unsigned covered = context.options.seamRule ? coveredFaces(context.map, context.collider, column, row, info) : 0u;", "const unsigned covered = 0u;", 'the seam rule: an internal face is a wall')
mut('T03', 'seam-no-projection', TG, "        if (!onFace) continue;\n        normal.x -= outward", "        continue;\n        normal.x -= outward", 'the seam rule at a covered face\'s corner: a round shape\'s contact leans')
mut('T04', 'seam-cos-wide', TH, "static constexpr float kSeamCos = 0.99f;", "static constexpr float kSeamCos = 0.2f;", 'a contact 78 degrees off a covered face counts as on it')
mut('T05', 'slope-leg-covers-nothing', TG, "if (info.shape == TileShape::Slope45) return (coverable(info) & (1u << face)) != 0u;", "if (info.shape == TileShape::Slope45) return false;", 'a slope\'s leg does not cover the face beside it')
mut('T06', 'speculative-at-nearest-cell', TG, "points[0].position = hasReference ? reference : sum / static_cast<float>(agreeing);", "points[0].position = points[0].position;", 'the speculative brake is applied at the nearest cell\'s point, off the body\'s centre')
mut('T07', 'flat-tolerance-1e-4', TG, "constexpr float kFlatRun = 0.02f;", "constexpr float kFlatRun = 1.0e-4f;", 'the flat-run tolerance of the card: a resting body is not flat')
mut('T08', 'merge-ignores-normal', TG, "        if (glm::dot(m_candidates[i].normal, contact.normal) < kSameNormalCos) continue;\n", "", 'two faces of a corner at one point are one contact')
mut('T09', 'merge-removed', TG, "        if (glm::dot(apart, apart) > kSamePointSquared) continue;\n", "        continue;\n", 'the same point reported by two cells is two contacts')
mut('T10', 'depth-tie-exact', TG, "        if (m_candidates[i].penetration < deepest - kDepthTie) continue;", "        if (m_candidates[i].penetration < deepest) continue;", 'the spread starts at whichever point a float calls deepest')
mut('T11', 'cap-replaces-on-tie', TG, "    if (contact.penetration > m_candidates[shallowest].penetration) m_candidates[shallowest] = contact;", "    if (contact.penetration >= m_candidates[shallowest].penetration) m_candidates[shallowest] = contact;", 'a full candidate list takes an equal point (the later displaces the earlier)')
mut('T12', 'table-past-end-empty', TG, "info.shape = value <= static_cast<uint8_t>(TileShape::Slope45) ? static_cast<TileShape>(value) : TileShape::Solid;", "info.shape = value <= static_cast<uint8_t>(TileShape::Slope45) ? static_cast<TileShape>(value) : TileShape::Empty;", 'a table byte that is no shape is a hole')
mut('T13', 'no-table-empty', TG, "    info.shape = TileShape::Solid;\n    const uint32_t index", "    info.shape = TileShape::Empty;\n    const uint32_t index", 'no table, or an index past it, is a hole')
mut('T14', 'flipH-ignored', TG, "info.flipH = TilemapComponent::FlipH(cell);", "info.flipH = false;", 'a mirrored slope is not mirrored')
mut('T15', 'slope-variants-swapped', TG, "return hulls[(flipH ? 1 : 0) + (flipV ? 2 : 0)];", "return hulls[(flipH ? 2 : 0) + (flipV ? 1 : 0)];", 'FlipH and FlipV pick each other\'s prism')
mut('T16', 'range-edge-not-touched', TG, "column1 = static_cast<uint32_t>(std::min(std::max(std::floor(localMax.x), 0.0f), lastColumn));", "column1 = static_cast<uint32_t>(std::min(std::max(std::ceil(localMax.x) - 1.0f, 0.0f), lastColumn));", 'a box ending on a cell edge does not touch the cell beyond')
mut('T17', 'oneway-slab-thick', TG, "out.obb.halfExtent = glm::vec3(0.5f, 0.125f, half);", "out.obb.halfExtent = glm::vec3(0.5f, 0.25f, half);", 'the one-way slab is half a cell, standing above the cell')
mut('T18', 'thickness-ignored', TG, "out.obb.halfExtent = glm::vec3(0.5f, 0.5f, half);", "out.obb.halfExtent = glm::vec3(0.5f, 0.5f, 0.5f);", 'the collider\'s thickness')
mut('T19', 'ray-tie-order', TG, "        if (untilX <= untilY) {", "        if (untilX < untilY) {", 'a ray through a cell corner visits the other neighbour first')
mut('T20', 'contains-slope-inverted', TG, "                inside = y <= x;", "                inside = y >= x;", 'a point in a slope tile is in the other half')
mut('T21', 'local-box-height', TG, "return glm::vec3(0.0f, -static_cast<float>(map.height), -collider.thickness * 0.5f);", "return glm::vec3(0.0f, -static_cast<float>(map.height) + 1.0f, -collider.thickness * 0.5f);", 'the map\'s box is a row short at the bottom')
mut('T22', 'hull-normal-unflipped', TG, "addCell(context, column, row, info, CollisionHull::CollideHullHull(hull, target, options.margin, options.stableContactOrder), true);", "addCell(context, column, row, info, CollisionHull::CollideHullHull(hull, target, options.margin, options.stableContactOrder), false);", 'a hull is pushed into the cells, not out of them')
mut('T23', 'capsule-normal-flipped', TG, "addCell(context, column, row, info, found, false);", "addCell(context, column, row, info, found, true);", 'a ball is pulled into the cells')
mut('T24', 'oneway-cells-solid', TG, "if (info.shape == TileShape::OneWayTop && context.options.oneWay.active) {", "if (false) {", 'a OneWayTop cell is solid from every side')
mut('T25', 'oneway-no-spin', TG, "const glm::vec3 atContact = one.relativeVelocity + glm::cross(one.angularVelocity, contact.position - one.centre);", "const glm::vec3 atContact = one.relativeVelocity;", 'a one-way tile reads the centre\'s velocity and not the contact\'s')
mut('T26', 'candidate-cap-4', TH, "static constexpr int kCandidates = 32;", "static constexpr int kCandidates = 4;", 'the candidate list is four, the spread has nothing to choose from')
mut('T27', 'p1-nearest-not-farthest', TG, "        if (squared > farthest) { farthest = squared; pick[1] = i; }", "        if (squared < farthest || farthest < 0.0f) { farthest = squared; pick[1] = i; }", 'the second point of the spread is the nearest to the first')
mut('T28', 'order-not-perimeter', TG, "            if (handed < 0.0f) std::swap(order[i], order[j]);", "            if (handed > 0.0f) std::swap(order[i], order[j]);", 'the four points are in the reverse order round the perimeter')

# ---- solver ----
mut('P01', 'tile-branch-behind-hull', PS, "        if (a.shape == Shape::TileGrid || b.shape == Shape::TileGrid) {\n            // A TILE GRID against anything (S35)", "        if ((a.shape == Shape::TileGrid || b.shape == Shape::TileGrid) && a.shape != Shape::Hull && b.shape != Shape::Hull) {\n            // A TILE GRID against anything (S35)", 'the pair order of the card: a hull body against a map is collided as a default capsule')
mut('P02', 'tile-gather-ignores-precedence', PS, "HeightfieldColliderComponent>(entity)) continue;\n        if (inactive(entity)) continue;\n\n        auto* transform = registry.try_get<TransformComponent>(entity);\n        const auto* tiles", "HeightfieldColliderComponent>(entity) && false) continue;\n        if (inactive(entity)) continue;\n\n        auto* transform = registry.try_get<TransformComponent>(entity);\n        const auto* tiles", 'one collider per entity: a map beside a box is gathered too')
mut('P03', 'tile-bounds-unscaled', PS, "const glm::vec3 localHalf = (localMax - localMin) * 0.5f * body.fieldScale;", "const glm::vec3 localHalf = (localMax - localMin) * 0.5f;", 'the broadphase box of a scaled map')
mut('P04', 'tile-facing-flipped', PS, "const float facing = (a.shape == Shape::TileGrid) ? 1.0f : -1.0f;", "const float facing = (a.shape == Shape::TileGrid) ? -1.0f : 1.0f;", 'the contact normal of a map points into it')
mut('P05', 'tile-no-reference', PS, "            local.hasReference = true;", "            local.hasReference = false;", 'the speculative brake is applied off the body\'s centre')
mut('P06', 'tile-oneway-inactive', PS, "tileOptions.oneWay.active = true;", "tileOptions.oneWay.active = false;", 'a OneWayTop tile is solid from every side')
mut('P07', 'tile-margin-zero', PS, "tileOptions.margin = pairMargin * inverseScale;", "tileOptions.margin = 0.0f;", 'no speculative contact against a map: a fast body tunnels')
mut('P08', 'oneway-component-off', PS, "const bool anyOneWay = registry.storage<OneWayPlatformComponent>().size() > 0;", "const bool anyOneWay = false;", 'an OneWayPlatformComponent is solid from every side')
mut('P09', 'oneway-trigger-gate-removed', PS, "        if (anyOneWay && !isTrigger) {", "        if (anyOneWay) {", 'a one-way trigger reports only what falls onto it')
mut('P10', 'oneway-no-spin', PS, "return body.rigid->velocity + glm::cross(body.rigid->angularVelocity, point - body.centre);\n                };", "return body.rigid->velocity;\n                };", 'a one-way component reads the centre\'s velocity and not the contact\'s')
mut('P11', 'oneway-embed-slop', PS, "                return !OneWay::AcceptsContact(side / sideLength, towardMover, velocityAt(mover) - velocityAt(platform), penetration, deltaTime,\n                                               std::max(solver.slop, OneWay::kEmbedLimit));", "                return !OneWay::AcceptsContact(side / sideLength, towardMover, velocityAt(mover) - velocityAt(platform), penetration, deltaTime,\n                                               solver.slop);", 'a loaded stack falls through a one-way component')
mut('P12', 'oneway-direction-flipped', PS, "if (rejects(a, b, normal) || rejects(b, a, -normal)) continue;", "if (rejects(a, b, -normal) || rejects(b, a, normal)) continue;", 'the side of a one-way platform that is solid is the other')

# ---- queries ----
mut('Q01', 'ray-normal-unrotated', PQ, "    outNormal = shape.fieldAxes * localNormal;\n    return true;\n}\n\n// Walks every collider", "    outNormal = localNormal;\n    return true;\n}\n\n// Walks every collider", 'the normal of a ray hit on a turned map')
mut('Q02', 'tile-wanted-skipped', PQ, "        if (!wanted(entity, collider.isTrigger, collider.layer, collider.collidesWith)) continue;\n\n        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();\n\n        QueryShape shape;\n        shape.entity = entity;\n        shape.kind = QueryShape::Kind::TileGrid;", "        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();\n\n        QueryShape shape;\n        shape.entity = entity;\n        shape.kind = QueryShape::Kind::TileGrid;", 'a map is found whatever the layer, the trigger flag or the ignore')
mut('Q03', 'overlap-part-unset', PQ, "        out.part = local.points[deepest].cell;\n", "", 'an overlap does not name its cell')
mut('Q04', 'cast-seam-rule-off', PQ, "            glm::vec3 hitNormal = swept.normal;\n            if (!TileGrid::ApplySeamRule(*target.tiles, *target.tileCollider, column, row, info, swept.point, hitNormal)) return;", "            glm::vec3 hitNormal = swept.normal;", 'a cast along a floor meets the next cell\'s near face')
mut('Q05', 'cast-graze-not-checked', PQ, "            if (glm::dot(localMotion, hitNormal) >= -ShapeSweep::kGrazingCos * glm::length(localMotion)) return;\n", "", 'a cast along a floor meets the corner of the next cell')
mut('Q06', 'cast-part-zero', PQ, "                part = row * target.tiles->width + column;", "                part = 0;", 'a cast hit does not name its cell')
mut('Q07', 'point-unscaled', PQ, "return TileGrid::ContainsPoint(*target.tiles, *target.tileCollider, intoField * (point - target.fieldOrigin) * inverseScale);", "return TileGrid::ContainsPoint(*target.tiles, *target.tileCollider, intoField * (point - target.fieldOrigin));", 'a point query on a scaled map')
mut('Q08', 'formover-ignores-map', PQ, "    else if (const auto* grid = registry.try_get<TilemapColliderComponent>(mover)) { layer = grid->layer; collidesWith = grid->collidesWith; }\n", "", 'the mover filter of a map')

# ---- one-way predicate ----
mut('O01', 'rise-not-rejected', OW, "    if (!(along <= kRiseSpeed)) return false;\n", "", 'a body rising through a one-way platform is stopped by it')
mut('O02', 'embed-zero', OW, "    return depthAtStart <= embedLimit;", "    return depthAtStart <= 0.0f;", 'a body resting on a one-way platform sinks through it')
mut('O03', 'contact-facing-missing', OW, "    if (!(glm::dot(contactNormal, platformNormal) >= kFacesCos)) return false;\n    const float along", "    const float along", 'the side and the underside of a one-way platform are solid')
mut('O04', 'cast-facing-missing', OW, "    if (!(glm::dot(hitNormal, platformNormal) >= kFacesCos)) return false;\n    return glm::dot(motion", "    return glm::dot(motion", 'a character jumping from below is stopped by the underside (the card\'s own rule)')
mut('O05', 'dropthrough-ignored', OW, "    if (dropThrough || startedOverlapping) return false;", "    if (startedOverlapping) return false;", 'dropThrough does nothing')
mut('O06', 'cast-motion-sign', OW, "    return glm::dot(motion, hitNormal) < 0.0f;", "    return glm::dot(motion, hitNormal) > 0.0f;", 'a character is stopped by a platform it is leaving, and falls through one it lands on')
mut('O07', 'depth-at-start-sign', OW, "    const float depthAtStart = depth + along * dt;", "    const float depthAtStart = depth - along * dt;", 'the depth a body began the step at is deeper than it is')
mut('O08', 'cast-started-overlapping-ignored', OW, "    if (dropThrough || startedOverlapping) return false;", "    if (dropThrough) return false;", 'a character inside a one-way platform is pushed out of it')

# ---- moving platform ----
mut('M01', 'dt-is-the-step', MP, "PhysicsSystem::MoveKinematic(registry, entity, parentWorldPoint(registry, entity, local), gameTick);", "PhysicsSystem::MoveKinematic(registry, entity, parentWorldPoint(registry, entity, local), gameTick / 3.0f);", 'the velocity is displacement over a third of the tick: a rider at 20 Hz goes three times too far')
mut('M02', 'pause-one-short', MP, "platform.pauseLeft = platform.pauseTicks;", "platform.pauseLeft = platform.pauseTicks - 1;", 'a pause of n ticks is n - 1')
mut('M03', 'pingpong-back-wrong', MP, "        from = waypoints[forward - back];\n        to = waypoints[forward - back - 1];", "        from = waypoints[back];\n        to = waypoints[back + 1];", 'the way back of a ping-pong is the way out again')
mut('M04', 'inactive-moves', MP, "        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n\n        auto& platform", "        auto& platform", 'a switched-off platform moves')
mut('M05', 'not-kinematic-advances', MP, "        if (rigid == nullptr || !rigid->isKinematic) {\n            warnNotKinematic(registry, entity);\n            continue;\n        }", "        if (rigid == nullptr) {\n            continue;\n        }", 'a platform that is not kinematic advances along a path it is not on')
mut('M06', 'wraps-not', MP, "            platform.segment = (platform.segment + 1) % count;\n            platform.along = 0.0f;\n            continue;", "            platform.segment = platform.segment + 1;\n            platform.along = 0.0f;\n            continue;", 'a zero-length segment is passed over without wrapping')
mut('M07', 'position-not-clamped', MP, "    const float t = along <= 0.0f ? 0.0f : (along >= length ? 1.0f : along / length);", "    const float t = along / length;", 'a path state past the end of its segment is past the end of it')

# ---- hash, driver ----
mut('H01', 'hash-without-along', SH, "            hash = mixFloat(hash, platform->along);\n", "", 'the platform\'s distance along its segment is not in the state hash')
mut('H02', 'hash-without-segment', SH, "            hash = mix(hash, &platform->segment, sizeof(platform->segment));\n", "", 'the platform\'s segment is not in the state hash')
mut('D01', 'driver-no-platforms', SD, "            MovingPlatformSystem::Update(m_p.registry, gameTick);\n\n            // THIS TICK'S SOLVER PLAN", "            // THIS TICK'S SOLVER PLAN", 'the tick never moves a platform')
mut('D02', 'driver-platforms-after-physics', SD, "            MovingPlatformSystem::Update(m_p.registry, gameTick);\n\n            // THIS TICK'S SOLVER PLAN", "            // THIS TICK'S SOLVER PLAN", 'the platforms are moved after the solver (set below)')
mut('D03', 'driver-platforms-in-held-tick', SD, "            MovingPlatformSystem::Update(m_p.registry, gameTick);\n\n            // THIS TICK'S SOLVER PLAN", "            // THIS TICK'S SOLVER PLAN", 'a held tick moves the platforms (set below)')

# ---- controller ----
mut('C01', 'controller-oneway-solid', CC, "    if (state->registry != nullptr && passesOneWay(*state, candidate)) return false;\n", "", 'the character is stopped by every one-way platform')
mut('C02', 'controller-dropthrough-off', CC, "    caster.accept.dropThrough = options.dropThrough;", "    caster.accept.dropThrough = false;", 'dropThrough is not passed to the cast')
mut('C03', 'controller-every-cell-oneway', CC, "        if (TileGrid::ShapeAt(*map, *collider, candidate.part % map->width, candidate.part / map->width).shape != TileShape::OneWayTop) return false;", "        if (TileGrid::ShapeAt(*map, *collider, candidate.part % map->width, candidate.part / map->width).shape == TileShape::Empty) return false;", 'every cell of a map is one-way to the character')
mut('C04', 'controller-local-normal', CC, "        platformNormal = worldDirectionOf(registry, candidate.entity, oneWay->normal);", "        platformNormal = oneWay->normal;", 'the controller reads a one-way normal in the entity\'s frame as the world\'s')

# ---- codec ----
mut('K01', 'codec-pauseticks-lost', CD, "        platform.pauseTicks = asI32(m[\"PauseTicks\"].AsNumber(0.0));", "        platform.pauseTicks = 0;", 'PauseTicks is not read')
mut('K02', 'codec-waypoints-cut', CD, "        const size_t count = std::min(waypoints.size(), kMaxWaypoints);", "        const size_t count = std::min(waypoints.size(), static_cast<size_t>(1));", 'a path is cut to one waypoint')
mut('K03', 'codec-shape-wraps', CD, "            grid.shapes.push_back(static_cast<uint8_t>(value > 255u ? 255u : value));", "            grid.shapes.push_back(static_cast<uint8_t>(value));", 'a shape past a byte wraps into another shape')
mut('K04', 'codec-thickness-default', CD, "        grid.thickness = g[\"Thickness\"].AsFloat(defaults.thickness);", "        grid.thickness = g[\"Thickness\"].AsFloat(1.0f);", 'a collider with no Thickness key reads 1, not 2')
mut('K05', 'codec-empty-table-written', CD, "        if (!grid->shapes.empty()) {\n            out << indent << \"  \\\"Thickness\\\"", "        if (true) {\n            out << indent << \"  \\\"Thickness\\\"", 'an empty table is written as a key')
mut('K06', 'codec-oneway-default', CD, "readVec3(node[\"OneWayPlatform\"][\"Normal\"], glm::vec3(0.0f, 1.0f, 0.0f))", "readVec3(node[\"OneWayPlatform\"][\"Normal\"], glm::vec3(0.0f))", 'an empty one-way object has no side')

# ---- importer ----
mut('I01', 'tiled-flips-swapped', TI, "tilemap.Set(column, row, TilemapComponent::MakeCell(gid - tileset.firstGid, (raw & kFlipHorizontal) != 0u, (raw & kFlipVertical) != 0u));", "tilemap.Set(column, row, TilemapComponent::MakeCell(gid - tileset.firstGid, (raw & kFlipVertical) != 0u, (raw & kFlipHorizontal) != 0u));", 'Tiled\'s horizontal flip is the engine\'s vertical')
mut('I02', 'tiled-diagonal-allowed', TI, "        if ((raw & kFlipDiagonal) != 0u) {", "        if (false) {", 'a rotated tile imports as an unrotated one')
mut('I03', 'tiled-bytes-big-endian', TI, "        gids[i] = static_cast<uint32_t>(bytes[i * 4]) | (static_cast<uint32_t>(bytes[i * 4 + 1]) << 8) | (static_cast<uint32_t>(bytes[i * 4 + 2]) << 16) |\n                  (static_cast<uint32_t>(bytes[i * 4 + 3]) << 24);", "        gids[i] = static_cast<uint32_t>(bytes[i * 4 + 3]) | (static_cast<uint32_t>(bytes[i * 4 + 2]) << 8) | (static_cast<uint32_t>(bytes[i * 4 + 1]) << 16) |\n                  (static_cast<uint32_t>(bytes[i * 4]) << 24);", 'the layout is big-endian')
mut('I04', 'tiled-objects-take-an-index', TI, "        if (type != \"tilelayer\") continue;   // an object layer", "        if (type != \"tilelayer\") { ++sortKey; continue; }   // an object layer", 'object and image layers take a draw order')
mut('I05', 'tiled-chunk-512', TI, "const uint32_t chunk = std::max<uint32_t>(1u, std::min<uint32_t>(options.chunk, 256u));", "const uint32_t chunk = std::max<uint32_t>(1u, std::min<uint32_t>(options.chunk, 512u));", 'a chunk is 512 cells a side')
mut('I06', 'tiled-dotdot-allowed', TI, "        if (path.compare(start, end - start, \"..\") == 0) return false;\n", "", 'a tileset may be read from outside the map\'s folder')
mut('I07', 'tiled-class-swapped', TI, "    if (name == \"solid\") return TileShape::Solid;\n    if (name == \"oneway\") return TileShape::OneWayTop;", "    if (name == \"solid\") return TileShape::OneWayTop;\n    if (name == \"oneway\") return TileShape::Solid;", 'solid and oneway classes are swapped')
mut('I08', 'tiled-gid-off-by-one', TI, "if (owner == nullptr || gid - owner->firstGid >= owner->tileCount) {", "if (owner == nullptr || gid - owner->firstGid > owner->tileCount) {", 'a gid one past the tileset is accepted')
mut('I09', 'tiled-layer-cap-removed', TI, "        if (width * height > kMaxLayerCells) {\n            error = \"layer '\" + out.name", "        if (false) {\n            error = \"layer '\" + out.name", 'a layer of ten billion cells reaches the allocator')
mut('I10', 'tiled-zlib-unbounded', TI, "        std::vector<uint8_t> inflated(static_cast<size_t>(expected));\n        const int written = stbi_zlib_decode_buffer(reinterpret_cast<char*>(inflated.data()), static_cast<int>(inflated.size()),", "        std::vector<uint8_t> inflated(static_cast<size_t>(expected) + 8u * 1024u * 1024u);\n        const int written = stbi_zlib_decode_buffer(reinterpret_cast<char*>(inflated.data()), static_cast<int>(inflated.size()),", 'a zlib stream may expand eight megabytes past the layer\'s size')
mut('I11', 'tiled-orientation-unchecked', TI, "    if (orientation != \"orthogonal\") return fail(", "    if (false) return fail(", 'an isometric map imports as orthogonal')
mut('I12', 'tiled-margin-allowed', TI, "if (ts.Has(\"margin\") && (!wholeNumber(ts[\"margin\"], 0, 1e9, number) || number != 0)) return refuse(", "if (false) return refuse(", 'a tileset with a margin imports')

# ---- debug view ----
mut('G01', 'debug-covered-ignored', DD, "        const unsigned covered = TileGrid::CoveredFaces(tiles, collider, column, row, info);", "        const unsigned covered = 0u;", 'the debug view draws the grid and not the outline')
mut('G02', 'debug-no-bounds', DD, "    if (isTileMapCollider(registry, entity)) {\n        const auto& tiles = registry.get<TilemapComponent>(entity);\n        const auto& collider = registry.get<TilemapColliderComponent>(entity);\n        if (!TileGrid::Valid(tiles, collider)) return false;", "    if (false) {\n        const auto& tiles = registry.get<TilemapComponent>(entity);\n        const auto& collider = registry.get<TilemapColliderComponent>(entity);\n        if (!TileGrid::Valid(tiles, collider)) return false;", 'a contact with a map has no arrow')

def sh(cmd, timeout=1800):
    p = subprocess.run(cmd, shell=True, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr

def apply(m):
    id, name, file, old, new, what = m
    path = os.path.join(ROOT, file)
    src = open(path).read()
    if src.count(old) != 1:
        return None, 'old text found %d times' % src.count(old)
    mutated = src.replace(old, new, 1)
    # the three driver mutants are placed by their own rules
    if id == 'D02':
        anchor = "                m_approaching.insert(m_approaching.end(), m_stepApproaching.begin(), m_stepApproaching.end());\n            }\n        } else {"
        if mutated.count(anchor) != 1: return None, 'D02 anchor'
        mutated = mutated.replace(anchor, "                m_approaching.insert(m_approaching.end(), m_stepApproaching.begin(), m_stepApproaching.end());\n            }\n            MovingPlatformSystem::Update(m_p.registry, gameTick);\n        } else {", 1)
    if id == 'D03':
        anchor = "        if (tickPlan.runPhysics) {\n"
        if mutated.count(anchor) != 1: return None, 'D03 anchor'
        mutated = mutated.replace(anchor, "        MovingPlatformSystem::Update(m_p.registry, gameTick);\n        if (tickPlan.runPhysics) {\n", 1)
    open(path, 'w').write(mutated)
    return path, ''

def restore(file):
    sh('git checkout -q -- %s' % file)

def main():
    only = set(sys.argv[2:]) if len(sys.argv) > 2 else None
    mode = sys.argv[1] if len(sys.argv) > 1 else 'run'
    results = []
    for m in M:
        id, name, file, old, new, what = m
        if only and id not in only: continue
        path, why = apply(m)
        if path is None:
            print('%s %s: NOT APPLIED (%s)' % (id, name, why), flush=True)
            results.append({'id': id, 'name': name, 'status': 'not applied', 'why': why})
            continue
        if mode == 'dry':
            restore(file)
            print('%s %s: applies' % (id, name), flush=True)
            continue
        t0 = time.time()
        rc, out = sh('git diff -- %s > %s/%s-%s.patch' % (file, OUT, id, name))
        rc, out = sh('ninja -C build -j2 %s 2>&1 | tail -n 30' % ' '.join(TARGETS), timeout=3000)
        built = 'FAILED' not in out and 'error:' not in out
        if not built:
            status = 'does not compile'
            failing = []
        else:
            rc, out = sh("ctest --test-dir build -R '%s' --timeout 300 2>&1 | tail -n 40" % CTEST_RE, timeout=3000)
            failing = sorted(set(re.findall(r'(test_\w+)\s+\.*\s*\*{3}(?:Failed|Exception|Timeout|SEGFAULT|Not Run)', out)))
            failing += [x for x in re.findall(r'\d+ - (test_\w+) \(', out) if x not in failing]
            failing = sorted(set(failing))
            status = 'killed' if failing else 'SURVIVED'
        restore(file)
        results.append({'id': id, 'name': name, 'status': status, 'failing': failing, 'what': what, 'seconds': int(time.time() - t0)})
        print('%s %s: %s %s (%ds)' % (id, name, status, ','.join(failing), time.time() - t0), flush=True)
        with open(OUT + '/results.jsonl', 'a') as f:
            f.write(json.dumps(results[-1]) + '\n')
    # leave the tree as it was and rebuilt: the next run starts clean
main()
