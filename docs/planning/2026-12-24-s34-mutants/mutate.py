# The planted faults of S34. Run from the checkout's root with a built tree:  python3 docs/planning/2026-12-24-s34-mutants/mutate.py build-w [id ...]
# Each fault is one textual change to one file; it is built, its suite (or tool) is run, the change is written to patches/<id>.patch and reverted.
import pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
HERE = pathlib.Path(__file__).resolve().parent

MUTANTS = [
    ("m1", "src/core/AudioMixer.cpp", "the meter reads the sum before the clamp", [
        ("""    for (size_t i = 0; i < samples; ++i) {
        const float sample = out[i];
        out[i] = (sample != sample)""", """    meterLocked(out, frames);
    for (size_t i = 0; i < samples; ++i) {
        const float sample = out[i];
        out[i] = (sample != sample)"""),
        ("""    // Of the output as it stands, after the clamp (S34). Reading only: no sample is changed.
    meterLocked(out, frames);
""", "")], "test_mixer"),
    ("m2", "src/core/AudioMixer.cpp", "a block with no voice leaves the meter as the last one set it", [
        ("""        // The buffer is silence, and the meter says this block and not the last one.
        meterLocked(out, frames);
""", "")], "test_mixer"),
    ("m3", "src/core/AudioMixer.cpp", "the longest block is never kept", [
        ("    m_cost.maxNanos = std::max(m_cost.maxNanos, nanos);\n", "")], "test_mixer"),
    ("m4", "src/core/AudioReadout.cpp", "the voice rows are not cut at the limit", [
        ("std::min(maxVoiceRows, diagnostics.voices.size())", "std::max(maxVoiceRows - maxVoiceRows, diagnostics.voices.size())")], "test_audio"),
    ("m5", "src/core/PerfOverlay.cpp", "the report has a Sound: section with nothing to say", [
        ("    if (!environment.audio.empty()) {\n        report +=", "    if (true) {\n        report +=")], "test_gameruntime"),
    ("m6", "src/core/SupersonicApp.cpp", "--audio-stats is ignored", [
        ("if (m_options.audioStats) {", "if (false && m_options.audioStats) {")], "verify-no-audio"),
    ("m7", "src/core/AudioMixer.cpp", "a voice in a paused group is shown playing", [
        ("row.paused = voice.pause.to == 0.0f || m_groupPause[voice.group].to == 0.0f || m_groupPause[AudioGroups::Master].to == 0.0f;",
         "row.paused = voice.pause.to == 0.0f;")], "test_mixer"),
    ("m8", "src/core/AudioMixer.cpp", "asking for a snapshot waits for the audio thread", [
        ("""    std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return false;
""", "    std::unique_lock<std::mutex> lock(m_mutex);\n")], "test_mixer"),
]


def run(command, cwd, limit):
    try:
        done = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=limit)
        return done.returncode, (done.stdout + done.stderr)
    except subprocess.TimeoutExpired:
        return 124, "timed out"


def main():
    tree = ROOT / sys.argv[1]
    wanted = set(sys.argv[2:])
    for ident, name, what, changes, gate in MUTANTS:
        if wanted and ident not in wanted:
            continue
        path = ROOT / name
        original = path.read_text()
        text = original
        for old, new in changes:
            assert text.count(old) == 1, (ident, old[:50], text.count(old))
            text = text.replace(old, new)
        try:
            path.write_text(text)
            (HERE / "patches" / f"{ident}.patch").write_text(
                subprocess.run(["git", "diff", "--", name], cwd=ROOT, capture_output=True, text=True).stdout)
            target = "SupersonicEngine" if gate == "verify-no-audio" else gate
            code, out = run(["ninja", "-C", str(tree), "-j", "2", target], ROOT, 900)
            if code != 0:
                print(f"{ident}: DID NOT BUILD: {what}")
                continue
            if gate == "verify-no-audio":
                code, out = run(["bash", "tools/verify-no-audio.sh", "--exe", str(tree / "SupersonicEngine")], ROOT, 600)
            else:
                code, out = run([str(tree / "tests" / gate)], tree / "tests", 60)
            told = [l for l in out.splitlines() if "FAIL" in l or "failures" in l or "timed out" in l]
            print(f"{ident}: {'KILLED' if code != 0 else 'ALIVE'} by {gate} (exit {code}): {what}")
            for line in told[:2]:
                print("     ", line.strip()[:170])
        finally:
            path.write_text(original)


main()
