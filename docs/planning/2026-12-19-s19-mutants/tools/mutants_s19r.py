# The mutants of the S19 REVIEW pass (19 December 2026): the code and the cases the pass added to c9eb664, and the claims the seven interaction cases hold.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_s19r python3 run_mutants.py WT OUT [ids|all]   (the harness of S13's, from S2's, as S19's first pass used it)
SS = 'src/core/SceneSwitch.cpp'
SR = 'src/core/SceneSerializer.cpp'
IS = 'src/core/InterpolationSystem.cpp'
PM = 'src/core/PlayMode.cpp'
SMH = 'src/core/SceneManager.hpp'
IR = 'src/core/InputRecording.cpp'
EL = 'src/core/EntityLookup.cpp'
DEFAULT_SUITES = ['test_scenemanager', 'test_simdriver', 'test_replay']
REROOT = ['test_scenemanager', 'test_simdriver']
RUN = ['test_scenemanager']
REPLAY = ['test_replay', 'test_scenemanager']
# The suites that existed before the pass and could have seen the claim of an interaction case: a case that is the ONLY one to fail is the case the claim was missing.
WIDE = ['test_scenemanager', 'test_timecontrol', 'test_serialize', 'test_determinism', 'test_lookup', 'test_audiotransport']

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- Finding 1 and 2: a kept entity is re-rooted at the simulation's pose
m('rr-no-putback', SS, '        putTheWorldsPoseBackAlongTheChain(registry, entity);\n        const glm::mat4 world', '        (void)&putTheWorldsPoseBackAlongTheChain;\n        const glm::mat4 world',
  'the re-root reads the frame\'s drawn pose again (the reviewer\'s bug: a hash that depends on the frame alpha)', REROOT)
m('rr-chain-first-only', SS, '        InterpolationSystem::PutWorldPoseBack(registry, current);\n', '        InterpolationSystem::PutWorldPoseBack(registry, current);\n        break;\n',
  'only the entity itself is given its simulation pose back, not the platform it hangs from', REROOT)
m('rr-chain-no-seen', SS, 'seen.size() < kMaxChain && seen.insert(current).second;', 'seen.size() < kMaxChain;',
  'the chain walk does not record the entities it has met (and its bound counts those: a Parent ring is walked for ever)', REROOT)
m('rr-chain-unbounded', SS, '    for (entt::entity current = entity; current != entt::null && registry.valid(current) && seen.size() < kMaxChain && seen.insert(current).second;) {',
  '    (void)kMaxChain;\n    (void)seen;\n    for (entt::entity current = entity; current != entt::null && registry.valid(current);) {',
  'the chain walk has neither the bound nor the seen-set (a ring of parents is walked for ever: a hang)', RUN)
m('rr-no-adopt', SS, '        InterpolationSystem::AdoptPose(registry, entity);\n', '',
  'a kept entity with a hand-made interpolated component is sent back to its old local coordinates by the next tick', REROOT)
m('ad-no-previous-position', IS, 'interp->currentPosition = interp->previousPosition = transform->position;', 'interp->currentPosition = transform->position;',
  'the adopted pose slides from the old position in a frame with no tick before the draw', REROOT)
m('ad-no-previous-rotation', IS, 'interp->currentRotation = interp->previousRotation = transform->rotation;', 'interp->currentRotation = transform->rotation;',
  'the adopted pose slides from the old rotation', REROOT)
m('ad-no-previous-scale', IS, 'interp->currentScale = interp->previousScale = transform->scale;', 'interp->currentScale = transform->scale;',
  'the adopted pose slides from the old scale', REROOT)
m('ad-no-current-position', IS, 'interp->currentPosition = interp->previousPosition = transform->position;', 'interp->previousPosition = transform->position;',
  'the adopted pose is not the simulation\'s current one for the position', REROOT)
m('ad-drawn-stays', IS, 'interp->drawn = false;\n}', '}',
  'the adopted component is still marked as drawn over (the engine-made component\'s write detection)', REROOT)
m('pb-no-interp-guard', IS, '    if (interp == nullptr || transform == nullptr) return;\n    putTheWorldsPoseBack(registry, entity, *interp, *transform);', '    putTheWorldsPoseBack(registry, entity, *interp, *transform);',
  'a plain entity in the chain is dereferenced as an interpolated one (crash)', REROOT)

# ---- Finding 3: a run starts and ends with no failed load on record
m('fl-play-missing', PM, '    forgetTheLastLoad(registry);\n\n    m_state = State::Play;', '    m_state = State::Play;',
  'Play does not forget the last load (Play 2 starts with Play 1\'s failure)', RUN)
m('fl-stop-missing', PM, '    forgetTheLastLoad(registry);                // and so is the load it failed (SceneManager::ForgetLastLoad)\n', '',
  'Stop does not forget the last load', RUN)
m('fl-resume', PM, '    if (m_state == State::Paused) {\n        Resume();', '    if (m_state == State::Paused) {\n        forgetTheLastLoad(registry);\n        Resume();',
  'a Resume (the same run, paused) forgets a load that failed in it', RUN)
m('fl-keeps-flag', SMH, 'void ForgetLastLoad() {\n        m_lastLoadFailed = false;\n        m_lastLoadMessage.clear();\n    }', 'void ForgetLastLoad() {\n        m_lastLoadMessage.clear();\n    }',
  'ForgetLastLoad forgets the sentence and not the answer', RUN)
m('fl-keeps-message', SMH, 'void ForgetLastLoad() {\n        m_lastLoadFailed = false;\n        m_lastLoadMessage.clear();\n    }', 'void ForgetLastLoad() {\n        m_lastLoadFailed = false;\n    }',
  'ForgetLastLoad forgets the answer and not the sentence', RUN)

# ---- Finding 6 and 9: a replay's load line says only a path it can read back
m('ir-cr-kept', IR, "if (c == '\\r' || c == '\\n') c = '?';", "if (c == '\\n') c = '?';",
  'a CR in a load path is written as it is (a file the reader refuses)', REPLAY)
m('ir-lf-kept', IR, "if (c == '\\r' || c == '\\n') c = '?';", "if (c == '\\r') c = '?';",
  'an LF in a load path is written as it is', REPLAY)
m('ir-blank-written', IR, '    if (path.find_first_not_of(" \\t") == std::string::npos) return "?";\n    return path;', '    return path;',
  'a blank or empty path is written as it is (a line the reader now refuses)', REPLAY)
m('ir-blank-empty', IR, 'if (path.find_first_not_of(" \\t") == std::string::npos) return "?";', 'if (path.find_first_not_of(" \\t") == std::string::npos) return "";',
  'a blank path is written as nothing', REPLAY)
m('ir-blank-spaces-only', IR, 'if (path.find_first_not_of(" \\t") == std::string::npos) return "?";', 'if (path.find_first_not_of(" ") == std::string::npos) return "?";',
  'a path of tabs only is written as it is', REPLAY)
m('ir-parse-accepts-blank', IR, '                if (path.find_first_not_of(" \\t") == std::string::npos) return fail(lineNumber, "a load needs the path of the scene it opened");\n', '',
  'a load of a path of spaces is accepted (`load 5 switch   `)', REPLAY)
m('ir-parse-blank-spaces-only', IR, 'if (path.find_first_not_of(" \\t") == std::string::npos) return fail(lineNumber, "a load needs the path of the scene it opened");', 'if (path.find_first_not_of(" ") == std::string::npos) return fail(lineNumber, "a load needs the path of the scene it opened");',
  'a load of a path of tabs is accepted', REPLAY)
# ---- Finding 8: the shear a re-root cannot keep is said
m('sh-no-warn', SS, 'if (!(difference <= kShearTolerance * magnitude)) {', 'if (false) {', 'the shear is never reported', RUN)
m('sh-always-warn', SS, 'if (!(difference <= kShearTolerance * magnitude)) {', 'if (true) {', 'every re-root is reported', RUN)
m('sh-tolerance-huge', SS, 'constexpr float kShearTolerance = 1e-3f;', 'constexpr float kShearTolerance = 1e3f;', 'the tolerance is so wide that the reviewer\'s shear (2.9) is inside it', RUN)
m('sh-tolerance-zero', SS, 'constexpr float kShearTolerance = 1e-3f;', 'constexpr float kShearTolerance = 0.0f;', 'the tolerance is nothing: float error of the decomposition is reported', RUN)
m('sh-tolerance-1e-1', SS, 'constexpr float kShearTolerance = 1e-3f;', 'constexpr float kShearTolerance = 1e-1f;', 'the tolerance is a tenth of the placement\'s largest term', RUN)
m('sh-translation-column', SS, 'for (int column = 0; column < 3; ++column) {\n                for (int row = 0; row < 3; ++row) {\n                    difference', 'for (int column = 0; column < 4; ++column) {\n                for (int row = 0; row < 3; ++row) {\n                    difference',
  'the translation column is compared too (exact either way, so a difference there would be the re-root\'s own error)', RUN)
m('sh-one-column', SS, 'for (int column = 0; column < 3; ++column) {\n                for (int row = 0; row < 3; ++row) {\n                    difference', 'for (int column = 0; column < 1; ++column) {\n                for (int row = 0; row < 3; ++row) {\n                    difference',
  'only the first column of the 3x3 is compared (a turn about x under a parent stretched in x and y leaves it exact and shears the other two)', RUN)
m('sh-no-magnitude', SS, 'magnitude = std::max(magnitude, std::fabs(world[column][row]));', '(void)magnitude;',
  'the tolerance is relative to 1 and not to the placement\'s largest term', RUN)
m('sh-info-line-lost', SS, '        SUPERSONIC_LOG_INFO("SceneSwitch") << nameOf(registry, entity) << " is kept and its parent is not: it is a root now, at the world placement it had." << std::endl;\n\n        // WHAT A TRANSFORM', '\n        // WHAT A TRANSFORM',
  'the Info line of a re-root is dropped when the shear check was added', RUN)

# ---- Finding 4: what a Switch does with ids
m('id-counter-back', SR, '    if (mint && !switching) {', '    if (mint) {', 'a Switch puts the counter back to the file\'s, as a Replace does', RUN)
m('id-kept-id-honoured', SR, 'if (switching && plan.reserved.count(fileId) != 0) {', 'if (switching && false && plan.reserved.count(fileId) != 0) {',
  'a file entity that asks for the id a kept entity holds is given it (two entities with one id)', RUN)

# ---- Finding 5: the claims the interaction cases hold, made false one at a time
m('ix-dial-not-reset', SR, 'if (auto* dial = registry.ctx().find<TimeControl>()) dial->ResetRequests();', 'if (auto* dial = registry.ctx().find<TimeControl>()) (void)dial;',
  'S7: a hit-stop, a hold, a pause and a slow scale of the scene that was left reach the one that opens (any load)', WIDE)
m('ix-dial-keeps-hitstop', SR, 'if (auto* dial = registry.ctx().find<TimeControl>()) dial->ResetRequests();', 'if (auto* dial = registry.ctx().find<TimeControl>()) { const float held = dial->hitStopRemaining; dial->ResetRequests(); dial->hitStopRemaining = held; }',
  'S7: only the hit-stop survives the load', WIDE)
m('ix-ledger-not-reset', SR, '        AudioLedger::Reset(registry);\n', '', 'Audio: the ledger of a script\'s sounds goes on into the next scene', WIDE)
m('ix-kept-voice-forgotten', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);',
  'for (const entt::entity entity : plan.kept) { InterpolationSystem::Snap(registry, entity); if (auto* source = registry.try_get<AudioSourceComponent>(entity)) source->voice = 0xFFFFFFFFu; }',
  'Audio: a kept source forgets its voice (and the next Update starts another)', WIDE)
m('ix-script-state-cleared', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);',
  'for (const entt::entity entity : plan.kept) { InterpolationSystem::Snap(registry, entity); if (auto* script = registry.try_get<ScriptComponent>(entity)) script->state.clear(); }',
  'S27: a kept script loses its state (an effect starts its life again)', WIDE)
m('ix-rig-target-cleared', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);',
  'for (const entt::entity entity : plan.kept) { InterpolationSystem::Snap(registry, entity); if (auto* follow = registry.try_get<CameraFollowComponent>(entity)) follow->target = EntityRef{}; }',
  'S16: a kept camera rig loses its target', WIDE)
m('ix-socket-owner-cleared', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);',
  'for (const entt::entity entity : plan.kept) { InterpolationSystem::Snap(registry, entity); if (auto* attach = registry.try_get<BoneAttachComponent>(entity)) attach->skinned = EntityRef{}; }',
  'S18: a kept socket loses the entity it follows', WIDE)
m('ix-kept-groups-cleared', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);',
  'for (const entt::entity entity : plan.kept) { InterpolationSystem::Snap(registry, entity); registry.remove<GroupsComponent>(entity); }',
  'S6: a kept entity loses its groups', WIDE)
m('ix-lookup-order-desc', EL, 'return keyOf(registry, a) < keyOf(registry, b);', 'return keyOf(registry, b) < keyOf(registry, a);',
  'S6: several-entity answers come back in descending canonical order', WIDE)
m('ix-lookup-findbyname-last', EL, 'if (best == entt::null || key < bestKey) {', 'if (best == entt::null || bestKey < key) {',
  'S6: FindByName answers the entity with the GREATEST key', WIDE)
m('ix-descendants-dropped', SS, 'if (anchored) kept.insert(member); else rejected.insert(member);', 'if (anchored && member == start) kept.insert(member); else rejected.insert(member);',
  'S5: only the child of a kept root stays, not the grandchildren', WIDE)
m('ix-prefab-root-only', SS, '    for (const entt::entity entity : registry.view<PersistOnLoadComponent>()) kept.insert(entity);\n    if (kept.empty()) return kept;\n', '    for (const entt::entity entity : registry.view<PersistOnLoadComponent>()) kept.insert(entity);\n    if (kept.empty()) return kept;\n    return kept;\n',
  'S5: the tag keeps only the entities that carry it, not what hangs from them', WIDE)
