#!/usr/bin/env python3
# The mutants of S13 stage 4 that only the real app can see (the constructor's table load, the startup error, the renderer's flush): run against a tree that builds the editor,
# with tools/verify-ui-fonts.sh as the gate. usage: run_app_mutants.py TREE BUILD_DIR OUT   (TREE is restored from its own text after every mutant, even on an error)
import subprocess, sys, os, time, difflib
TREE, BUILD, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(OUT + '/patches', exist_ok=True)
APP = 'src/core/SupersonicApp.cpp'
VR = 'src/renderer/VulkanRenderer.cpp'
M = []
def m(id, file, old, new, what):
    M.append(dict(id=id, file=file, old=old, new=new, what=what))
m('s4-app-no-table-load', APP, '        if (!table.empty()) {\n            const UIFonts::TableResult loaded', '        if (false && !table.empty()) {\n            const UIFonts::TableResult loaded', 'the app never loads a table')
m('s4-app-option-ignored', APP, 'm_manifest, m_options.fontTable, AssetRoot()', 'm_manifest, std::string(), AssetRoot()', '--fonts is not passed to the rule that picks the table')
m('s4-app-manifest-ignored', APP, 'GameRuntime::ResolveFontTable(\n            m_manifest, m_options.fontTable', 'GameRuntime::ResolveFontTable(\n            GameManifest{}, m_options.fontTable', 'the manifest\'s Fonts key is not passed to the rule')
m('s4-app-game-not-fatal', APP, 'if (m_manifest.isGame) throw std::runtime_error("UI fonts (" + table + "): " + problem);', 'if (false) throw std::runtime_error("UI fonts (" + table + "): " + problem);', 'a game that lost its fonts starts anyway')
m('s4-app-editor-fatal', APP, 'if (m_manifest.isGame) throw std::runtime_error("UI fonts (" + table + "): " + problem);', 'if (true) throw std::runtime_error("UI fonts (" + table + "): " + problem);', 'the editor stops for a table that is not there')
m('s4-app-missing-files-unchecked', APP, '                for (const std::string& missing : UIFonts::MissingFiles()) {\n                    problem += (problem.empty() ? "" : "; ") + std::string("the font file \'") + missing + "\' is not there";\n                }', '', 'a face file that is not there is not looked for at startup')
m('s4-app-no-count-line', APP, 'SUPERSONIC_LOG_INFO("SupersonicApp") << "UI fonts: " << loaded.faces << " face(s) from " << table << ".";', '', 'the table\'s load is not logged')
m('s4-renderer-no-flush', VR, '    UIFonts::FlushPending();\n    ImGui_ImplVulkan_NewFrame();', '    ImGui_ImplVulkan_NewFrame();', 'the faces are never built into the real atlas (every label falls back to the default font)')
m('s4-renderer-flush-after-newframe', VR, '    UIFonts::FlushPending();\n    ImGui_ImplVulkan_NewFrame();', '    ImGui_ImplVulkan_NewFrame();\n    UIFonts::FlushPending();', 'the faces are built after the backend\'s own NewFrame')
orig = {}
for mu in M: orig.setdefault(mu['file'], open(os.path.join(TREE, mu['file'])).read())
def sh(cmd, timeout=3000):
    return subprocess.run(cmd, shell=True, cwd=TREE, capture_output=True, text=True, timeout=timeout)
try:
    for mu in M:
        path = os.path.join(TREE, mu['file']); src = orig[mu['file']]
        if src.count(mu['old']) != 1:
            print('%s\tNO-MATCH(%d)\t\t%s' % (mu['id'], src.count(mu['old']), mu['what']), flush=True); continue
        mutated = src.replace(mu['old'], mu['new'], 1)
        open(path, 'w').write(mutated)
        open('%s/patches/%s.patch' % (OUT, mu['id']), 'w').write(''.join(difflib.unified_diff(src.splitlines(True), mutated.splitlines(True), 'a/' + mu['file'], 'b/' + mu['file'], n=3)))
        t0 = time.time()
        b = sh('ninja -C %s -j2 SupersonicEngine' % BUILD)
        if b.returncode != 0:
            err = [l for l in b.stdout.splitlines() if 'error' in l][:1]
            print('%s\tBUILD-ERROR\t\t%s | %s' % (mu['id'], mu['what'], err[0][-120:] if err else ''), flush=True)
        else:
            r = sh('SUPERSONIC_REQUIRE_DEVICE=1 bash tools/verify-ui-fonts.sh --exe %s/SupersonicEngine' % BUILD, timeout=900)
            fails = [l[:110] for l in (r.stdout + r.stderr).splitlines() if l.startswith('FAIL ') or l.startswith('CONTROL BROKEN')]
            print('%s\t%s\tverify-ui-fonts.sh\t%s | %s | %ds' % (mu['id'], 'KILLED' if r.returncode != 0 else 'SURVIVED', mu['what'], fails[0] if fails else 'exit %d' % r.returncode, time.time() - t0), flush=True)
        open(path, 'w').write(src)
finally:
    for f, text in orig.items(): open(os.path.join(TREE, f), 'w').write(text)
