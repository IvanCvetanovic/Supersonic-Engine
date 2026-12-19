# The wiring mutants of S23: one statement of EditorLayer::BuildUI or InspectorPanel::RenderGizmo changed at a time, the real editor (tests/placement_host.cpp, under
# Xvfb on lavapipe) as the oracle. Seven configurations are run for the baseline (twice) and for each mutant. A mutant is
#   CAUGHT BY THE SCRIPT      when the exit status or the number of grid lines the editor emitted in its last frame (`gridLines=`) differs from the baseline's:
#                             the part tools/verify-placement-host.sh holds by itself;
#   CAUGHT BY PICTURES ONLY   when only the pictures differ. A picture is compared with the statistics overlay's corner (rows 0 to 229, columns 1100 on, which prints the
#                             frame time) left out. Two runs of one build are equal pixel for pixel there in the editor's configurations, so a configuration whose baseline
#                             repeat is NOT equal (the Play control, whose scene moves) is not compared by picture at all, and a difference of fewer than 100 pixels is
#                             noise (two runs of one build were seen to differ in 2 pixels once). No gate runs these by itself; they are findings, and the handoff's steps hold them;
#   SURVIVED                  when neither differs.
# Needs numpy and PIL. Paths are the cloud's.
import subprocess, sys, re, os, json, hashlib, shutil
import numpy as np
from PIL import Image
W = '/tmp/w4-mut-s23'
OUT = '/home/user/w4-evidence/S23/mutants-review'
PICTURE_NOISE_PIXELS = 100
PATCHES = None  # --patches DIR writes each mutant's patch there as well (the repository's patches/)
os.makedirs(OUT, exist_ok=True)
HOST = W + '/build/tests/placement_host'
SHOTS = '/tmp/claude-0/s/275387555669/scratchpad/hostshots'
os.makedirs(SHOTS, exist_ok=True)

CONFIGS = {
    'A_2d_grid_on_translate': ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'TOOL': 'translate'}, []),
    'B_2d_grid_off':          ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'GRID': 'off'}, []),
    'C_2d_rotate':            ({'SCENE': '2d', 'VIEW': 'front', 'SELECT': 'marker', 'TOOL': 'rotate'}, []),
    'D_3d_center_volume':     ({'SCENE': '3d', 'PIVOT': 'center', 'SELECT': 'volume'}, []),
    'E_play_control':         ({'SCENE': 'none'}, ['--scene', 'assets/scenes/MainScene.scene']),
    # A yawed crate (35 degrees about Y) in an orthographic Front view: no axis of ITS OWN points into the screen, the world Z does.
    'F_3d_front_local_yawed':       ({'SCENE': '3d', 'VIEW': 'front', 'ORTHOGRAPHIC': '1', 'SELECT': 'crate', 'SPACE': 'local', 'TOOL': 'translate'}, []),
    'G_3d_front_world_scale_yawed': ({'SCENE': '3d', 'VIEW': 'front', 'ORTHOGRAPHIC': '1', 'SELECT': 'crate', 'SPACE': 'world', 'TOOL': 'scale'}, []),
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
        res[name] = {'exit': r.returncode, 'gridLines': int(m.group(1)) if m else None, 'md5': md5, 'png': png}
        open('%s/%s_%s.log' % (SHOTS, tag, name), 'w').write(log)
    return res


def masked_difference(a_png, b_png):
    a = np.asarray(Image.open(a_png).convert('RGB')).astype(int)
    b = np.asarray(Image.open(b_png).convert('RGB')).astype(int)
    if a.shape != b.shape:
        return -1
    ignore = np.zeros(a.shape[:2], bool)
    ignore[:230, 1100:] = True
    return int(((np.abs(a - b).sum(axis=2) > 0) & ~ignore).sum())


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
    # The review pass's: wiring of the fixes. Only w07 shows in a picture; the host presses no key and drags nothing, so w06 and w08 are the handoff's.
    ('w06-home-end-anywhere', 'src/editor/EditorLayer.cpp',
     'if (sceneKeys && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Home, false)) frameAll(registry);',
     'if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Home, false)) frameAll(registry);',
     "Home frames the scene wherever the keyboard focus is (the hierarchy's own Home key moves its selection AND the camera)"),
    ('w07-gizmo-axes-always-world', 'src/editor/InspectorPanel.cpp',
     'const bool gizmoAxesAreLocal = !settings.worldSpace || kind == Placement::GizmoKind::Scale;',
     'const bool gizmoAxesAreLocal = false;',
     "the axis mask reads the world axes where ImGuizmo indexes the entity's own (Local mode, and Scale in any mode): the wrong handle is hidden"),
    ('w08-snap-gate-always-open', 'src/editor/InspectorPanel.cpp',
     'const bool snapGateOpen = m_dragSnapGate.Frame(ImGuizmo::IsUsing(), io.MousePos.x, io.MousePos.y);',
     'const bool snapGateOpen = true;',
     'a bare click on a scale or rotate handle is snapped on the press frame (the gate is not asked)'),
]

args = sys.argv[1:]
if '--patches' in args:
    i = args.index('--patches')
    PATCHES = args[i + 1]
    del args[i:i + 2]
    os.makedirs(PATCHES, exist_ok=True)
only = args

results = {}
base = run_all('base')
base2 = run_all('base2')
noise = {name: masked_difference(base[name]['png'], base2[name]['png']) for name in CONFIGS}
results['baseline'] = base
results['baseline_noise_pixels_outside_the_statistics_corner'] = noise
print('baseline', json.dumps(base, indent=1), 'noise outside the statistics corner:', noise, flush=True)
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
    if PATCHES:
        open(os.path.join(PATCHES, mid + '.patch'), 'w').write(diff)
    b = subprocess.run(['ninja', '-j2', 'placement_host'], cwd=W + '/build', capture_output=True, text=True)
    if b.returncode != 0:
        verdict = 'BUILD FAILED'
        open(os.path.join(OUT, mid + '.log'), 'w').write(b.stdout[-3000:] + b.stderr[-3000:])
        open(p, 'w').write(src)
        print(mid, verdict, flush=True)
        results[mid] = {'verdict': verdict, 'desc': desc}
        continue
    got = run_all(mid)
    script_diffs = []
    picture_diffs = []
    raw = []
    for name in CONFIGS:
        a, g = base[name], got[name]
        if g['exit'] != a['exit']:
            script_diffs.append('%s exit %s vs %s' % (name, g['exit'], a['exit']))
        if g['gridLines'] != a['gridLines']:
            script_diffs.append('%s gridLines %s vs %s' % (name, g['gridLines'], a['gridLines']))
        n = masked_difference(a['png'], g['png'])
        raw.append('%s %d' % (name, n))
        if noise[name] == 0 and n >= PICTURE_NOISE_PIXELS:
            picture_diffs.append('%s %d pixels' % (name, n))
    if script_diffs:
        verdict = 'CAUGHT BY THE SCRIPT (' + '; '.join(script_diffs) + ')'
    elif picture_diffs:
        verdict = 'CAUGHT BY PICTURES ONLY (' + '; '.join(picture_diffs) + ')'
    else:
        verdict = 'SURVIVED'
    open(os.path.join(OUT, mid + '.log'), 'w').write(json.dumps(got, indent=1) + '\npixels outside the statistics corner that differ from the baseline: ' + '; '.join(raw) + '\n' + verdict + '\n')
    open(p, 'w').write(src)
    results[mid] = {'verdict': verdict, 'desc': desc}
    print(mid, verdict, flush=True)
# put the host back to the unmutated build
subprocess.run(['ninja', '-j2', 'placement_host'], cwd=W + '/build', capture_output=True, text=True)
json.dump(results, open(OUT + '/host-results.json', 'w'), indent=1)
