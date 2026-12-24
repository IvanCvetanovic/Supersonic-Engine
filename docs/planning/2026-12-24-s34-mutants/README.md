# S34 (audio diagnostics): the planted faults

24 December 2026, on the tip of `cloud/b3` after step 5. Eight faults, each ONE textual change to one file, built in the lane's own Release tree (`-DSUPERSONIC_WERROR=ON`), run against the one gate that
can see it, then reverted. `patches/<id>.patch` is each as `git diff`; `mutate.py <build tree> [id ...]` plants them again. All eight are killed.

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| m1 | core/AudioMixer.cpp | the meter reads the sum before the clamp | test_mixer |
| m2 | core/AudioMixer.cpp | a block with no voice leaves the meter as the last one set it | test_mixer |
| m3 | core/AudioMixer.cpp | the longest block is never kept | test_mixer |
| m4 | core/AudioReadout.cpp | the voice rows are not cut at the limit | test_audio |
| m5 | core/PerfOverlay.cpp | the report has a `Sound:` section with nothing to say | test_gameruntime |
| m6 | core/SupersonicApp.cpp | `--audio-stats` is ignored | tools/verify-no-audio.sh |
| m7 | core/AudioMixer.cpp | a voice in a paused group is shown playing | test_mixer |
| m8 | core/AudioMixer.cpp | asking for a snapshot waits for the audio thread | test_mixer |

What no fault here can reach: the four device backends' own counters (ALSA's underruns, XAudio2's glitches and latency, AAudio and CoreAudio's callbacks) are read from a device, and no suite has one. The
editor's SOUND section is looked at, not tested.
