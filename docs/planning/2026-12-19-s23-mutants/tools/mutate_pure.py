"""The rules' mutants of S23 (m01 to m44): one deliberate defect at a time in a scratch worktree, `test_camera` as the oracle.

Run:   python3 mutate_pure.py [--check] [--patches DIR] [mutant id ...]

  W        the scratch worktree: a detached checkout of the tip under test, with a Release build tree `build/` configured
           `-DSUPERSONIC_WERROR=ON` in which `ninja test_camera` has been run once. The cloud's was /tmp/w4-mut-s23.
  OUT      the logs (outside git): /home/user/w4-evidence/S23/mutants-review
  --check  only counts each pattern in the tree (every one must occur exactly once) and builds nothing
  --patches DIR  where the patch of each mutant is written (the repository's `patches/` beside the README)

A mutant is KILLED when test_camera prints a failing check or exits non-zero, SURVIVED when it passes, and BUILD FAILED when it does not
compile under -Werror (it is then made again in a form that does). The patches are made with `git diff` against the checkout, so they apply
to the tip they were made at with `git apply`, and to a later one that has not touched those lines.
"""
import subprocess, sys, re, os, json

W = '/tmp/w4-mut-s23'
OUT = '/home/user/w4-evidence/S23/mutants-review'

PM = 'src/editor/PlacementMath.cpp'
EC = 'src/editor/EditorCamera.cpp'
PC = 'src/editor/PlacementCommands.cpp'

M = [
    # ---- the pass's first twenty, as they read at the tip of the review pass ----------------------------------------------------
    ('m01-snap-half-up', PM, 'const float snapped = std::round(quotient) * step;',
     'const float snapped = std::floor(quotient + 0.5f) * step;',
     'SnapValue rounds halves toward +infinity instead of away from zero (-0.5 -> 0, not -1)'),
    ('m02-snap-every-axis', PM, 'if (std::fabs(to[axis] - from[axis]) > worldThreshold * rowScale) {',
     'if (std::fabs(to[axis] - from[axis]) >= 0.0f * worldThreshold * rowScale) {',
     'SnapMovedAxes rounds every axis, moved or not (grabbing one handle moves the object on the others; a click jumps it)'),
    ('m03-snap-ignores-frame', PM, 'const bool identity = frame == glm::mat4(1.0f);', 'const bool identity = true;',
     'SnapMovedAxes ignores the parent frame: Local snapping lands on the world lattice, not the numbers the inspector shows'),
    ('m04-translate-relative-snap', PM, 'case GizmoKind::Translate: return 0.0f;', 'case GizmoKind::Translate: return settings.step.x;',
     "RelativeSnap hands ImGuizmo a translate step: its cumulative snap lands an object at 0.37 on 1.37"),
    ('m05-ctrl-never-inverts-off', PM, 'return settings.enabled != ctrlHeld;', 'return settings.enabled && !ctrlHeld;',
     'SnapActive: Ctrl does not turn snapping ON while the toolbar has it off'),
    ('m06-pivot-local-centre', PM,
     'const glm::vec3 centre = glm::vec3(entityWorld * glm::vec4((localBoundsMin + localBoundsMax) * 0.5f, 1.0f));',
     'const glm::vec3 centre = (localBoundsMin + localBoundsMax) * 0.5f;',
     'PivotPoint Center is the local centre, not its world image (the gizmo is drawn at the wrong place for any entity that is moved, turned or scaled)'),
    ('m07-gizmo-delta-order', PM, 'const glm::mat4 moved = gizmoAfter * glm::inverse(gizmoBefore) * entityWorld;',
     'const glm::mat4 moved = glm::inverse(gizmoBefore) * gizmoAfter * entityWorld;',
     'ApplyGizmoDelta composes the delta on the wrong side: a turn about a pivot is a turn about the world origin'),
    ('m08-axis-mask-wrong-axis', PM, 'if (along >= kPlaneViewCos) mask[axis] = true;', 'if (along >= kPlaneViewCos) mask[(axis + 1) % 3] = true;',
     'GizmoAxisMask hides the next axis along, not the one that points into the screen (the 2D gizmo shows the wrong handles)'),
    ('m09-grid-z-sign', PM, 'const float z = (camera.front.z < 0.0f ? 1.0f : -1.0f) * kGridZOffset;', 'const float z = 1.0f * kGridZOffset;',
     'EmitXYGrid puts the lines behind the plane in the Back view (a tile at z = 0 hides them)'),
    ('m10-grid-axis-colours', PM,
     'const glm::vec4& colour = index == 0 ? yAxis : (index % 10 == 0 ? major : minor);\n        shapes.AddLine(glm::vec3(x, fromY, z)',
     'const glm::vec4& colour = index == 0 ? xAxis : (index % 10 == 0 ? major : minor);\n        shapes.AddLine(glm::vec3(x, fromY, z)',
     'EmitXYGrid colours the x = 0 line as the X axis (red where green is meant)'),
    ('m11-drop-ignores-plane-view', PM, 'if (IsPlaneView2D(camera)) {\n        // The author is in one plane', 'if (false) {\n        // The author is in one plane',
     'ChooseDropPoint lets a collider or sprite bounds decide a drop in the 2D view (a tile lands at z = 0.5)'),
    ('m12-snapdrop-snaps-surface-axis', PM, 'if (std::fabs(surfaceNormal[axis]) >= 0.9f) continue;', 'if (std::fabs(surfaceNormal[axis]) >= 2.0f) continue;',
     'SnapDrop rounds the axis the surface lies across too (a thing dropped on a floor at 0.3 sinks to 0)'),
    ('m13-orbit-yaw-sign', EC, 'const float newYaw = yaw + deltaYaw;', 'const float newYaw = yaw - deltaYaw;',
     'Orbit turns the other way from the look (a drag to the right swings the scene the wrong way)'),
    ('m14-orbit-pole', EC, 'std::clamp(pitch + deltaPitch, -kPolePitch, kPolePitch)', 'std::clamp(pitch + deltaPitch, -90.0f, 90.0f)',
     'Orbit pitch is allowed to 90: updateCameraVectors has no right vector there (NaN view)'),
    ('m15-dolly-sign', EC, 'return from - to;', 'return to - from;', 'DollyOffset: a wheel up dollies away'),
    ('m16-fly-speed-unclamped', EC, 'return std::clamp(current * std::pow(kFlySpeedPerNotch, scroll), kMinFlySpeed, kMaxFlySpeed);',
     'return current * std::pow(kFlySpeedPerNotch, scroll);', 'FlySpeedAfterScroll has no floor or ceiling (a long scroll stalls or runs away)'),
    ('m17-ortho-keys-without-latch', EC, 'return rightHeld && looking;', 'return rightHeld && (looking || rightHeld);',
     'OrthoKeyPan pans on the button alone, before the drag latch (the W conflict is back for a frame)'),
    ('m18-drop-to-ground-up', PC, 'if (!(delta < -1e-6f)) return false;', 'if (!(std::fabs(delta) > 1e-6f)) return false;',
     'DropToGround also lifts a thing that is below the surface'),
    ('m19-scene-bounds-inactive', PC, 'if (!Activation::IsActive(registry, entity)) continue;', '',
     'SceneBounds counts entities that are switched off (frame-all frames a thing nobody can see)'),
    ('m20-no-move-guard', PM, 'if (gizmoAfter == gizmoBefore) return entityWorld;', '',
     'ApplyGizmoDelta loses the "gizmo did not move" guard (a click on a Center-pivot handle is an ulp-sized edit)'),

    # ---- the review pass's: one or two for each fix -----------------------------------------------------------------------------
    ('m21-snapvalue-quotient-unguarded', PM, '    if (!std::isfinite(quotient)) return value;\n', '',
     'SnapValue lets value / step overflow: 3e38 on a step of 0.5 comes back as an infinity (the overflow fix, first half)'),
    ('m22-snapvalue-product-unguarded', PM, 'return std::isfinite(snapped) ? snapped : value;', 'return snapped;',
     'SnapValue lets the product overflow: FLT_MAX on a step of 1e30 comes back as an infinity (the overflow fix, second half)'),
    ('m23-moved-threshold-floor-only', PM,
     'const float worldThreshold = std::max(kMovedFloor, kMovedSpacings * std::numeric_limits<float>::epsilon() * magnitude);',
     'const float worldThreshold = kMovedFloor + 0.0f * magnitude;',
     'the moved test is a fixed 1e-5 of a metre again: a matrix round trip far from the origin reads as a drag on an axis nobody touched'),
    ('m24-moved-threshold-far-too-wide', PM, 'constexpr float kMovedSpacings = 8.0f;', 'constexpr float kMovedSpacings = 8.0e6f;',
     'the moved test scales with the coordinates a million times too much: a real drag far from the origin is "no move" and the object is left off the lattice'),
    ('m25-moved-row-scale-dropped', PM,
     'identity ? 1.0f : glm::length(glm::vec3(toLocalLinear[0][axis], toLocalLinear[1][axis], toLocalLinear[2][axis]));',
     '1.0f + 0.0f * glm::length(glm::vec3(toLocalLinear[0][axis], toLocalLinear[1][axis], toLocalLinear[2][axis]));',
     'the world noise floor is not handed to a scaled parent in its own units: a parent scaled 1000 times reads a 1 cm drag as noise (or noise as a drag)'),
    ('m26-grid-index-guard-removed', PM, 'if (!(std::fabs(loX / stepX) <= kMaxLatticeIndex &&', 'if (false && !(std::fabs(loX / stepX) <= kMaxLatticeIndex &&',
     'EmitXYGrid casts a lattice index no integer holds (a camera at 1e19 draws stray lines through an undefined conversion)'),
    ('m27-dolly-depth-no-distance-fallback', EC, 'if (distance >= kMinDollyDepth) return std::min(distance, kMaxDollyDepth);',
     'if (distance >= kMinDollyDepth) return kDollyDepthWhenUnknown;',
     'DollyDepth answers "10 metres" as soon as the pivot is behind the eye, instead of how far it is (a selection flown past dollies a fixed amount)'),
    ('m28-dolly-depth-floor-again', EC, 'if (ahead >= kMinDollyDepth) return std::min(ahead, kMaxDollyDepth);',
     'return std::clamp(ahead, kMinDollyDepth, kMaxDollyDepth);',
     'DollyDepth floors a pivot that is not ahead at 5 cm (a wheel notch moves the eye 6 mm and a pan 7 mm)'),
    ('m29-frame-limit-removed', EC, 'constexpr float kMaxFrameCoordinate = 1.0e7f;', 'constexpr float kMaxFrameCoordinate = 3.0e38f;',
     'a box with coordinates of 1e20 is framed: the half diagonal overflows, the eye and the far plane go infinite and the projection is NaN'),
    ('m30-far-plane-grows-only', EC, 'framing.farPlane = std::max(kBaseFarPlane, (distance + radius) * kFarPlaneMargin);',
     'framing.farPlane = std::max(camera.farPlane, (distance + radius) * kFarPlaneMargin);',
     'a frame never brings the far plane back: one stray entity at a million metres leaves the cluster slices and the shadow far there for good'),
    ('m31-orbit-starts-on-the-level', EC,
     'return altHeld && leftPressedThisFrame && viewportHovered && !rightOwnsPointer && !panning && !middleHeld && !orthographic;',
     'return altHeld && (leftPressedThisFrame || true) && viewportHovered && !rightOwnsPointer && !panning && !middleHeld && !orthographic;',
     'the orbit starts whenever Alt and the left button are both down over the viewport: Alt touched in the middle of a gizmo drag turns the camera under it'),
    ('m32-press-edge-is-level', EC, 'const bool pressed = held && !wasHeld;', 'const bool pressed = held;',
     'PressEdge reports a held button as a press on every frame'),
    ('m33-axis-mask-ignores-local-axes', PM, '        if (localAxes) {\n', '        if (false && localAxes) {\n',
     'GizmoAxisMask always reads the world axes: an entity turned 90 degrees about Y has the handle in the picture hidden and the one into the screen left'),
    ('m34-snap-gate-open-on-press', PM, '        m_pressY = pointerY;\n        return false;', '        m_pressY = pointerY;\n        return true;',
     'DragSnapGate lets the snap through on the press frame: a bare click on a scale handle under a step of 0.3 resizes the entity to 0.9'),
    ('m35-snap-gate-unlatched', PM,
     'if (!m_moved && std::isfinite(pointerX) && std::isfinite(pointerY) && (pointerX != m_pressX || pointerY != m_pressY)) m_moved = true;\n    return m_moved;',
     'if (std::isfinite(pointerX) && std::isfinite(pointerY)) m_moved = (pointerX != m_pressX || pointerY != m_pressY);\n    return m_moved;',
     'DragSnapGate closes again when the pointer returns to where it was pressed (the snap blinks off in the middle of a drag)'),
    ('m36-scene-keys-always', PM, 'return viewportHovered || viewportFocused;', 'return viewportHovered || viewportFocused || true;',
     'Home and End act on the scene wherever the keyboard focus is (the hierarchy\'s first and last rows frame the world)'),
    ('m37-drop-far-cap-removed', PM, 'if (RayPlane(ray.origin, direction, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t) && t <= farLimit) {',
     'if (RayPlane(ray.origin, direction, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t) && t <= farLimit + 1.0e30f) {',
     'a drop near the horizon lands on the ground a hundred kilometres away, past the far plane'),
    ('m38-side-view-plane-removed', PM, 'if (camera.isOrthographic() && std::isfinite(camera.front.x) && std::fabs(camera.front.x) >= kPlaneViewCos) {',
     'if (false && camera.isOrthographic() && std::isfinite(camera.front.x) && std::fabs(camera.front.x) >= kPlaneViewCos) {',
     'a Left or Right view drops on "six ahead", a depth that is wherever the orthographic eye stands'),
    ('m39-drop-hits-from-inside', PC, '        filter.hitFromInside = false;\n        const PhysicsSystem::RayHit hit',
     '        filter.hitFromInside = true;\n        const PhysicsSystem::RayHit hit',
     'an eye inside a room\'s collider drops every asset on the camera itself (distance 0)'),
    ('m40-drop-to-ground-own-colliders-are-ground', PC, '        if (TransformSystem::IsDescendantOf(registry, hit.entity, entity)) continue;\n', '',
     'DropToGround rests on its own children\'s colliders: the root stops on a foot that hangs below it, and every further End sinks it'),
    ('m41-drop-to-ground-counts-switched-off-children', PC, '        if (off) continue;\n', '        if (off && false) continue;\n',
     'DropToGround measures a switched-off child that nobody sees (a hidden thing 100 metres down holds the whole group up)'),
    ('m42-drop-to-ground-root-box-only', PC, '        if (!TransformSystem::IsDescendantOf(registry, member, entity)) continue;\n',
     '        if (member != entity) continue;\n',
     'DropToGround reads only the entity\'s own box: a group of drawn children has "no bounds" and End does nothing'),
    ('m43-scene-bounds-counts-hidden', PC, '                if (renderable == nullptr || !renderable->isVisible) continue;\n',
     '                if (renderable == nullptr) continue;\n', 'SceneBounds frames a hidden mesh (a view fitted to nothing that is drawn)'),
    ('m44-scene-bounds-no-fallback', PC, 'for (const bool drawnOnly : {true, false}) {', 'for (const bool drawnOnly : {true}) {',
     'a scene of nothing but colliders has "nothing to frame" and Home does nothing'),
]


def main():
    args = sys.argv[1:]
    check_only = '--check' in args
    patches = None
    if '--patches' in args:
        i = args.index('--patches')
        patches = args[i + 1]
        del args[i:i + 2]
    only = [a for a in args if not a.startswith('--')]
    os.makedirs(OUT, exist_ok=True)
    if patches:
        os.makedirs(patches, exist_ok=True)
    res = []
    for mid, f, old, new, desc in M:
        if only and mid not in only:
            continue
        p = os.path.join(W, f)
        src = open(p).read()
        n = src.count(old)
        if check_only:
            print(mid, 'pattern count', n, flush=True)
            res.append((mid, 'COUNT %d' % n, desc))
            continue
        if n != 1:
            res.append((mid, 'NOT APPLIED (pattern count %d)' % n, desc))
            print(mid, res[-1][1], flush=True)
            continue
        open(p, 'w').write(src.replace(old, new, 1))
        diff = subprocess.run(['git', 'diff', '--', f], cwd=W, capture_output=True, text=True).stdout
        open(os.path.join(OUT, mid + '.patch'), 'w').write(diff)
        if patches:
            open(os.path.join(patches, mid + '.patch'), 'w').write(diff)
        b = subprocess.run(['ninja', '-j2', 'test_camera'], cwd=W + '/build', capture_output=True, text=True)
        if b.returncode != 0:
            verdict = 'BUILD FAILED'
            log = b.stdout[-2500:] + b.stderr[-2500:]
        else:
            r = subprocess.run([W + '/build/tests/test_camera'], cwd=W, capture_output=True, text=True, timeout=900)
            log = r.stdout + r.stderr
            m = re.search(r'(\d+) checks, (\d+) failures', log)
            if r.returncode != 0 or not m or m.group(2) != '0':
                first = re.search(r'FAIL[^\n]*', log)
                verdict = 'KILLED (%s; %s)' % (m.group(0) if m else 'exit %d' % r.returncode, first.group(0).strip() if first else '-')
            else:
                verdict = 'SURVIVED (%s)' % m.group(0)
        open(os.path.join(OUT, mid + '.log'), 'w').write(log)
        open(p, 'w').write(src)
        res.append((mid, verdict, desc))
        print(mid, verdict, flush=True)
    if not check_only:
        json.dump(res, open(OUT + '/results.json', 'w'), indent=1)


main()
