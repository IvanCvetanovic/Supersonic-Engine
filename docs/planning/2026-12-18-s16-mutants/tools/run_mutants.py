import subprocess, sys, os, json, re
ROOT='/tmp/w3-mut-s16'
OUT='/home/user/w3a/docs/planning/2026-12-18-s16-mutants'
os.makedirs(OUT, exist_ok=True)
TARGETS=['test_camera2d','test_camerarig','test_scriptabi','test_scripts','test_simdriver','test_serialize','test_undo','GameScripts']
SUITES=['test_camera2d','test_camerarig','test_scriptabi','test_scripts','test_simdriver','test_serialize','test_undo']

M=[
('M01','the follow reads the aspect from CameraComponent::aspect (which the UI rewrites after the ticks) and not from the recorded ViewportInfo','src/core/CameraFollow.cpp',
 'step(registry, entity, registry.get<CameraFollowComponent>(entity), registry.get<CameraComponent>(entity), dt, aspect);',
 'step(registry, entity, registry.get<CameraFollowComponent>(entity), registry.get<CameraComponent>(entity), dt, registry.get<CameraComponent>(entity).aspect);'),
('M02','the follow runs outside the world-time gate (a held tick moves the camera)','src/core/SimulationDriver.cpp',
 'if (tickPlan.runScripts) CameraFollowSystem::Update(m_p.registry, gameTick);',
 'CameraFollowSystem::Update(m_p.registry, gameTick);'),
('M03','the state hash leaves the trauma out of the rig block','src/core/StateHash.cpp',
 '            hash = mixFloat(hash, rig->trauma);\n',''),
('M04','the render copy snaps to the pixel grid BEFORE it shakes (the shake then breaks the grid)','src/core/CameraPresentation.cpp',
 None,None),
('M05','RestoreParallax puts nothing back (the layers stay shifted for the next frame and for everything that reads the matrices)','src/core/CameraPresentation.cpp',
 'if (auto* world = registry.try_get<WorldTransformComponent>(it->entity)) world->matrix[3] = it->translation;',
 'if (auto* world = registry.try_get<WorldTransformComponent>(it->entity)) (void)world;'),
('M06','the codec reads the dead zone from the Offset key','src/core/CameraRigCodec.cpp',
 'rig.deadZone = vec2Or(n["DeadZone"], d.deadZone, nonNegativeOr);',
 'rig.deadZone = vec2Or(n["Offset"], d.deadZone, nonNegativeOr);'),
('M07','script block: the token 0 is the FIRST camera and not the primary one','src/core/ScriptCameraBlock.cpp',
 'if (token == 0) return FindPrimaryCamera(registry);',
 'if (token == 0) { for (const entt::entity e : registry.view<CameraComponent>()) return e; return entt::null; }'),
('M08','script block: a stale non-zero target token CLEARS the target instead of changing nothing','src/core/ScriptCameraBlock.cpp',
 'if (goal == entt::null) return 0;','(void)0;'),
('M09','ScriptEngine hands the context no camera block pointer','src/core/ScriptEngine.cpp',
 '    ctx.camera = &blocks.camera;\n',''),
('M10','Cut leaves the velocity where it was','src/core/CameraFollow.cpp',
 '    follow->initialised = false;\n    follow->hasLastTarget = false;\n    follow->velocity = glm::vec2(0.0f);\n',
 '    follow->initialised = false;\n    follow->hasLastTarget = false;\n'),
('M11','the bounds clamp the view at the zoom of the PREVIOUS tick (the half extent is taken before the zoom steps)','src/core/CameraFollow.cpp',
 None,None),
('M12','PickingCamera always includes the shake (shakeAffectsPicking ignored)','src/core/CameraPresentation.cpp',
 'withShake = rig->shakeAffectsPicking;','{ (void)rig; withShake = true; }'),
('M13','a PARENTED rig camera is mirrored into its transform too (the hierarchy guard is gone)','src/core/CameraFollow.cpp',
 'if (hierarchy == nullptr || hierarchy->parent == entt::null) {\n            transform->position.x = follow.position.x;','if (hierarchy == nullptr || true) {\n            transform->position.x = follow.position.x;'),
('M14','the dead zone is taken about the camera WITH its look-ahead (the look-ahead pushes the target out of the box)','src/core/CameraFollow.cpp',
 'const glm::vec2 base = follow.position - follow.lookAheadValue;','const glm::vec2 base = follow.position;'),
('M15','the follow runs BEFORE the scripts commands (moved above ApplyPendingCommands): a target a script destroyed this tick is read as it was','src/core/SimulationDriver.cpp',
 None,None),
('M16','the codec forgets to write the target','src/core/CameraRigCodec.cpp',
 'if (rig->target.id != EntityIds::kNone) out << member << "\\"Target\\": " << rig->target.id << ",\\n";','(void)0;'),
]

def sh(cmd, check=False, cwd=ROOT, timeout=3600):
    return subprocess.run(cmd, shell=True, cwd=cwd, capture_output=True, text=True, timeout=timeout)

def apply_special(mid):
    if mid=='M04':
        p=ROOT+'/src/core/CameraPresentation.cpp'
        s=open(p).read()
        a=s.index('    // 2. SHAKE')
        b=s.index('    // 3. SNAP')
        c=s.index('    return drawn;\n}', b)
        shake=s[a:b]; snap=s[b:c]
        s=s[:a]+snap+shake+s[c:]
        open(p,'w').write(s); return True
    if mid=='M15':
        p=ROOT+'/src/core/SimulationDriver.cpp'
        s=open(p).read()
        line='            if (tickPlan.runScripts) CameraFollowSystem::Update(m_p.registry, gameTick);\n'
        assert line in s
        s=s.replace(line,'')
        s=s.replace('            ScriptEngine::ApplyPendingCommands(m_p.registry);\n', line+'            ScriptEngine::ApplyPendingCommands(m_p.registry);\n',1)
        open(p,'w').write(s); return True
    if mid=='M11':
        p=ROOT+'/src/core/CameraFollow.cpp'
        s=open(p).read()
        a='    follow.zoom = CameraFollow::SmoothStep(follow.model, follow.zoom, zoomGoal, follow.zoomVelocity, follow.zoomSmoothTime, dt);\n'
        b='    const glm::vec2 half = ortho ? CameraFollow::ViewHalfExtent(follow.zoom, aspect) : glm::vec2(0.0f);'
        assert s.count(a)==1 and s.count(b)==1
        s=s.replace(a,'    const float zoomBefore = follow.zoom;\n'+a).replace(b,'    const glm::vec2 half = ortho ? CameraFollow::ViewHalfExtent(zoomBefore, aspect) : glm::vec2(0.0f);')
        open(p,'w').write(s); return True
    if mid=='M16':
        p=ROOT+'/src/core/CameraRigCodec.cpp'
        s=open(p).read()
        i=s.index('Target')
        return False
    return False

def main(ids):
    results={}
    for mid,desc,path,old,new in M:
        if ids and mid not in ids: continue
        sh('git checkout -- .')
        if old is None:
            ok=apply_special(mid)
            if not ok:
                print(mid,'SKIPPED (special not applied)'); continue
        else:
            p=ROOT+'/'+path
            s=open(p).read()
            assert s.count(old)==1, (mid, s.count(old))
            open(p,'w').write(s.replace(old,new))
        patch=sh('git diff').stdout
        open(f'{OUT}/{mid}.patch','w').write(patch)
        b=sh('ninja -C build -j2 '+' '.join(TARGETS), timeout=3600)
        if b.returncode!=0:
            results[mid]=('BUILD-FAIL',b.stdout[-600:]+b.stderr[-600:]); print(mid,'BUILD FAIL'); sh('git checkout -- .'); continue
        failed=[]
        for t in SUITES:
            r=sh(f'ctest --test-dir build -R "^{t}$" --timeout 300', timeout=900)
            if r.returncode!=0: failed.append(t)
        results[mid]=('CAUGHT' if failed else 'SURVIVED', failed)
        print(mid, results[mid], flush=True)
        sh('git checkout -- .')
    json.dump(results, open('/tmp/mut/results.json','w'), indent=1)
    sh('git checkout -- .')

main(sys.argv[1:])
