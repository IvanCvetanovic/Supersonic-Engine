import subprocess, sys, re, os, json, hashlib, shutil
W = '/tmp/w4-mut-s23'
OUT = '/home/user/w4-evidence/S23/mutants'
HOST = W + '/build/tests/placement_host'
SHOTS = '/tmp/claude-0/s/275387555669/scratchpad/hostshots'
os.makedirs(SHOTS, exist_ok=True)

CONFIGS = {
    'A_2d_grid_on_translate': ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'TOOL': 'translate'}, []),
    'B_2d_grid_off':          ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'GRID': 'off'}, []),
    'C_2d_rotate':            ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'TOOL': 'rotate'}, []),
    'D_3d_center_volume':     ({'SCENE': '3d', 'PIVOT': 'center', 'SELECT': 'volume'}, []),
    'E_play_control':         ({'SCENE': 'none'}, ['--scene', 'assets/scenes/MainScene.scene']),
}


def run_all(tag):
    res = {}
    for name, (env, extra) in CONFIGS.items():
        png = '%s/%s_%s_ui.png' % (SHOTS, tag, name)
        if os.path.exists(png):
            os.remove(png)
        e = dict(os.environ)
        for k, v in env.items():
            e['SUPERSONIC_PLACEMENT_HOST_' + k] = v
        ini = W + '/imgui.ini'
        if os.path.exists(ini):
            os.remove(ini)
        cmd = ['xvfb-run', '-a', '-s', '-screen 0 1600x900x24', HOST, '--hidden', '--frames', '12', '--fixed-step',
               '--window', '1600x900', '--screenshot-ui', png] + extra
        r = subprocess.run(cmd, cwd=W, env=e, capture_output=True, text=True, timeout=300)
        log = r.stdout + r.stderr
        m = re.search(r'gridLines=(\d+)', log)
        md5 = hashlib.md5(open(png, 'rb').read()).hexdigest() if os.path.exists(png) else None
        res[name] = {'exit': r.returncode, 'gridLines': int(m.group(1)) if m else None, 'md5': md5}
        open('%s/%s_%s.log' % (SHOTS, tag, name), 'w').write(log)
    return res


MUT = [
    ('w01-grid-in-play', 'src/editor/EditorLayer.cpp',
     'if (Placement::GridVisible(editingForCamera, m_gameMode, m_viewGrid, m_editorCamera.Get())) {',
     'if (Placement::GridVisible(true, m_gameMode, m_viewGrid, m_editorCamera.Get())) {',
     'The grid is drawn in Play as well as while editing (the editing gate dropped)'),
    ('w02-grid-toggle-ignored', 'src/editor/EditorLayer.cpp',
     'if (Placement::GridVisible(editingForCamera, m_gameMode, m_viewGrid, m_editorCamera.Get())) {',
     'if (Placement::GridVisible(editingForCamera, m_gameMode, true, m_editorCamera.Get())) {',
     'View > XY Grid does nothing (the toggle is read as always on)'),
    ('w03-grid-never-emitted', 'src/editor/EditorLayer.cpp',
     'if (Placement::GridVisible(editingForCamera, m_gameMode, m_viewGrid, m_editorCamera.Get())) {',
     'if (false && Placement::GridVisible(editingForCamera, m_gameMode, m_viewGrid, m_editorCamera.Get())) {',
     'The viewport half never emits the grid (a plane view stays empty, as before S23)'),
    ('w04-axis-mask-dropped', 'src/editor/InspectorPanel.cpp',
     'ImGuizmo::SetAxisMask(mask.x, mask.y, mask.z);',
     'ImGuizmo::SetAxisMask(false && mask.x, false && mask.y, false && mask.z);',
     'The 2D view\'s axis mask is never handed to ImGuizmo (a Z arrow and two more rings show in a plane view)'),
    ('w05-pivot-inverted', 'src/editor/InspectorPanel.cpp',
     'if (settings.pivot == Placement::PivotMode::Center && slice == nullptr) {',
     'if (settings.pivot == Placement::PivotMode::Origin && slice == nullptr) {',
     'The Center toggle draws the gizmo at the origin and the Origin toggle at the centre'),
]

only = sys.argv[1:]
if 'baseline' in only or not only:
    pass

results = {}
base = run_all('base')
base2 = run_all('base2')
results['baseline'] = base
results['baseline_repeat_equal'] = base == base2
print('baseline', json.dumps(base, indent=1), 'repeat equal:', base == base2, flush=True)
for mid, f, old, new, desc in MUT:
    if only and mid not in only:
        continue
    p = os.path.join(W, f)
    src = open(p).read()
    if src.count(old) != 1:
        print(mid, 'NOT APPLIED', src.count(old), flush=True)
        continue
    open(p, 'w').write(src.replace(old, new, 1))
    diff = subprocess.run(['git', 'diff', '--', f], cwd=W, capture_output=True, text=True).stdout
    open(os.path.join(OUT, mid + '.patch'), 'w').write(diff)
    b = subprocess.run(['ninja', '-j2', 'placement_host'], cwd=W + '/build', capture_output=True, text=True)
    if b.returncode != 0:
        verdict = 'BUILD FAILED'
        open(os.path.join(OUT, mid + '.log'), 'w').write(b.stdout[-3000:] + b.stderr[-3000:])
        open(p, 'w').write(src)
        print(mid, verdict, flush=True)
        results[mid] = {'verdict': verdict, 'desc': desc}
        continue
    got = run_all(mid)
    diffs = []
    for name in CONFIGS:
        a, g = base[name], got[name]
        if g['exit'] != a['exit']:
            diffs.append('%s exit %s vs %s' % (name, g['exit'], a['exit']))
        if g['gridLines'] != a['gridLines']:
            diffs.append('%s gridLines %s vs %s' % (name, g['gridLines'], a['gridLines']))
        if g['md5'] != a['md5']:
            diffs.append('%s picture differs' % name)
    verdict = 'CAUGHT (' + '; '.join(diffs) + ')' if diffs else 'SURVIVED'
    open(os.path.join(OUT, mid + '.log'), 'w').write(json.dumps(got, indent=1) + '\n' + verdict + '\n')
    open(p, 'w').write(src)
    results[mid] = {'verdict': verdict, 'desc': desc}
    print(mid, verdict, flush=True)
# put the host back to the unmutated build
subprocess.run(['ninja', '-j2', 'placement_host'], cwd=W + '/build', capture_output=True, text=True)
json.dump(results, open(OUT + '/host-results.json', 'w'), indent=1)
