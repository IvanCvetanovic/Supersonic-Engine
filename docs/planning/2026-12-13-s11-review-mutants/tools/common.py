# Shared by run_mutants.py and sweep.py (S11 review pass, 13 December 2026): which suites are built and run for a mutant of which file, in stages. A mutant is KILLED by the first stage that fails, so a
# defect the transport suite sees costs one build and one run; only a survivor of the first stage pays for the second. The suites are ctest names and ninja targets alike.
# Adapted from docs/planning/2026-12-12-s11-mutants/tools/common.py, with the files the review pass touched (stb_vorbis, AudioClip's portable MP3, the length service).
import subprocess, os, re

ROOT = os.environ.get('WT', '/tmp/w1-mut-s11r')
TAG = os.environ.get('TAG', 's11r')

T = ['test_audiotransport']
MIXER_REST = ['test_mixer', 'test_audiospatial', 'test_audio', 'test_activation', 'test_audiowake', 'test_audiostreamkeeper']
STAGES = {
    'src/core/AudioMixer.cpp': [T, MIXER_REST],
    'src/core/AudioMixer.hpp': [T, MIXER_REST],
    'src/core/AudioLedger.hpp': [T, ['test_scripts', 'test_scriptabi', 'test_simdriver', 'test_replay']],
    'tests/test_audio.cpp': [['test_audio']],
    'tests/test_mixer.cpp': [['test_mixer']],
    'src/core/AudioEngine.cpp': [['test_audiotransport', 'test_audio'], ['test_audiospatial', 'test_mixer', 'test_activation', 'test_audiowake', 'test_audiostreamkeeper', 'test_launchoptions']],
    'src/core/AudioLedger.cpp': [T, ['test_scripts', 'test_scriptabi', 'test_simdriver', 'test_replay']],
    'src/core/AudioClipInfo.cpp': [['test_audiotransport', 'test_audio'], ['test_scripts', 'test_activation']],
    'src/core/AudioSystem.cpp': [T, ['test_audiospatial', 'test_activation', 'test_audio', 'test_audiowake']],
    'src/core/StateHash.cpp': [T, ['test_determinism', 'test_replay', 'test_simdriver']],
    'src/core/SimulationDriver.cpp': [['test_audiotransport', 'test_simdriver'], ['test_replay', 'test_timecontrol']],
    'src/core/ScriptEngine.cpp': [['test_audiotransport', 'test_scripts'], ['test_scriptabi']],
    'src/core/PlayMode.cpp': [T, ['test_replay', 'test_simdriver']],
    'src/core/RecordingSession.cpp': [T, ['test_replay', 'test_simdriver']],
    'src/core/SceneSerializer.cpp': [T, ['test_serialize', 'test_undo']],
    'src/core/TimeTravelDebugger.cpp': [T, ['test_replay']],
    'src/core/AudioClip.cpp': [['test_audiotransport', 'test_audio'], ['test_activation', 'test_audiospatial']],
    'third_party/stb/stb_vorbis.c': [['test_audio'], ['test_audiotransport']],
    'src/core/FlacDecode.cpp': [['test_audio'], ['test_audiotransport']],
    'src/core/AudioClip.hpp': [['test_audio'], ['test_audiotransport']],
    'src/core/SupersonicApp.cpp': [['test_audiotransport'], ['test_launchoptions', 'test_simdriver']],
}

def sh(cmd, timeout=3000):
    p = subprocess.run(cmd, shell=True, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr

def judge(file, ctest_timeout):
    """Build and run the stages for `file`: (status, failing suites)."""
    for stage in STAGES[file]:
        rc, out = sh('ninja -C build -j2 %s 2>&1 | tail -n 30' % ' '.join(stage), timeout=3000)
        if 'FAILED' in out or 'error:' in out:
            return 'does not compile', []
        regex = '^(' + '|'.join(stage) + ')$'
        # ctest's own --timeout does NOT override a test's TIMEOUT property (300 s here), so `timeout` ends ctest after the limit, and whatever test binary of THIS scratch
        # tree is left running is killed by its path (nothing else is matched).
        out_file = '/tmp/%s-judge-%d.out' % (TAG, os.getpid())
        rc, _ = sh("timeout -k 3 %d ctest --test-dir build -R '%s' --timeout %d > %s 2>&1" % (ctest_timeout + 15, regex, ctest_timeout, out_file), timeout=3000)
        out = open(out_file, errors='replace').read()[-6000:]
        if rc in (124, 137):
            sh("pkill -KILL -f '%s/build/tests/' || true" % ROOT, timeout=60)
            return 'killed', ['timeout']
        failing = sorted(set(re.findall(r'(test_\w+)\s+\.*\s*\*{3}(?:Failed|Exception|Timeout|SEGFAULT|Not Run)', out)))
        failing += [x for x in re.findall(r'\d+ - (test_\w+) \(', out) if x not in failing]
        failing = sorted(set(failing))
        if failing:
            return 'killed', failing
    return 'SURVIVED', []
