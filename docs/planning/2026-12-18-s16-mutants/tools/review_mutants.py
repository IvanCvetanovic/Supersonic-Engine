#!/usr/bin/env python3
"""S16 review pass (wave3/a): hand mutants of the fixes and a statement sweep of the functions the pass touched.

Run from anywhere; ROOT is a scratch worktree of the review pass's tip (detached, its own Release build with SUPERSONIC_WERROR off so that a
mutant that leaves a variable unused still builds), and `git checkout -- .` puts it back after every mutant.  The paths are the cloud box's.

    python3 review_mutants.py hand            # the hand mutants (R01 ...), a patch for each under OUT/patches
    python3 review_mutants.py fields          # the codec writer's rule swapped for `safe` one field at a time (a patch for each is not kept: they are one line)
    python3 review_mutants.py sweep NAME ...  # one statement deleted at a time from the named functions (see FUNCS)

A mutant is CAUGHT when a suite fails on it; the first ring is the suite that owns the code, the second the other six.
"""
import json
import os
import re
import subprocess
import sys

ROOT = '/tmp/w3-mut-s16r'
OUT = '/home/user/w3a/docs/planning/2026-12-18-s16-mutants'
EVID = '/home/user/w3-evidence/S16/review'
os.makedirs(OUT + '/patches', exist_ok=True)
os.makedirs(EVID, exist_ok=True)

ALL_TARGETS = ['test_camera2d', 'test_camerarig', 'test_scriptabi', 'test_scripts', 'test_simdriver', 'test_serialize', 'test_undo', 'GameScripts']
ALL_SUITES = ['test_camera2d', 'test_camerarig', 'test_scriptabi', 'test_scripts', 'test_simdriver', 'test_serialize', 'test_undo']


def sh(cmd, cwd=ROOT, timeout=3600):
    return subprocess.run(cmd, shell=True, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def run_suites(suites):
    failed = []
    first = ''
    for suite in suites:
        r = sh(f'ctest --test-dir build -R "^{suite}$" --timeout 300 --output-on-failure', timeout=900)
        if r.returncode != 0:
            failed.append(suite)
            if not first:
                lines = [l for l in (r.stdout + r.stderr).split('\n') if 'FAIL' in l or 'failure' in l or 'CHECK' in l]
                first = ' | '.join(lines[:2])
    return failed, first


def judge(owner_suites, owner_targets):
    """Build and run the owner's suites; when they pass, build and run all of them. -> (verdict, details)"""
    b = sh('ninja -C build -j2 ' + ' '.join(owner_targets))
    if b.returncode != 0:
        return 'DOES-NOT-BUILD', (b.stdout + b.stderr)[-300:]
    failed, first = run_suites(owner_suites)
    if failed:
        return 'CAUGHT ' + ','.join(failed), first
    b = sh('ninja -C build -j2 ' + ' '.join(ALL_TARGETS))
    if b.returncode != 0:
        return 'DOES-NOT-BUILD (second ring)', (b.stdout + b.stderr)[-300:]
    failed, first = run_suites([s for s in ALL_SUITES if s not in owner_suites])
    if failed:
        return 'CAUGHT (second ring) ' + ','.join(failed), first
    return 'SURVIVED', ''


# (id, what it breaks, file, old text, new text, owner suites)
HAND = [
    ('R01', 'F3: a cut (and the first tick) does not clear the interpolated camera\'s `captured`: the frames after it are drawn as a slide', 'src/core/CameraFollow.cpp',
     '            if (auto* interpolated = registry.try_get<InterpolatedCameraComponent>(entity)) interpolated->captured = false;\n', '',
     ['test_camera2d']),
    ('R02', 'F3: the interpolated camera is told to capture (captured = true) instead of to forget', 'src/core/CameraFollow.cpp',
     'interpolated->captured = false;', 'interpolated->captured = true;', ['test_camera2d']),
    ('R03', 'F6: SetTarget never forgets the last target\'s place', 'src/core/CameraFollow.cpp',
     '    if (id != follow->target.id) follow->hasLastTarget = false;\n', '', ['test_camera2d']),
    ('R04', 'F6: SetTarget forgets the place even when the same target is named again (a velocity is lost every pass)', 'src/core/CameraFollow.cpp',
     '    if (id != follow->target.id) follow->hasLastTarget = false;\n', '    follow->hasLastTarget = false;\n', ['test_camera2d']),
    ('R05', 'F6: SetTarget forgets only when the new target is set, not when it is cleared', 'src/core/CameraFollow.cpp',
     '    if (id != follow->target.id) follow->hasLastTarget = false;\n', '    if (id != follow->target.id && id != EntityIds::kNone) follow->hasLastTarget = false;\n', ['test_camera2d']),
    ('R06', 'F4: DeadZoneCentre is the camera\'s position (the look-ahead is ignored)', 'src/core/CameraRigOverlay.cpp',
     '    return glm::vec2(cameraPosition.x - (std::isfinite(lookAhead.x) ? lookAhead.x : 0.0f),\n                     cameraPosition.y - (std::isfinite(lookAhead.y) ? lookAhead.y : 0.0f));',
     '    (void)lookAhead;\n    return cameraPosition;', ['test_camerarig']),
    ('R07', 'F4: DeadZoneCentre adds the look-ahead (the sign is wrong)', 'src/core/CameraRigOverlay.cpp',
     'cameraPosition.x - (std::isfinite(lookAhead.x)', 'cameraPosition.x + (std::isfinite(lookAhead.x)', ['test_camerarig']),
    ('R08', 'F4: a look-ahead that is not finite on y is taken as it is (NaN reaches the rectangle)', 'src/core/CameraRigOverlay.cpp',
     'cameraPosition.y - (std::isfinite(lookAhead.y) ? lookAhead.y : 0.0f)', 'cameraPosition.y - lookAhead.y', ['test_camerarig']),
    ('R09', 'F4: the gizmo draws the dead zone about the camera\'s position (the old drawing)', 'src/editor/CameraRigGizmo.cpp',
     'CameraRigOverlay::DeadZoneRect(CameraRigOverlay::DeadZoneCentre(centre, rig->lookAheadValue), rig->deadZone)', 'CameraRigOverlay::DeadZoneRect(centre, rig->deadZone)', ['test_camerarig']),
    ('R10', 'F9: the writer writes a shake frequency as it stands (the old `safe`), so a zero is read back as the default', 'src/core/CameraRigCodec.cpp',
     'positive(rig->shakeFrequency, d.shakeFrequency)', 'safe(rig->shakeFrequency, d.shakeFrequency)', ['test_camerarig']),
    ('R11', 'F9: nonNegative writes a valid zero as the default (>= becomes >)', 'src/core/CameraRigCodec.cpp',
     'return (std::isfinite(value) && value >= 0.0f) ? value : fallback;', 'return (std::isfinite(value) && value > 0.0f) ? value : fallback;', ['test_camerarig']),
    ('R12', 'F9: positive writes a zero as zero (> becomes >=)', 'src/core/CameraRigCodec.cpp',
     'return (std::isfinite(value) && value > 0.0f) ? value : fallback;', 'return (std::isfinite(value) && value >= 0.0f) ? value : fallback;', ['test_camerarig']),
    ('R13', 'F9: nonNegative lets an infinity through (the finiteness test is gone)', 'src/core/CameraRigCodec.cpp',
     'return (std::isfinite(value) && value >= 0.0f) ? value : fallback;', 'return (value >= 0.0f) ? value : fallback;', ['test_camerarig']),
    ('R25', 'F9: positive lets an infinity through (the finiteness test is gone)', 'src/core/CameraRigCodec.cpp',
     'return (std::isfinite(value) && value > 0.0f) ? value : fallback;', 'return (value > 0.0f) ? value : fallback;', ['test_camerarig']),
    ('R14', 'F9: the parallax factor is written by the non-negative rule (a negative factor, which is valid, is written as the default)', 'src/core/CameraRigCodec.cpp',
     'writeVec2(out, layer->factor, d.factor, safe)', 'writeVec2(out, layer->factor, d.factor, nonNegative)', ['test_camerarig']),
    ('R15', 'F10: ParallaxShift lets a product that overflows through as an infinity', 'src/core/CameraFollow.cpp',
     'return finite(shift) ? shift : 0.0f;', 'return shift;', ['test_camera2d']),
    ('R16', 'F10: ApplyParallax shifts an entity whose sum overflows (the guard on the sum is gone)', 'src/core/CameraPresentation.cpp',
     '            if (!std::isfinite(x) || !std::isfinite(y)) continue;\n', '', ['test_camera2d']),
    ('R17', 'F10: the sum guard tests x and not y', 'src/core/CameraPresentation.cpp',
     'if (!std::isfinite(x) || !std::isfinite(y)) continue;', 'if (!std::isfinite(x)) continue;', ['test_camera2d']),
    ('R18', 'F10: the sum guard tests y and not x', 'src/core/CameraPresentation.cpp',
     'if (!std::isfinite(x) || !std::isfinite(y)) continue;', 'if (!std::isfinite(y)) continue;', ['test_camera2d']),
    ('R19', 'F10: an entity the guard passes over is saved all the same (a restore then writes its own bits back: no visible harm, but the saved list grows)', 'src/core/CameraPresentation.cpp',
     '            if (!std::isfinite(x) || !std::isfinite(y)) continue;\n            saved.push_back(SavedTranslation{entity, world->matrix[3]});',
     '            saved.push_back(SavedTranslation{entity, world->matrix[3]});\n            if (!std::isfinite(x) || !std::isfinite(y)) continue;', ['test_camera2d']),
    ('R20', 'F8: two layers that are not nested share their entities (the subtree is not replaced: CollectSubtree appends)', 'src/core/CameraPresentation.cpp',
     '        TransformSystem::CollectSubtree(registry, root, subtree);', '        { std::vector<entt::entity> more; TransformSystem::CollectSubtree(registry, root, more); subtree.insert(subtree.end(), more.begin(), more.end()); }', ['test_camera2d']),
    ('R21', 'F8: the snap rounds the x shift and leaves the y shift as it is', 'src/core/CameraPresentation.cpp',
     '            shift.y = CameraFollow::SnapToGrid(shift.y, snapStep);\n', '', ['test_camera2d']),
    ('R22', 'F8: a child with no world matrix stops the layer (continue becomes break)', 'src/core/CameraPresentation.cpp',
     '            if (world == nullptr) continue;', '            if (world == nullptr) break;', ['test_camera2d']),
    ('R23', 'F8: RestoreParallax writes back an entity that is gone (the valid guard is gone)', 'src/core/CameraPresentation.cpp',
     '        if (!registry.valid(it->entity)) continue;\n', '', ['test_camera2d']),
    ('R24', 'F8: ApplyParallax applies a layer whose shift is zero in x and not zero in y only when x is not zero (|| becomes &&)', 'src/core/CameraPresentation.cpp',
     'if (shift.x == 0.0f && shift.y == 0.0f) continue;', 'if (shift.x == 0.0f || shift.y == 0.0f) continue;', ['test_camera2d']),
]


def span(lines, sig):
    start = None
    for i, l in enumerate(lines):
        if re.search(sig, l):
            start = i
            break
    assert start is not None, sig
    depth = 0
    seen = False
    for j in range(start, len(lines)):
        for ch in lines[j]:
            if ch == '{':
                depth += 1
                seen = True
            elif ch == '}':
                depth -= 1
        if seen and depth == 0:
            return start, j
    raise Exception('no end')


def candidates(lines, a, b):
    out = []
    for i in range(a + 1, b):
        t = lines[i].strip()
        if not t or t.startswith('//') or t in ('{', '}', '};') or t.startswith('case ') or t.startswith('else') or t.startswith('switch') or t.startswith('for (') or t.startswith('while'):
            continue
        if not t.endswith(';'):
            continue
        if t.startswith('if (') and not re.search(r'\)\s*[^{]*;\s*$', t):
            continue
        if re.match(r'^(if|else if)\b.*\{\s*$', t):
            continue
        if t.startswith('using ') or t.startswith('constexpr') or t.startswith('static_assert'):
            continue
        if t.startswith('return'):
            nxt = ''
            for k in range(i + 1, b + 1):
                if lines[k].strip():
                    nxt = lines[k]
                    break
            if nxt.rstrip() == '}':
                continue
        out.append(i)
    return out


CF = (['test_camera2d'], ['test_camera2d'])
RIG = (['test_camerarig'], ['test_camerarig'])
FUNCS = {
    'ParallaxShift': ('src/core/CameraFollow.cpp', r'^glm::vec2 ParallaxShift\(', CF),
    'SetTarget': ('src/core/CameraFollow.cpp', r'^bool CameraFollowSystem::SetTarget\(', CF),
    'ApplyParallax': ('src/core/CameraPresentation.cpp', r'^void ApplyParallax\(', CF),
    'RestoreParallax': ('src/core/CameraPresentation.cpp', r'^void RestoreParallax\(', CF),
    'PixelStep': ('src/core/CameraPresentation.cpp', r'^float PixelStep\(', CF),
    'PickingCamera': ('src/core/CameraPresentation.cpp', r'^CameraComponent PickingCamera\(', CF),
    'DeadZoneCentre': ('src/core/CameraRigOverlay.cpp', r'^glm::vec2 DeadZoneCentre\(', RIG),
    'DeadZoneRect': ('src/core/CameraRigOverlay.cpp', r'^Rect DeadZoneRect\(', RIG),
}


def hand(ids):
    results = {}
    for mid, desc, path, old, new, owners in HAND:
        if ids and mid not in ids:
            continue
        sh('git checkout -- .')
        p = f'{ROOT}/{path}'
        s = open(p).read()
        assert s.count(old) == 1, (mid, s.count(old))
        open(p, 'w').write(s.replace(old, new))
        open(f'{OUT}/patches/s16r-{mid.lower()}.patch', 'w').write(sh('git diff').stdout)
        verdict, details = judge(owners, owners)
        results[mid] = (verdict, details, desc)
        print(mid, verdict, '|', details[:200], flush=True)
        sh('git checkout -- .')
    json.dump(results, open(f'{EVID}/hand-results.json', 'w'), indent=1)
    return results


def fields():
    path = 'src/core/CameraRigCodec.cpp'
    results = {}
    sh('git checkout -- .')
    lines = open(f'{ROOT}/{path}').read().split('\n')
    for i, l in enumerate(lines):
        m = re.search(r'\b(nonNegative|positive)\((rig->\w+|layer->\w+)', l)
        w = re.search(r'writeVec2\(out, (rig|layer)->(\w+), d\.(\w+), (nonNegative|positive)\)', l)
        if not (m or w):
            continue
        sh('git checkout -- .')
        mutated = list(lines)
        if w:
            mutated[i] = l.replace(f', {w.group(4)})', ', safe)')
            key = f'{w.group(2)} ({w.group(4)} -> safe)'
        else:
            mutated[i] = l.replace(m.group(1) + '(', 'safe(', 1)
            key = f'{m.group(2)} ({m.group(1)} -> safe)'
        open(f'{ROOT}/{path}', 'w').write('\n'.join(mutated))
        verdict, details = judge(['test_camerarig'], ['test_camerarig'])
        results[key] = (verdict, details)
        print(key, verdict, '|', details[:160], flush=True)
    sh('git checkout -- .')
    json.dump(results, open(f'{EVID}/fields-results.json', 'w'), indent=1)
    return results


def sweep(names):
    results = {}
    for name in names:
        path, sig, (t1, s1) = FUNCS[name]
        sh('git checkout -- .')
        lines = open(f'{ROOT}/{path}').read().split('\n')
        a, b = span(lines, sig)
        for i in candidates(lines, a, b):
            text = lines[i].strip()
            sh('git checkout -- .')
            open(f'{ROOT}/{path}', 'w').write('\n'.join(lines[:i] + lines[i + 1:]))
            key = f'{name}:{i + 1}: {text}'
            verdict, details = judge(s1, t1)
            results[key] = (verdict, details)
            print(key, '->', verdict, '|', details[:160], flush=True)
        sh('git checkout -- .')
        json.dump(results, open(f'{EVID}/sweep-{"-".join(names)[:40]}.json', 'w'), indent=1)
    return results


if __name__ == '__main__':
    mode = sys.argv[1]
    if mode == 'hand':
        hand(sys.argv[2:])
    elif mode == 'fields':
        fields()
    elif mode == 'sweep':
        sweep(sys.argv[2:])
    else:
        raise SystemExit(__doc__)
