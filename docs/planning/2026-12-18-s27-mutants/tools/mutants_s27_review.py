# The mutants of the S27 review pass (19 December 2026): the fixes the review's findings asked for, each tried to be wrong one way at a time.
#   - the drain's ordinal is counted per (cue, key, clock, TICK) and not per drain         (au-ord-*)
#   - Effects::tickSecondsOf reads the tick as the driver does                              (tk-*)
#   - the Inspector's Cue field is applied on Enter or when left, not at every key; Retry   (in-*)
#   - a timed effect through the real driver, at four frame cadences and under the dial    (dr-*)
# Same format and harness as mutants_s27.py:  MUTANTS_MODULE=mutants_s27_review python3 run_mutants.py WT OUT [ids|all]
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` occurs EXACTLY ONCE in its file as the run begins.
AU = 'src/core/AudioSystem.cpp'
EF = 'src/core/Effects.cpp'
IN = 'src/editor/InspectorPanel.cpp'
DEFAULT_SUITES = ['test_feedback']
FB = ['test_feedback']

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- The drain's ordinal: the n-th sound of (cue, key, TICK)
MATCH = 'if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter &&\n                (request.frameCounter || entry.counter == request.counter)) {'
m('au-ord-per-drain', AU, MATCH, 'if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter) {', 'the ordinal counts the sounds of a DRAIN again: two ticks a frame batched are sounds 0 and 1 and the later tick draws another variant', FB)
m('au-ord-counter-always', AU, '(request.frameCounter || entry.counter == request.counter)) {', 'entry.counter == request.counter) {', 'a frame request is counted per its counter field too (the app gives every one the counter 0, so no input of the engine tells it from the original)', FB)
m('au-ord-counter-never', AU, '(request.frameCounter || entry.counter == request.counter)) {', '(request.frameCounter && entry.counter == request.counter)) {', 'a sprite request never matches an earlier one of its tick: every sound of a tick is its sound 0', FB)
m('au-ord-stored-zero', AU, 'seen.push_back({cue->id, request.key, request.frameCounter, request.counter, 1});', 'seen.push_back({cue->id, request.key, request.frameCounter, 0, 1});', 'the tally remembers no tick: the second sound of a tick starts a new tally and is its sound 0 again', FB)
m('au-ord-key-ignored', AU, 'if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter &&', 'if (entry.cue == cue->id && entry.frameCounter == request.frameCounter &&', 'two entities that sound one cue on one tick share a count: the second is its sound 1', FB)
m('au-ord-cue-ignored', AU, 'if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter &&', 'if (entry.key == request.key && entry.frameCounter == request.frameCounter &&', 'two cues of one entity on one tick share a count', FB)
m('au-ord-clock-ignored', AU, 'if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter &&', 'if (entry.cue == cue->id && entry.key == request.key &&', 'a tick request and a frame request of one cue and key share a count', FB)
m('au-ord-from-one', AU, 'ordinal = entry.count++;', 'ordinal = ++entry.count;', 'the second sound of a tick is its sound 2 and the first of a repeat is 1', FB)
m('au-ord-count-start', AU, 'seen.push_back({cue->id, request.key, request.frameCounter, request.counter, 1});', 'seen.push_back({cue->id, request.key, request.frameCounter, request.counter, 0});', 'the second sound of a tick is its sound 0 again', FB)

# ---- Effects::tickSecondsOf: the tick as the driver reads it (SimulationDriver::Simulate: a step that is not above zero is the default tick)
TICK = 'return clock && clock->fixedDelta > 0.0f ? clock->fixedDelta : kDefaultGameTick;'
m('tk-no-fallback', EF, TICK, 'return clock ? clock->fixedDelta : kDefaultGameTick;', 'a clock whose step is not a positive number is read raw (the first form)', FB)
m('tk-ge', EF, TICK, 'return clock && clock->fixedDelta >= 0.0f ? clock->fixedDelta : kDefaultGameTick;', 'a step of exactly 0 is read as 0', FB)
m('tk-nan', EF, TICK, 'return clock && !(clock->fixedDelta <= 0.0f) ? clock->fixedDelta : kDefaultGameTick;', 'a NaN step is read as a NaN', FB)
m('tk-negative', EF, TICK, 'return clock && clock->fixedDelta != 0.0f ? clock->fixedDelta : kDefaultGameTick;', 'a negative step is read as itself', FB)
m('tk-default', EF, TICK, 'return clock && clock->fixedDelta > 0.0f ? clock->fixedDelta : 1.0f / 30.0f;', 'the fallback is another tick than the driver\'s (1/30, not 1/60)', FB)
m('tk-always-default', EF, TICK, '(void)clock;\n    return kDefaultGameTick;', 'the clock is never read (a world at 1/50 is counted at 1/60)', FB)

# ---- The Inspector's path box and its Retry Load
BOX = 'if (entered || ImGui::IsItemDeactivatedAfterEdit()) {'
m('in-per-key', IN, BOX, 'if (entered || true) {', 'the box applies at every key (the first form of the Cue field)', FB)
m('in-no-leave', IN, BOX, 'if (entered) {', 'the box is applied on Enter only: clicking away drops the edit', FB)
m('in-no-enter', IN, BOX, 'if ((entered && false) || ImGui::IsItemDeactivatedAfterEdit()) {', 'the box is applied when left only (Enter also leaves a box that returns true on Enter, so no input tells it from the original if it survives)', FB)
m('in-edit-in-place', IN, '    std::string text = path;\n    bool changed = false;', '    std::string& text = path;\n    bool changed = false;', 'the box edits the component\'s own string: every key is the path, and nothing reports a change', FB)
m('in-no-resize', IN, 'ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,\n                                          &resizeLayerName, &text);', 'ImGuiInputTextFlags_EnterReturnsTrue,\n                                          nullptr, nullptr);', 'a path longer than the buffer is cut when it is edited', FB)
m('in-unchanged-reports', IN, '        if (path != text) {\n            path = text;\n            changed = true;\n        }', '        path = text;\n        changed = true;', 'leaving a box that was only clicked into reports a change (an undo step for nothing)', FB)
m('in-cue-flag', IN, 'if (drawPathBox("Cue", audio.cue)) {\n                audio.failedToLoad = false;\n            }', 'if (drawPathBox("Cue", audio.cue)) {\n            }', 'a path that is edited after a failure keeps the failure flag: the new cue is not asked for', FB)
m('in-retry-flag', IN, 'if (ImGui::Button("Retry Load")) {\n                    audio.failedToLoad = false;', 'if (ImGui::Button("Retry Load")) {', 'Retry Load does not clear the failure', FB)
m('in-retry-forget', IN, 'if (SoundCueLibrary* library = SoundCueLibrary::Find(registry)) library->Forget(audio.cue);', '(void)registry;', 'Retry Load clears the flag and the library goes on answering that the cue is missing', FB)

# ---- A timed effect through the real driver (the dial, not the effect, is what these touch: a held tick must not age an effect)
TC = 'src/core/TimeControl.cpp'
DRV = ['test_feedback', 'test_timecontrol', 'test_simdriver']
m('dr-hold-runs-scripts', TC, 'plan.runScripts = false;', 'plan.runScripts = true;', 'a held tick runs the scripts: the effect ages through a hold and ends on the same tick as with none', DRV)
m('dr-hold-runs-sprites', TC, 'plan.runSprites = false;', 'plan.runSprites = true;', 'a held tick runs the sprite block (and with it the glue): an event is dispatched on a tick that passes no world time', DRV)
