# Shared by run_mutants.py and sweep.py (S10): which suites are built and run for a mutant of which file, in stages. A mutant is KILLED by the first stage that
# fails, so a defect the mixer's own suite sees costs one build and one run; only a survivor of the first stage pays for the second. The suites are ctest names
# and ninja targets alike.
import subprocess, os, re

ROOT = os.environ.get('WT', '/tmp/w1-mut-s10')

MIXER = ['test_mixer']
MIXER_REST = ['test_audiospatial', 'test_audio', 'test_activation', 'test_audiowake', 'test_audiostreamkeeper']
STAGES = {
    'src/core/AudioMixer.cpp': [MIXER, MIXER_REST],
    'src/core/AudioMixer.hpp': [MIXER, MIXER_REST],
    'src/core/AudioEngine.cpp': [['test_audio', 'test_audiospatial'], ['test_mixer', 'test_activation', 'test_audiowake', 'test_audiostreamkeeper', 'test_launchoptions']],
    'src/core/AudioSystem.cpp': [['test_audiospatial'], ['test_activation', 'test_audio', 'test_audiowake', 'test_mixer']],
    'src/core/ComponentCodec.cpp': [['test_serialize'], ['test_undo', 'test_audiospatial']],
    'src/core/LaunchOptions.cpp': [['test_launchoptions'], ['test_audio']],
    'src/core/SupersonicApp.cpp': [['test_launchoptions'], ['test_activation']],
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
        # ctest's own --timeout does NOT override a test's TIMEOUT property (300 s here), so a deletion that makes a loop endless held the run for five minutes.
        # `timeout` ends ctest after the limit, and whatever test binary of THIS scratch tree is left running is killed by its path (nothing else is matched).
        out_file = '/tmp/s10-judge-%d.out' % os.getpid()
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
