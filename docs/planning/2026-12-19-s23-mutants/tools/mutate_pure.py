import subprocess, sys, re, os, json
W='/tmp/w4-mut-s23'
OUT='/home/user/w4-evidence/S23/mutants'
os.makedirs(OUT, exist_ok=True)
M=[
 ('m01-snap-half-up','src/editor/PlacementMath.cpp','return std::round(value / step) * step;','return std::floor(value / step + 0.5f) * step;','SnapValue rounds halves toward +infinity instead of away from zero (-0.5 -> 0, not -1)'),
 ('m02-snap-every-axis','src/editor/PlacementMath.cpp','if (std::fabs(to[axis] - from[axis]) > 1e-5f * scale) {','if (std::fabs(to[axis] - from[axis]) >= 0.0f * scale) {','SnapMovedAxes rounds every axis, moved or not (grabbing one handle moves the object on the others; a click jumps it)'),
 ('m03-snap-ignores-frame','src/editor/PlacementMath.cpp','const bool identity = frame == glm::mat4(1.0f);','const bool identity = true;','SnapMovedAxes ignores the parent frame: Local snapping lands on the world lattice, not the numbers the inspector shows'),
 ('m04-translate-relative-snap','src/editor/PlacementMath.cpp','case GizmoKind::Translate: return 0.0f;','case GizmoKind::Translate: return settings.step.x;','RelativeSnap hands ImGuizmo a translate step: its cumulative snap lands an object at 0.37 on 1.37'),
 ('m05-ctrl-never-inverts-off','src/editor/PlacementMath.cpp','return settings.enabled != ctrlHeld;','return settings.enabled && !ctrlHeld;','SnapActive: Ctrl does not turn snapping ON while the toolbar has it off'),
 ('m06-pivot-local-centre','src/editor/PlacementMath.cpp','const glm::vec3 centre = glm::vec3(entityWorld * glm::vec4((localBoundsMin + localBoundsMax) * 0.5f, 1.0f));','const glm::vec3 centre = (localBoundsMin + localBoundsMax) * 0.5f;','PivotPoint Center is the local centre, not its world image (the gizmo is drawn at the wrong place for any entity that is moved, turned or scaled)'),
 ('m07-gizmo-delta-order','src/editor/PlacementMath.cpp','const glm::mat4 moved = gizmoAfter * glm::inverse(gizmoBefore) * entityWorld;','const glm::mat4 moved = glm::inverse(gizmoBefore) * gizmoAfter * entityWorld;','ApplyGizmoDelta composes the delta on the wrong side: a turn about a pivot is a turn about the world origin'),
 ('m08-axis-mask-y','src/editor/PlacementMath.cpp','return glm::bvec3(false, false, IsPlaneView2D(camera));','return glm::bvec3(false, IsPlaneView2D(camera), false);','GizmoAxisMask hides Y, not Z, in a plane view (the 2D gizmo shows the wrong axes)'),
 ('m09-grid-z-sign','src/editor/PlacementMath.cpp','const float z = (camera.front.z < 0.0f ? 1.0f : -1.0f) * kGridZOffset;','const float z = 1.0f * kGridZOffset;','EmitXYGrid puts the lines behind the plane in the Back view (a tile at z = 0 hides them)'),
 ('m10-grid-axis-colours','src/editor/PlacementMath.cpp','const glm::vec4& colour = index == 0 ? yAxis : (index % 10 == 0 ? major : minor);\n        shapes.AddLine(glm::vec3(x, fromY, z)','const glm::vec4& colour = index == 0 ? xAxis : (index % 10 == 0 ? major : minor);\n        shapes.AddLine(glm::vec3(x, fromY, z)','EmitXYGrid colours the x = 0 line as the X axis (red where green is meant)'),
 ('m11-drop-ignores-plane-view','src/editor/PlacementMath.cpp','if (IsPlaneView2D(camera)) {\n        // The author is in one plane','if (false) {\n        // The author is in one plane','ChooseDropPoint lets a collider or sprite bounds decide a drop in the 2D view (a tile lands at z = 0.5)'),
 ('m12-snapdrop-snaps-surface-axis','src/editor/PlacementMath.cpp','if (std::fabs(surfaceNormal[axis]) >= 0.9f) continue;','if (std::fabs(surfaceNormal[axis]) >= 2.0f) continue;','SnapDrop rounds the axis the surface lies across too (a thing dropped on a floor at 0.3 sinks to 0)'),
 ('m13-orbit-yaw-sign','src/editor/EditorCamera.cpp','const float newYaw = yaw + deltaYaw;','const float newYaw = yaw - deltaYaw;','Orbit turns the other way from the look (a drag to the right swings the scene the wrong way)'),
 ('m14-orbit-pole','src/editor/EditorCamera.cpp','std::clamp(pitch + deltaPitch, -kPolePitch, kPolePitch)','std::clamp(pitch + deltaPitch, -90.0f, 90.0f)','Orbit pitch is allowed to 90: updateCameraVectors has no right vector there (NaN view)'),
 ('m15-dolly-sign','src/editor/EditorCamera.cpp','return from - to;','return to - from;','DollyOffset: a wheel up dollies away'),
 ('m16-fly-speed-unclamped','src/editor/EditorCamera.cpp','return std::clamp(current * std::pow(kFlySpeedPerNotch, scroll), kMinFlySpeed, kMaxFlySpeed);','return current * std::pow(kFlySpeedPerNotch, scroll);','FlySpeedAfterScroll has no floor or ceiling (a long scroll stalls or runs away)'),
 ('m17-ortho-keys-without-latch','src/editor/EditorCamera.cpp','return rightHeld && looking;','return rightHeld && (looking || rightHeld);','OrthoKeyPan pans on the button alone, before the drag latch (the W conflict is back for a frame)'),
 ('m18-drop-to-ground-up','src/editor/PlacementCommands.cpp','if (!(delta < -1e-6f)) return false;','if (!(std::fabs(delta) > 1e-6f)) return false;','DropToGround also lifts a thing that is below the surface'),
 ('m19-scene-bounds-inactive','src/editor/PlacementCommands.cpp','if (!Activation::IsActive(registry, entity)) continue;','','SceneBounds counts entities that are switched off (frame-all frames a thing nobody can see)'),
 ('m20-no-move-guard','src/editor/PlacementMath.cpp','if (gizmoAfter == gizmoBefore) return entityWorld;','','ApplyGizmoDelta loses the "gizmo did not move" guard (a click on a Center-pivot handle is an ulp-sized edit)'),
]
only=sys.argv[1:] 
res=[]
for mid,f,old,new,desc in M:
    if only and mid not in only: continue
    p=os.path.join(W,f)
    src=open(p).read()
    if src.count(old)!=1:
        res.append((mid,'NOT APPLIED (pattern count %d)'%src.count(old),desc)); print(mid,res[-1][1],flush=True); continue
    open(p,'w').write(src.replace(old,new,1))
    diff=subprocess.run(['git','diff','--','f'.replace('f',f)],cwd=W,capture_output=True,text=True).stdout
    open(os.path.join(OUT,mid+'.patch'),'w').write(diff)
    b=subprocess.run(['ninja','-j2','test_camera'],cwd=W+'/build',capture_output=True,text=True)
    if b.returncode!=0:
        verdict='BUILD FAILED'; log=b.stdout[-2000:]+b.stderr[-2000:]
    else:
        r=subprocess.run([W+'/build/tests/test_camera'],cwd=W,capture_output=True,text=True,timeout=600)
        log=r.stdout+r.stderr
        m=re.search(r'(\d+) checks, (\d+) failures',log)
        if r.returncode!=0 or not m or m.group(2)!='0':
            verdict='CAUGHT (%s)'%(m.group(0) if m else 'exit %d'%r.returncode)
        else:
            verdict='SURVIVED (%s)'%m.group(0)
    open(os.path.join(OUT,mid+'.log'),'w').write(log)
    open(p,'w').write(src)
    res.append((mid,verdict,desc)); print(mid,verdict,flush=True)
json.dump(res,open(OUT+'/results.json','w'),indent=1)
