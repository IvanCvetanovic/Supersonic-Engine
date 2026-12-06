#!/usr/bin/env python3
"""The mutants of X1: one deliberate defect each, in the new code, as (file, [(old, new)], what it breaks, gates).

usage: spec.py <out.json> [--check]     writes the spec mut.py reads; --check only verifies every `old` matches the source exactly once.
"""
import json, os, sys

R = os.environ.get('MUT_ROOT', os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..')))
SRC = R + '/src/core/'

M = []
def m(name, file, edits, desc, gates=None):
    M.append(dict(name=name, file=file, edits=edits, desc=desc, **({'gates': gates} if gates else {})))

SS = 'ShapeSweep.cpp'
PQ = 'PhysicsQueries.cpp'
SE = 'ScriptEngine.cpp'
SHAPECAST = ['test_shapecast']

# ---- ShapeSweep.cpp: the loop --------------------------------------------------------------------------------
m('X01-no-grazing-cut', SS, [('if (!(approach > kGrazingCos)) return out;', 'if (!(approach > 0.0f)) return out;')],
  'any approach above zero counts, so float noise in dot(motion, n) on a surface the shape slides along is a hit')
m('X02-sliding-is-a-hit-when-touching', SS, [('if (!(approach > kGrazingCos)) return out;', 'if (!(approach > kGrazingCos) && pose.gap > tolerance) return out;')],
  'a shape that touches the surface it slides along (or leaves) is a hit')
m('X03-end-pose-never-asked', SS, [('            if (t >= maxFraction) return out;   // the pose at the very end of the motion was asked, and is apart\n            next = maxFraction;', '            return out;')],
  'the pose at the very end of the motion is never evaluated: a touch exactly at fraction 1 is missed')
m('X04-advance-overshoots', SS, [('float next = t + pose.gap / (approach * length);', 'float next = t + pose.gap / (approach * length) * 1.5f;')],
  'every advance takes one and a half times the gap (the refinement has to find the contact again)')
m('X05-advance-halved', SS, [('float next = t + pose.gap / (approach * length);', 'float next = t + pose.gap / (approach * length) * 0.5f;')],
  'every advance takes half the gap: still safe, many more steps')
m('X06-advance-ignores-approach', SS, [('float next = t + pose.gap / (approach * length);', 'float next = t + pose.gap / length;')],
  'the advance forgets the cosine between the motion and the normal: safe, slower on every oblique approach')
m('X07-hit-only-when-inside', SS, [('        if (pose.gap <= tolerance) {\n            out.hit = true;\n            out.t = t;', '        if (pose.gap < 0.0f) {\n            out.hit = true;\n            out.t = t;')],
  'a hit needs the shapes to be inside each other, not within the tolerance of touching')
m('X08-hit-tolerance-hundredfold', SS, [('        if (pose.gap <= tolerance) {\n            out.hit = true;\n            out.t = t;', '        if (pose.gap <= tolerance * 100.0f) {\n            out.hit = true;\n            out.t = t;')],
  'a hit is within a hundred tolerances of touching')
m('X09-no-overshoot-refinement', SS, [('if (pose.gap < -tolerance && haveSafe) {\n            bisectBack', 'if (false) {\n            bisectBack')],
  'an advance that lands inside is not refined back (an oracle that overestimates tunnels)')
m('X10-refinement-without-step-back', SS, [('if (k % 2 == 0 && hiApproach > kGrazingCos) mid = hi + hiGap / (hiApproach * length);   // hiGap is negative: back along the motion', '')],
  'the refinement never steps back by the depth (it halves every time)')
m('X12-refinement-band-one-sided', SS, [('        if (!pose.found || !std::isfinite(pose.gap) || pose.gap > tolerance) {\n            // Apart', '        if (!pose.found || !std::isfinite(pose.gap) || pose.gap > 0.0f) {\n            // Apart')],
  'the refinement calls everything apart that is not inside: its band is [-tolerance, 0]')
m('X13-iteration-cap-silent', SS, [('        out.pose = safePose;\n        out.converged = false;\n    }\n    return out;\n}\n\n// ---- A segment', '        out.pose = safePose;\n        out.converged = true;\n    }\n    return out;\n}\n\n// ---- A segment')],
  'the iteration cap stops conservatively and does not say so')
m('X14-refinement-cap-silent', SS, [('    out.t = lo;\n    out.pose = loPose;\n    out.converged = false;', '    out.t = lo;\n    out.pose = loPose;\n    out.converged = true;')],
  'the refinement cap stops conservatively and does not say so')
m('X15-no-iteration-count', SS, [('        ++out.iterations;\n        const Pose pose = oracle(motion * t, (maxFraction - t) * length + tolerance);', '        const Pose pose = oracle(motion * t, (maxFraction - t) * length + tolerance);')],
  'the oracle evaluations are not counted')
m('X16-no-bisection-count', SS, [('        ++out.bisections;', '')],
  'the refinement steps are not counted')
m('X17-margin-is-the-tolerance', SS, [('const Pose pose = oracle(motion * t, (maxFraction - t) * length + tolerance);', 'const Pose pose = oracle(motion * t, tolerance);')],
  'the oracle is asked within the tolerance only, not the travel that is left')
m('X18-tolerance-has-no-scale', SS, [('return std::max(kToleranceFloor, 16.0f * FLT_EPSILON * largestCoordinate);', 'return kToleranceFloor;')],
  'the tolerance is an absolute 1e-4')
m('X19-tolerance-scale-one', SS, [('16.0f * FLT_EPSILON * largestCoordinate', '1.0f * FLT_EPSILON * largestCoordinate')],
  'the scale-aware term is one ulp of the largest coordinate, not sixteen')

# ---- ShapeSweep.cpp: the contact ------------------------------------------------------------------------------
m('X20-contact-ignores-gap', SS, [('    return SupportPoint(caster, delta, normal, tolerance) - normal * gap;', '    return SupportPoint(caster, delta, normal, tolerance);')],
  'the contact point is the support point, not moved onto the target by the gap')
m('X21-support-first-corner', SS, [('    return support / static_cast<float>(count);', '    return corners[0];')],
  'the support of a box is its first corner and not the centroid of the set that ties')
m('X22-support-wrong-side', SS, [('        return base - normal * caster.radius;', '        return base + normal * caster.radius;')],
  'a round shape\'s support point is on the far side of its radius')
m('X23-support-no-tie', SS, [('std::fabs(da - db) <= tolerance ? (a + b) * 0.5f : (da > db ? a : b);', '(da > db ? a : b);')],
  'a capsule lying along a face has one end for its support, not the middle')
m('X24-segment-contact-dropped', SS, [('    pose.contact = nearest.onSolid.point;\n    pose.hasContact = true;\n    return pose;\n}', '    return pose;\n}')],
  'a segment against a solid reports no point of its own, so the support formula is used')
m('X25-capsule-capsule-point-midway', SS, [('        pose.contact = point - normal * (penetration * 0.5f);\n        pose.hasContact = true;', '        pose.contact = point;\n        pose.hasContact = true;')],
  'the point on a capsule target is the manifold\'s midpoint between the two surfaces')

# ---- ShapeSweep.cpp: the oracles -----------------------------------------------------------------------------
m('X30-hull-uses-clipped-depth', SS, [('            pose.gap = -manifold.axisOverlap;\n            return pose;\n        }\n        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,\n                                [&](const glm::vec3& p) { return nearestOnHull(piece, p); });',
                                       '            pose.gap = -manifold.points[0].penetration;\n            return pose;\n        }\n        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,\n                                [&](const glm::vec3& p) { return nearestOnHull(piece, p); });')],
  'box against a hull piece takes its gap from the first clipped contact point, not the axis\' overlap')
m('X31-round-normal-flipped', SS, [('        pose.normal = normal;   // from the first (the cast shape) toward the second', '        pose.normal = -normal;   // from the first (the cast shape) toward the second')],
  'round against round: the normal points the wrong way')
m('X32-segment-ends-not-tried', SS, [('    for (const float s : {0.0f, 1.0f}) {\n        const SegmentNearest end = evaluate(s);', '    for (const float s : {0.5f, 0.5f}) {\n        const SegmentNearest end = evaluate(s);')],
  'the ends of a segment do not compete with what the search found')
m('X33-search-three-steps', SS, [('    for (int i = 0; i < 32; ++i) {\n        if (f1.distance <= f2.distance) {', '    for (int i = 0; i < 3; ++i) {\n        if (f1.distance <= f2.distance) {')],
  'the search along the segment stops after three narrowings')
m('X33b-search-none', SS, [('    for (int i = 0; i < 32; ++i) {\n        if (f1.distance <= f2.distance) {', '    for (int i = 0; i < 0; ++i) {\n        if (f1.distance <= f2.distance) {')],
  'the search along the segment is never run: only the two ends, the middle and the projection back onto the segment compete')
m('X34-no-polish', SS, [('for (int pass = 0; pass < 4 && !best.onSolid.inside; ++pass) {', 'for (int pass = 0; pass < 0 && !best.onSolid.inside; ++pass) {')],
  'the projection back onto the segment is not run: a capsule lying along a face has a normal a millimetre off it')
m('X35-inside-depth-forgotten', SS, [('pose.gap = -(radius + nearest.onSolid.exitDepth);', 'pose.gap = -radius;')],
  'a segment through the solid reports its radius as the depth, not the way out')
m('X36-box-never-inside', SS, [('    nearest.inside = local == clamped;', '    nearest.inside = false;')],
  'a point inside a box is taken to be on it')
m('X37-box-exit-wrong-axis', SS, [('        if (toFace.y < toFace[axis]) axis = 1;\n        if (toFace.z < toFace[axis]) axis = 2;\n        nearest.exitDirection', '        nearest.exitDirection')],
  'a point inside a box leaves through the x face whatever is nearer')
m('X38-box-box-normal-flipped', SS, [('            pose.found = true;\n            pose.normal = manifold.normal;\n            pose.gap = -manifold.axisOverlap;\n            return pose;\n        }\n        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,\n                                [&](const glm::vec3& p) { return nearestOnObb(target, p); });',
                                       '            pose.found = true;\n            pose.normal = -manifold.normal;\n            pose.gap = -manifold.axisOverlap;\n            return pose;\n        }\n        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,\n                                [&](const glm::vec3& p) { return nearestOnObb(target, p); });')],
  'box against box: the normal points from the target toward the shape instead of the other way')
m('X39-box-vs-capsule-not-flipped', SS, [('            if (pose.found) {\n                // The contact the oracle found is on the box', '            if (false) {\n                // The contact the oracle found is on the box')],
  'box against a capsule target: the segment-to-solid pose is not turned around')

# ---- ShapeSweep.cpp: terrain --------------------------------------------------------------------------------
m('X40-back-faces-hit', SS, [('    if (outcome.hit && !outcome.pose.front) outcome.hit = false;', '')],
  'a triangle is hit from behind')
m('X41-front-always', SS, [('        pose.front = along > 0.0f || distanceSquared <= kEpsilon;', '        pose.front = true;')],
  'the front-side test is always true')
m('X42-edge-contacts-kept', SS, [('        if (feature != nullptr && !candidate.pose.face && faceContactAt(*feature, candidate.t)) return;', '')],
  'an edge contact is not dropped where the shape has a face contact (flat ground leans at every seam)')
m('X43-farthest-pair-wins', SS, [('        if (!best.hit || candidate.t < best.t) best = candidate;', '        if (!best.hit || candidate.t > best.t) best = candidate;')],
  'the answer is the farthest terrain pair that was hit, not the nearest')
m('X44-first-pair-wins', SS, [('        if (!best.hit || candidate.t < best.t) best = candidate;', '        if (!best.hit) best = candidate;')],
  'the answer is the first terrain pair that was hit in the walk, not the nearest')
m('X45-no-pruning', SS, [('    const auto limit = [&]() { return best.hit ? std::min(maxFraction, best.t) : maxFraction; };', '    const auto limit = [&]() { return maxFraction; };')],
  'a terrain pair does not stop at the nearest hit found so far (a speed-up only)')
m('X46-no-vertex-half', SS, [('    if (caster.box) {\n        // The surface\'s vertices inside the swept footprint of the box, against the box.', '    if (false) {\n        // The surface\'s vertices inside the swept footprint of the box, against the box.')],
  'a box is swept by its corners only: a surface vertex passes through its underside')
m('X47-no-corner-half', SS, [('    if (caster.box) {\n        for (int corner = 0; corner < 8; ++corner) {\n            features[featureCount].point', '    if (caster.box) {\n        for (int corner = 0; corner < 0; ++corner) {\n            features[featureCount].point')],
  'a box is swept by its surface-vertex half only: the corners are not features')
m('X48-capsule-lower-end-only-upper', SS, [('        features[featureCount++] = {caster.endA, caster.radius};\n        const glm::vec3 along = caster.endB - caster.endA;\n        if (glm::dot(along, along) > kEpsilon) features[featureCount++] = {caster.endB, caster.radius};',
                                            '        features[featureCount++] = {caster.endB, caster.radius};')],
  'a capsule is swept by its second end sphere only')
m('X49-vertex-normal-flipped', SS, [('            pose.normal = box.axes * (outside / distance);', '            pose.normal = -(box.axes * (outside / distance));')],
  'a surface vertex against a box: the normal points the wrong way')
m('X50-corner-feature-with-radius', SS, [('            features[featureCount].radius = 0.0f;', '            features[featureCount].radius = 0.1f;')],
  'a box corner is a sphere of 0.1')

# ---- PhysicsQueries.cpp: the registry layer -------------------------------------------------------------------
m('Q01-bounds-not-swept', PQ, [('const glm::vec3 sweptMin = glm::min(probe.boundsMin, endMin) - glm::vec3(tolerance);\n        const glm::vec3 sweptMax = glm::max(probe.boundsMax, endMax) + glm::vec3(tolerance);',
                                'const glm::vec3 sweptMin = probe.boundsMin - glm::vec3(tolerance);\n        const glm::vec3 sweptMax = probe.boundsMax + glm::vec3(tolerance);')],
  'the reject uses the shape\'s bounds where it starts and not the region it sweeps')
m('Q02-resting-is-overlapping', PQ, [('overlap.depth > options.initialOverlapDepth', 'overlap.depth > 0.0f')],
  'any depth is an overlap: the resting band is ignored')
m('Q03-initial-overlap-always-reported', PQ, [('        if (!options.reportInitialOverlap) return false;\n', '')],
  'reportInitialOverlap = false does not skip the target')
m('Q04-initial-overlap-normal-flipped', PQ, [('        out.normal = overlap.normal;\n', '        out.normal = -overlap.normal;\n')],
  'a buried shape\'s normal points into the target')
m('Q05-initial-overlap-no-depth', PQ, [('        out.penetration = overlap.depth;\n', '')],
  'a buried shape reports no depth')
m('Q06-all-unsorted', PQ, [('        if (AscendingNaNLast(a.hit.fraction, b.hit.fraction)) return true;\n        if (AscendingNaNLast(b.hit.fraction, a.hit.fraction)) return false;\n        return a.order < b.order;', '        return a.order < b.order;')],
  'ShapeCastAll is in the walk\'s order and not the fractions\'')
m('Q07-all-tie-reversed', PQ, [('        if (AscendingNaNLast(b.hit.fraction, a.hit.fraction)) return false;\n        return a.order < b.order;', '        if (AscendingNaNLast(b.hit.fraction, a.hit.fraction)) return false;\n        return a.order > b.order;')],
  'equal fractions go to the collider the walk reached LAST')
m('Q08-max-hits-counts-offered', PQ, [('        if (options.accept != nullptr && !options.accept(options.acceptUser, candidate.hit)) continue;', '        if (options.accept != nullptr && !options.accept(options.acceptUser, candidate.hit)) { ++kept; continue; }')],
  'maxHits counts the candidates offered and not the ones accepted')
m('Q09-accept-ignored', PQ, [('        if (options.accept != nullptr && !options.accept(options.acceptUser, candidate.hit)) continue;\n', '')],
  'the accept hook is never asked')
m('Q10-hull-farthest-piece', PQ, [('if (pieceResult.hit && (!result.hit || pieceResult.t < result.t)) result = pieceResult;', 'if (pieceResult.hit && (!result.hit || pieceResult.t > result.t)) result = pieceResult;')],
  'a hull answers with its FARTHEST piece')
m('Q11-hull-first-piece-only', PQ, [('if (pieceResult.hit && (!result.hit || pieceResult.t < result.t)) result = pieceResult;', 'if (pieceResult.hit) { result = pieceResult; break; }')],
  'a hull answers with the first piece that is hit, not the nearest')
m('Q12-terrain-normal-not-turned', PQ, [('            result.normal = target.fieldAxes * local_result.normal;', '            result.normal = local_result.normal;')],
  'terrain\'s normal is left in the grid\'s own space')
m('Q13-terrain-point-unscaled', PQ, [('target.fieldAxes * (local_result.point * target.fieldScale)', 'target.fieldAxes * local_result.point')],
  'terrain\'s point is taken out of the grid\'s space without its scale')
m('Q14-terrain-tolerance-unscaled', PQ, [('*target.field, tolerance * inverseScale);', '*target.field, tolerance);')],
  'terrain is swept with the tolerance in world metres inside a grid that is scaled')
m('Q15-trigger-unflagged', PQ, [('    out.isTrigger = target.isTrigger;\n', '')],
  'a trigger target is not flagged')
m('Q16-distance-is-fraction', PQ, [('    out.distance = result.t * length;', '    out.distance = result.t;')],
  'the distance is the fraction')
m('Q17-zero-motion-allowed', PQ, [('if (!(length >= 1e-8f) || !std::isfinite(length)) return;', 'if (!std::isfinite(length)) return;')],
  'a motion of no length is cast')
m('Q18-not-placeable-cast', PQ, [('        const size_t index = order++;\n        if (!target.placeable) return;\n        Candidate candidate;', '        const size_t index = order++;\n        Candidate candidate;')],
  'a collider that cannot be placed is a target')
m('Q19-flattened-hull-cast', PQ, [('        if (!target.hull || !target.hullUsable) return false;\n        // One hit for the whole decomposition', '        if (!target.hull) return false;\n        // One hit for the whole decomposition')],
  'a hull flattened to nothing is a target')
m('Q20-nonfinite-shape-cast', PQ, [('    Probe probe;\n    if (!makeProbe(shape, probe)) return;\n    // Raycast\'s degenerate rule', '    Probe probe;\n    makeProbe(shape, probe);\n    // Raycast\'s degenerate rule')],
  'a shape that cannot be asked about is cast anyway')
m('Q21-single-cast-not-nearest', PQ, [('    ShapeCastAll(registry, shape, motion, filter, options, hits, 1);\n    return hits.empty() ? ShapeCastHit{} : hits.front();', '    ShapeCastAll(registry, shape, motion, filter, options, hits);\n    return hits.empty() ? ShapeCastHit{} : hits.back();')],
  'ShapeCast answers with the FARTHEST hit')
m('Q22-sphere-segment', PQ, [('const glm::vec3 half = target.axes[1] * (target.kind == QueryShape::Kind::Capsule ? target.halfSegment : 0.0f);\n        result = ShapeSweep::SweepRound', 'const glm::vec3 half = glm::vec3(0.0f);\n        result = ShapeSweep::SweepRound')],
  'a capsule target is swept as a sphere')
m('Q23-probe-bounds-not-grown', PQ, [('        const glm::vec3 targetMin = target.centre - target.bounds;\n        const glm::vec3 targetMax = target.centre + target.bounds;\n        if (!(sweptMax.x >= targetMin.x', '        const glm::vec3 targetMin = target.centre;\n        const glm::vec3 targetMax = target.centre;\n        if (!(sweptMax.x >= targetMin.x')],
  'the target\'s bounds are a point')
m('Q24-converged-dropped', PQ, [('    out.converged = result.converged;\n    out.iterations = result.iterations;', '    out.iterations = result.iterations;')],
  'a cast that stopped at a cap does not say so')
m('Q25-iterations-dropped', PQ, [('    out.converged = result.converged;\n    out.iterations = result.iterations;', '    out.converged = result.converged;')],
  'a hit does not report its iterations')

# ---- ScriptEngine.cpp: the ABI glue ------------------------------------------------------------------------------
SA = ['test_scriptabi']
m('S01-skip-flag-inverted', SE, [('options.reportInitialOverlap = (flags & SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP) == 0u;', 'options.reportInitialOverlap = (flags & SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP) != 0u;')],
  'SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP does the opposite', SA)
m('S02-entity-token-zero', SE, [('    outHit->entity = ScriptEngine::TokenOf(*registry, hit.entity);', '    outHit->entity = 0;')],
  'the hit names no entity', SA)
m('S03-fraction-is-distance', SE, [('    outHit->fraction = hit.fraction;', '    outHit->fraction = hit.distance;')],
  'the fraction is the distance', SA)
m('S04-normal-y-is-x', SE, [('outHit->normal[1] = hit.normal.y;', 'outHit->normal[1] = hit.normal.x;')],
  'the normal\'s y is its x', SA)
m('S05-trigger-flag-lost', SE, [('(hit.isTrigger ? SUPERSONIC_SHAPE_HIT_TRIGGER : 0u)', '0u')],
  'a trigger is not flagged', SA)
m('S06-overlap-flag-lost', SE, [('(hit.startsOverlapping ? SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING : 0u)', '0u')],
  'an initial overlap is not flagged', SA)
m('S07-converged-flag-inverted', SE, [('(hit.converged ? 0u : SUPERSONIC_SHAPE_HIT_NOT_CONVERGED)', '(hit.converged ? SUPERSONIC_SHAPE_HIT_NOT_CONVERGED : 0u)')],
  'every converged hit says it did not', SA)
m('S08-penetration-dropped', SE, [('    outHit->penetration = hit.penetration;', '    outHit->penetration = 0.0f;')],
  'a buried shape reports no depth', SA)
m('S09-null-out-allowed', SE, [('if (!registry || !shape || !motion || !outHit) return 0;', 'if (!registry || !shape || !motion) return 0;')],
  'a null output pointer is written through', SA)
m('S10-capsule-as-sphere', SE, [('        out = PhysicsShape::MakeCapsule(centre, orientation, shape.radius, shape.height);\n        return true;', '        out = PhysicsShape::MakeSphere(centre, shape.radius);\n        return true;')],
  'a capsule from a script is cast as a sphere', SA)
m('S11-ignore-dropped', SE, [('scriptFilter(*registry, ignoreEntity, layerMask, flags), options);', 'scriptFilter(*registry, 0, layerMask, flags), options);')],
  'the ignored token is not ignored', SA)
m('S12-mask-dropped', SE, [('scriptFilter(*registry, ignoreEntity, layerMask, flags), options);', 'scriptFilter(*registry, ignoreEntity, SUPERSONIC_LAYERS_ALL, flags), options);')],
  'the layer mask is not applied', SA)

# ---- Heightfield.cpp: the iteration ranges -----------------------------------------------------------------------
HF = ['test_heightfield', 'test_shapecast']
m('H01-cell-range-ceil', 'Heightfield.cpp', [('outMinX = clampedIndex(std::floor(low.x), 0, lastCellX);', 'outMinX = clampedIndex(std::ceil(low.x), 0, lastCellX);')],
  'the first cell of the range is rounded up: a box inside a cell loses it', HF)
m('H02-cell-range-high-short', 'Heightfield.cpp', [('outMaxZ = clampedIndex(std::floor(high.y), 0, lastCellZ);', 'outMaxZ = clampedIndex(std::floor(high.y) - 1.0f, 0, lastCellZ);')],
  'the last row of cells is left out', HF)
m('H03-vertex-range-floor', 'Heightfield.cpp', [('outMinX = clampedIndex(std::ceil(low.x), 0, lastVertexX + 1);', 'outMinX = clampedIndex(std::floor(low.x), 0, lastVertexX + 1);')],
  'a vertex just outside the box on the low side is visited', HF)
m('H04-vertex-range-empty-allowed', 'Heightfield.cpp', [('    return outMinX <= outMaxX && outMinZ <= outMaxZ;', '    return true;')],
  'a box holding no vertex still visits a row', HF)
m('H05-off-grid-box-clamped', 'Heightfield.cpp', [('    if (std::floor(high.x) < 0.0f || std::floor(low.x) > static_cast<float>(lastCellX) ||\n        std::floor(high.y) < 0.0f || std::floor(low.y) > static_cast<float>(lastCellZ)) {\n        return false;\n    }', '')],
  'a box wholly beside the grid is clamped onto its edge cells', HF)
m('H06-nan-box-visits', 'Heightfield.cpp', [('    if (!(std::isfinite(low.x) && std::isfinite(low.y) && std::isfinite(high.x) && std::isfinite(high.y))) return false;\n\n    const int lastCellX', '\n    const int lastCellX')],
  'a NaN edge reaches the integer conversion', HF)

# ---- CollisionSAT.cpp, CollisionHull.cpp: axisOverlap -------------------------------------------------------------
AX = ['test_shapecast']
m('A01-axis-overlap-unset-box', 'CollisionSAT.cpp', [('    manifold.axisOverlap = best.overlap;\n', '')],
  'CollideObbObb leaves axisOverlap at 0', AX)
m('A02-axis-overlap-unset-hull', 'CollisionHull.cpp', [('    manifold.axisOverlap = best.overlap;\n', '')],
  'CollideHullHull leaves axisOverlap at 0', AX)
m('A03-axis-overlap-is-the-score', 'CollisionSAT.cpp', [('    manifold.axisOverlap = best.overlap;\n', '    manifold.axisOverlap = best.score;\n')],
  'CollideObbObb reports the handicapped score the contest used and not the overlap measured', AX)
m('A04-axis-overlap-is-point-depth', 'CollisionHull.cpp', [('    manifold.axisOverlap = best.overlap;\n    manifold.speculative = best.overlap < 0.0f;', '    manifold.speculative = best.overlap < 0.0f;')],
  'CollideHullHull leaves axisOverlap for the clipped depth to stand in for (it is set after the clip, from the first point)', AX)

# ---- The red run, again, for the cases written after the code ------------------------------------------------------
# The first red run (the whole suite against a stub with the final signatures) is in the evidence folder. These put the SAME stubs back, one
# translation unit at a time, under the final tests: the cases that were written after the implementation are shown to FAIL on an assertion.
def _between(path, start, end):
    text = open(SRC + path).read()
    a = text.index(start)
    b = text.index(end, a)
    return text[a:b]

_castAll = _between(PQ, 'void PhysicsSystem::ShapeCastAll(', '// ---- IsGrounded')
m('R01-stub-shape-sweep', SS, [(_between(SS, 'Result SweepObb(', '// ---- Terrain, in the solver\'s model'), 'Result SweepObb(const Caster&, const glm::vec3&, const CollisionSAT::Obb&, float, float) { return Result{}; }\nResult SweepRound(const Caster&, const glm::vec3&, const glm::vec3&, const glm::vec3&, float, float, float) { return Result{}; }\nResult SweepHullPiece(const Caster&, const glm::vec3&, const CollisionHull::Instance&, float, float) { return Result{}; }\nResult SweepOracle(const Caster&, const glm::vec3&, OracleFunction, void*, float, float) { return Result{}; }\n\n')],
  'every pair sweep (box, round, hull piece, the caller\'s oracle) answers no hit: the stub of the first red run, under the final tests')
m('R02-stub-terrain-sweep', SS, [('    Result none;\n    if (!field.valid()) return none;\n    const float length = glm::length(motion);\n\n    // The features the solver collides', '    Result none;\n    return none;\n    const float length = glm::length(motion);\n\n    // The features the solver collides')],
  'the terrain sweep answers no hit')
m('R03-stub-registry-cast', PQ, [(_castAll, 'void PhysicsSystem::ShapeCastAll(entt::registry&, const PhysicsShape&, const glm::vec3&, const QueryFilter&, const ShapeCastOptions&, std::vector<ShapeCastHit>&, size_t) {}\n\nShapeCastHit PhysicsSystem::ShapeCast(entt::registry&, const PhysicsShape&, const glm::vec3&, const QueryFilter&, const ShapeCastOptions&) { return ShapeCastHit{}; }\n\n')],
  'ShapeCast and ShapeCastAll find nothing: the registry stub of the first red run')
m('R04-stub-script-glue', SE, [('    if (!registry || !shape || !motion || !outHit) return 0;', '    return 0;')],
  'scriptShapeCast answers 0 for everything', ['test_scriptabi'])
m('R05-stub-cell-range', 'Heightfield.cpp', [('bool Heightfield::CellRange(const glm::vec3& localMin, const glm::vec3& localMax,\n                            int& outMinX, int& outMaxX, int& outMinZ, int& outMaxZ) const {\n    if (!valid()) return false;', 'bool Heightfield::CellRange(const glm::vec3& localMin, const glm::vec3& localMax,\n                            int& outMinX, int& outMaxX, int& outMinZ, int& outMaxZ) const {\n    return false;\n    if (!valid()) return false;')],
  'ForEachTriangle visits nothing', ['test_heightfield', 'test_shapecast'])
m('R06-stub-vertex-range', 'Heightfield.cpp', [('bool Heightfield::VertexRange(const glm::vec3& localMin, const glm::vec3& localMax,\n                              int& outMinX, int& outMaxX, int& outMinZ, int& outMaxZ) const {\n    if (!valid()) return false;', 'bool Heightfield::VertexRange(const glm::vec3& localMin, const glm::vec3& localMax,\n                              int& outMinX, int& outMaxX, int& outMinZ, int& outMaxZ) const {\n    return false;\n    if (!valid()) return false;')],
  'ForEachVertex visits nothing', ['test_heightfield', 'test_shapecast'])

if __name__ == '__main__':
    bad = 0
    for mut in M:
        path = SRC + mut['file']
        text = open(path).read()
        for old, new in mut['edits']:
            n = text.count(old)
            if n != 1:
                print(f"{mut['name']}: edit matches {n} times: {old[:70]!r}")
                bad += 1
    print(len(M), 'mutants,', bad, 'edits that do not match exactly once')
    if '--check' not in sys.argv:
        json.dump(M, open(sys.argv[1], 'w'), indent=1)
