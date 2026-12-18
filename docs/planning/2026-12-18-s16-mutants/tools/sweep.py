import subprocess, sys, os, re, json
ROOT='/tmp/w3-mut-s16'
OUT='/home/user/w3a/docs/planning/2026-12-18-s16-mutants'
def sh(cmd, cwd=ROOT, timeout=3600):
    return subprocess.run(cmd, shell=True, cwd=cwd, capture_output=True, text=True, timeout=timeout)

# (file, signature regex, stage-1 targets+suites, stage-2 extra suites)
STAGE1_CF=(['test_camera2d'],['test_camera2d'])
STAGE2_CF=(['test_camerarig','test_scriptabi','test_scripts','test_simdriver','test_serialize','test_undo','GameScripts'],['test_camerarig','test_scriptabi','test_scripts','test_simdriver','test_serialize','test_undo'])
STAGE1_SB=(['test_scriptabi','test_scripts','GameScripts'],['test_scriptabi','test_scripts'])
STAGE2_SB=(['test_camera2d','test_simdriver'],['test_camera2d','test_simdriver'])

FUNCS={
 'SmoothStep':('src/core/CameraFollow.cpp',r'^float SmoothStep\(',STAGE1_CF,STAGE2_CF),
 'DeadZoneGoal':('src/core/CameraFollow.cpp',r'^float DeadZoneGoal\(',STAGE1_CF,STAGE2_CF),
 'LookAheadGoal':('src/core/CameraFollow.cpp',r'^glm::vec2 LookAheadGoal\(',STAGE1_CF,STAGE2_CF),
 'ViewHalfExtent':('src/core/CameraFollow.cpp',r'^glm::vec2 ViewHalfExtent\(',STAGE1_CF,STAGE2_CF),
 'ClampAxis':('src/core/CameraFollow.cpp',r'^float ClampAxis\(',STAGE1_CF,STAGE2_CF),
 'ClampToBounds':('src/core/CameraFollow.cpp',r'^glm::vec2 ClampToBounds\(',STAGE1_CF,STAGE2_CF),
 'ClampZoom':('src/core/CameraFollow.cpp',r'^float ClampZoom\(',STAGE1_CF,STAGE2_CF),
 'AddTrauma':('src/core/CameraFollow.cpp',r'^float AddTrauma\(',STAGE1_CF,STAGE2_CF),
 'DecayTrauma':('src/core/CameraFollow.cpp',r'^float DecayTrauma\(',STAGE1_CF,STAGE2_CF),
 'step':('src/core/CameraFollow.cpp',r'^void step\(',STAGE1_CF,STAGE2_CF),
 'Update':('src/core/CameraFollow.cpp',r'^void CameraFollowSystem::Update\(',STAGE1_CF,STAGE2_CF),
 'Cut':('src/core/CameraFollow.cpp',r'^bool CameraFollowSystem::Cut\(',STAGE1_CF,STAGE2_CF),
 'SysAddTrauma':('src/core/CameraFollow.cpp',r'^bool CameraFollowSystem::AddTrauma\(',STAGE1_CF,STAGE2_CF),
 'SetTarget':('src/core/CameraFollow.cpp',r'^bool CameraFollowSystem::SetTarget\(',STAGE1_CF,STAGE2_CF),
 'SetZoom':('src/core/CameraFollow.cpp',r'^bool CameraFollowSystem::SetZoom\(',STAGE1_CF,STAGE2_CF),
 'WorldPosition':('src/core/CameraFollow.cpp',r'^bool CameraFollowSystem::WorldPosition\(',STAGE1_CF,STAGE2_CF),
 'shake':('src/core/ScriptCameraBlock.cpp',r'^int shake\(',STAGE1_SB,STAGE2_SB),
 'setTarget':('src/core/ScriptCameraBlock.cpp',r'^int setTarget\(',STAGE1_SB,STAGE2_SB),
 'setZoom':('src/core/ScriptCameraBlock.cpp',r'^int setZoom\(',STAGE1_SB,STAGE2_SB),
 'cut':('src/core/ScriptCameraBlock.cpp',r'^int cut\(',STAGE1_SB,STAGE2_SB),
 'cameraOf':('src/core/ScriptCameraBlock.cpp',r'^entt::entity cameraOf\(',STAGE1_SB,STAGE2_SB),
 'hashRigBlock':('src/core/StateHash.cpp',r'if \(const auto\* rig = registry.try_get<const CameraFollowComponent>\(entity\)\) \{',STAGE1_CF,STAGE2_CF),
}

def span(lines, sig):
    start=None
    for i,l in enumerate(lines):
        if re.search(sig,l): start=i; break
    assert start is not None, sig
    depth=0; seen=False
    for j in range(start,len(lines)):
        for ch in lines[j]:
            if ch=='{': depth+=1; seen=True
            elif ch=='}': depth-=1
        if seen and depth==0: return start,j
    raise Exception('no end')

def candidates(lines, a, b):
    out=[]
    for i in range(a+1,b):
        t=lines[i].strip()
        if not t or t.startswith('//') or t in ('{','}','};') or t.startswith('case ') or t.startswith('else') or t.startswith('switch') or t.startswith('for (') or t.startswith('while'):
            continue
        if not t.endswith(';'): continue          # multi-line statements and block openers are not single-line statements
        if t.startswith('if (') and not re.search(r'\)\s*[^{]*;\s*$', t): continue
        if re.match(r'^(if|else if)\b.*\{\s*$', t): continue
        if t.startswith('using ') or t.startswith('constexpr') or t.startswith('static_assert'): continue
        if t.startswith('return'):
            nxt=''
            for k in range(i+1,b+1):
                if lines[k].strip(): nxt=lines[k]; break
            if nxt.rstrip()=='}' or nxt.strip()=='}' and not nxt.startswith(' '*5): 
                # the function's final return (or the last in its block): deleting it is undefined behaviour, not a mutant
                if nxt.rstrip()=='}' : continue
        out.append(i)
    return out

def run(names):
    results={}
    for name in names:
        path,sig,st1,st2=FUNCS[name]
        sh('git checkout -- .')
        lines=open(f'{ROOT}/{path}').read().split('\n')
        a,b=span(lines,sig)
        cands=candidates(lines,a,b)
        keys=set(open(os.environ['SWEEP_KEYS']).read().split()) if os.environ.get('SWEEP_KEYS') else None
        for i in cands:
            text=lines[i].strip()
            if keys is not None and f'{name}:{i+1}' not in keys: continue
            sh('git checkout -- .')
            mutated=lines[:i]+lines[i+1:]
            open(f'{ROOT}/{path}','w').write('\n'.join(mutated))
            key=f'{name}:{i+1}: {text}'
            r=sh('ninja -C build -j2 '+' '.join(st1[0]), timeout=3600)
            if r.returncode!=0:
                results[key]='NOT-VIABLE (does not compile)'; print(key,'-> NOT-VIABLE',flush=True); continue
            failed=[]
            for t in st1[1]:
                rr=sh(f'ctest --test-dir build -R "^{t}$" --timeout 300 --output-on-failure',timeout=900)
                if rr.returncode!=0:
                    failed.append(t)
                    evid=[l for l in (rr.stdout+rr.stderr).split('\n') if 'FAIL' in l or 'failure' in l][:3]
                    open('/home/user/w3-evidence/S16/sweep-red.txt','a').write(key+'\n    '+'\n    '.join(evid)+'\n')
            if failed:
                results[key]='CAUGHT by '+','.join(failed); print(key,'->',results[key],flush=True); continue
            r=sh('ninja -C build -j2 '+' '.join(st2[0]), timeout=3600)
            if r.returncode!=0:
                results[key]='NOT-VIABLE (stage 2 build)'; print(key,'-> stage2 build fail',flush=True); continue
            for t in st2[1]:
                if sh(f'ctest --test-dir build -R "^{t}$" --timeout 300',timeout=900).returncode!=0: failed.append(t)
            results[key]=('CAUGHT (second ring) by '+','.join(failed)) if failed else 'SURVIVED'
            print(key,'->',results[key],flush=True)
        sh('git checkout -- .')
        json.dump(results,open(f'/tmp/mut/sweep-{"-".join(names)[:40]}.json','w'),indent=1)
    sh('git checkout -- .')
    return results

if __name__=='__main__':
    res=run(sys.argv[1:])
    with open('/tmp/mut/sweep-all.txt','a') as f:
        for k,v in res.items(): f.write(f'{k}\t{v}\n')
