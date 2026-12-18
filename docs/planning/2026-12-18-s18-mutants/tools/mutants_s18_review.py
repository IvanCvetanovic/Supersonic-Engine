# The mutants of the REVIEW PASS of S18 (card S18, branch `wave3/b`, 18 December 2026): what the fixes of that pass changed or pinned, each one edit of one place.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_s18_review python3 run_mutants.py WT OUT [ids|all]   (the harness of mutants_s18.py; the suites run from the worktree root)
SV = 'src/core/SpriteEvents.cpp'
SE = 'src/core/ScriptEngine.cpp'
SK = 'src/core/SocketSystem.cpp'
TW = 'src/core/TweenSystem.cpp'
AS = 'src/core/AnimationSystem.cpp'
CC = 'src/core/ComponentCodec.cpp'
DEFAULT_SUITES = ['test_sprite', 'test_skeletal', 'test_tween', 'test_scriptabi', 'test_undo']
SPRITE = ['test_sprite', 'test_simdriver', 'test_scriptabi']
PICKER = ['test_skeletal']
UNDO = ['test_undo', 'test_sprite', 'test_skeletal', 'test_serialize']

M = []

def mut(id, file, old, new, what, suites=None, build=None):
    d = {'id': id, 'file': file, 'old': old, 'new': new, 'what': what}
    if suites: d['suites'] = suites
    if build: d['build'] = build
    M.append(d)

# --- the sprite event list in the entities' own order (finding 12a) -------------------------------------------------
mut('r1-sprite-sort-removed', SV, 'if (events->sprite.size() > 1) {', 'if (false) {',
    'the list is in the view\'s order again, which is a property of how the components were added', SPRITE)
mut('r1-sprite-sort-handle-order', SV, 'return EntityIds::Before(registry, a.entity, b.entity); });', 'return a.entity < b.entity; });',
    'sorted by the registry handle and not by the stable id: the order is still a property of how the entities were made', SPRITE)
mut('r1-sprite-sort-reversed', SV, 'return EntityIds::Before(registry, a.entity, b.entity); });', 'return EntityIds::Before(registry, b.entity, a.entity); });',
    'the entities\' order, backwards', SPRITE)
mut('r1-sprite-sort-unstable', SV, 'std::stable_sort(events->sprite.begin(), events->sprite.end(),', 'std::sort(events->sprite.begin(), events->sprite.end(),',
    'one entity\'s events may come out of the order they fired in (std::sort is insertion sort under sixteen elements, which is stable by accident)', SPRITE)

# --- the animation block's event record carries nothing of a skeletal entry (findings 1 and 5) ----------------------
mut('r2-event-record-clip', SE, 'out->clip = 0;', 'out->clip = 7;',
    'the record\'s clip field is no longer zero (it was a skeletal entry\'s)', ['test_scriptabi', 'test_scripts'])
mut('r2-event-record-time', SE, 'out->time = 0.0f;', 'out->time = 1.5f;',
    'the record\'s time field is no longer zero', ['test_scriptabi', 'test_scripts'])
mut('r2-event-record-reserved', SE, 'out->reserved = 0;', 'out->reserved = 9;',
    'the record\'s reserved word is not zero', ['test_scriptabi', 'test_scripts'])

# --- the joint picker's rule (finding 12b) ------------------------------------------------------------------------
mut('r3-picker-duplicate-targetable', SK, '} else if (first == static_cast<int>(index)) {', '} else if (true) {',
    'a later joint of a name an earlier one has can be chosen (and writes a name that reaches the first)', PICKER)
mut('r3-picker-duplicate-same-label', SK, 'choice.label = name + " (joint " + std::to_string(index) + ", the same name as joint " + std::to_string(first) + ")";', 'choice.label = name;',
    'two joints of one name are listed under one label (one ImGui id)', PICKER)
mut('r3-picker-unnamed-targetable', SK, 'choice.label = "(unnamed joint " + std::to_string(index) + ")";', 'choice.label = "(unnamed joint " + std::to_string(index) + ")"; choice.targetable = true;',
    'a joint with no name can be chosen, and choosing it writes the empty name, which finds nothing', PICKER)
mut('r3-picker-unnamed-label-empty', SK, 'choice.label = "(unnamed joint " + std::to_string(index) + ")";', 'choice.label = "";',
    'a joint with no name is an empty row with nothing to see', PICKER)
mut('r3-picker-first-not-targetable', SK, 'choice.label = name;\n        choice.targetable = true;', 'choice.label = name;',
    'the first joint of a name cannot be chosen: nothing can', PICKER)
mut('r3-picker-out-of-range-chosen', SK, 'choice.label = "(no joint " + std::to_string(index) + ")";\n        return choice;', 'choice.label = "(no joint " + std::to_string(index) + ")";\n        choice.targetable = true;\n        return choice;',
    'an index past the joints can be chosen', PICKER)

# --- what the tween's id and finished flag really do (finding 9) --------------------------------------------------
mut('r4-finished-erased-while-off', TW, 'if (anyInactive && !Activation::IsActive(registry, entity)) continue;',
    'if (anyInactive && !Activation::IsActive(registry, entity)) { auto& off = view.get<TweenComponent>(entity); off.tweens.erase(std::remove_if(off.tweens.begin(), off.tweens.end(), [](const Tween& tween) { return tween.finished; }), off.tweens.end()); continue; }',
    'a finished tween on a switched-off entity is taken away (the header said it was seen "no later" than the next tick); the entity does not advance either way', ['test_tween'])
mut('r4-stop-keeps-empty-component', TW, 'if (component->tweens.empty()) registry.remove<TweenComponent>(entity);', 'if (component->tweens.empty() && id != 0) registry.remove<TweenComponent>(entity);',
    'stopping every tween of an entity (id 0) leaves an empty component behind, so the next id continues the count and the entity hashes as one that tweens', ['test_tween', 'test_scriptabi'])

# --- a clip that plays once reports its finish with no sidecar (finding 8) ----------------------------------------------
mut('r5-skeletal-skip-every-empty-clip', AS, 'if (clip->events.empty() && animator.loop) continue;', 'if (clip->events.empty()) continue;',
    'a clip with no keys is skipped whether or not it loops: a non-looping clip with no sidecar no longer reports its finish', ['test_skeletal'])

# --- the codecs, through the editor's history and the Play snapshot (finding 12c) -----------------------------------------
mut('r6-codec-sprite-events-not-written', CC, 'if (!track->events.empty()) {', 'if (false) {',
    'a flipbook\'s event keys are not written: lost by a save, an undo and a Play/Stop', UNDO)
mut('r6-codec-boneattach-target-not-written', CC, 'if (attach->skinned.id != EntityIds::kNone) out << indent << "  \\"Skinned\\": " << attach->skinned.id << ",\\n";', 'if (false) out << indent << "  \\"Skinned\\": " << attach->skinned.id << ",\\n";',
    'a socket\'s target is not written: after an undo the prop follows its parent in the hierarchy, or nothing', UNDO)
mut('r6-codec-boneattach-joint-not-read', CC, 'attach.joint = b["Joint"].AsString();', 'attach.joint = "";',
    'a socket\'s joint is not read back', UNDO)
mut('r6-codec-boneattach-scale-default', CC, 'attach.offsetScale = readVec3(b["Scale"], glm::vec3(1.0f));', 'attach.offsetScale = readVec3(b["Scale"], glm::vec3(0.0f));',
    'a socket\'s offset scale with no key reads as zero, which makes the prop vanish', UNDO)

# --- the timing test of the world position's walk (finding 4) -----------------------------------------------------------
mut('r7-worldpos-walk-quadratic', SE, 'if (chain.size() <= kLinearScanLimit) {', 'if (true) {',
    'the cycle guard rescans the whole chain for every ancestor again: the square of the depth, which the test is there to see (and must still see after it repeats a measurement)', ['test_scriptabi'])
