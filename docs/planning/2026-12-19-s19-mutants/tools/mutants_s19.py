# The mutants of S19 (scene switching with persistent state): the globals store and its hash term, the Switch rules (who is kept, where kept entities go, the file's ids), the load
# that the scene manager publishes and remembers, the replay file's `load` line and the recording session that compares it, the run tick, and the script ABI's globals block with the
# sample LevelSwitchScript.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_s19 python3 run_mutants.py WT OUT [ids|all]   (the harness of S13's, from S2's, as S27 used it)
GS = 'src/core/GlobalState.cpp'
SH = 'src/core/StateHash.cpp'
SS = 'src/core/SceneSwitch.cpp'
SR = 'src/core/SceneSerializer.cpp'
SM = 'src/core/SceneManager.cpp'
RS = 'src/core/RecordingSession.cpp'
IR = 'src/core/InputRecording.cpp'
SD = 'src/core/SimulationDriver.cpp'
SX = 'src/core/SimulationHost.cpp'
GB = 'src/core/ScriptGlobalsBlock.cpp'
SE = 'src/core/ScriptEngine.cpp'
CC = 'src/core/ComponentCodec.cpp'
SP = 'plugins/sample_scripts/SampleScripts.cpp'
DEFAULT_SUITES = ['test_scenemanager', 'test_serialize', 'test_undo', 'test_determinism', 'test_replay', 'test_simdriver', 'test_scriptabi', 'test_scripts']
STORE = ['test_scenemanager', 'test_serialize', 'test_undo', 'test_determinism', 'test_scriptabi']
SWITCH = ['test_scenemanager', 'test_serialize', 'test_undo', 'test_determinism', 'test_scripts']
RECORD = ['test_replay', 'test_simdriver', 'test_scenemanager', 'test_determinism']
BLOCK = ['test_scriptabi', 'test_scripts']

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- The store: what it accepts
m('gs-name-empty', GS, 'if (name.empty() || name.size() > kMaxNameBytes) return false;', 'if (name.size() > kMaxNameBytes) return false;', 'an empty name is a name', STORE)
m('gs-name-max', GS, 'if (name.empty() || name.size() > kMaxNameBytes) return false;', 'if (name.empty() || name.size() >= kMaxNameBytes) return false;', 'the longest name is one byte short of 64', STORE)
m('gs-name-del', GS, 'if (byte < 0x20 || byte == 0x7f) return false;', 'if (byte < 0x20) return false;', 'the DEL byte is allowed in a name', STORE)
m('gs-name-space', GS, 'if (byte < 0x20 || byte == 0x7f) return false;', 'if (byte <= 0x20 || byte == 0x7f) return false;', 'a space is a control character', STORE)
m('gs-nonfinite', GS, 'if (!std::isfinite(value)) return SetResult::NotFinite;', 'if (std::isnan(value)) return SetResult::NotFinite;', 'an infinity is a number', STORE)
m('gs-full-float', GS, 'if (m_floats.size() >= kMaxEntries) return SetResult::Full;', 'if (m_floats.size() > kMaxEntries) return SetResult::Full;', 'a store holds 257 numbers', STORE)
m('gs-full-string', GS, 'if (m_strings.size() >= kMaxEntries) return SetResult::Full;', 'if (m_strings.size() > kMaxEntries) return SetResult::Full;', 'a store holds 257 strings', STORE)
m('gs-replace-float', GS, 'found->second = value;\n        return SetResult::Ok;', '(void)found;\n        return SetResult::Ok;', 'a second set of a number answers Ok and keeps the first value', STORE)
m('gs-replace-string', GS, 'found->second.assign(value.data(), value.size());', '(void)found;', 'a second set of a string answers Ok and keeps the first value', STORE)
m('gs-string-max', GS, 'if (value.size() > kMaxStringBytes) return SetResult::TooLong;', 'if (value.size() >= kMaxStringBytes) return SetResult::TooLong;', 'the longest string is one byte short of 1024', STORE)
m('gs-has-float', GS, 'bool GlobalState::HasFloat(std::string_view name) const { return m_floats.find(name) != m_floats.end(); }', 'bool GlobalState::HasFloat(std::string_view name) const { return !m_floats.empty() && !name.empty(); }', 'a number is there when any number is', STORE)
m('gs-clear-floats', GS, 'm_floats.clear();\n    m_strings.clear();', 'm_strings.clear();', 'Clear leaves the numbers', STORE)
m('gs-clear-strings', GS, 'm_floats.clear();\n    m_strings.clear();', 'm_floats.clear();', 'Clear leaves the strings', STORE)

# ---- The store: what the hash folds
m('gs-fold-counts', GS, 'out.U64(static_cast<uint64_t>(m_floats.size()));\n    out.U64(static_cast<uint64_t>(m_strings.size()));\n', '', 'the number of entries of each kind is not folded', STORE)
m('gs-fold-name', GS, 'one.Text(name);\n        one.F32(value);', 'one.F32(value);', 'a number\'s name is not folded', STORE)
m('gs-fold-value', GS, 'one.Text(name);\n        one.F32(value);', 'one.Text(name);', 'a number\'s value is not folded', STORE)
m('gs-fold-add', GS, 'numbers += one.Value();', 'numbers ^= one.Value();', 'the numbers are combined by xor and not by sum', STORE)
m('gs-fold-seed', GS, 'StateHash::Mixer one(0x84222325cbf29ce4ull);', 'StateHash::Mixer one(0xcbf29ce484222325ull);', 'a string and a number start from one seed', STORE)
m('gs-fold-str-namelen', GS, 'one.U64(static_cast<uint64_t>(name.size()));', '', 'a string entry does not fold its name\'s length', STORE)
m('gs-fold-str-value', GS, 'one.Text(value);\n        one.U64(static_cast<uint64_t>(value.size()));', 'one.U64(static_cast<uint64_t>(value.size()));', 'a string\'s bytes are not folded (only their count)', STORE)
m('gs-fold-str-vallen', GS, 'one.Text(value);\n        one.U64(static_cast<uint64_t>(value.size()));', 'one.Text(value);', 'a string\'s length is not folded', STORE)
m('gs-fold-numbers-out', GS, 'out.U64(numbers);', '', 'the sum of the numbers is not folded', STORE)
m('gs-fold-strings-out', GS, 'out.U64(strings);', '', 'the sum of the strings is not folded', STORE)

# ---- The hash terms of the registry
m('sh-globals-guard', SH, 'globals != nullptr && !globals->Empty()', 'globals != nullptr', 'a store that exists and is empty is hashed (a registry that set one global and cleared it hashes otherwise)', STORE)
m('sh-globals-domain', SH, 'Mixer folded(mix(kSeed, &kGlobalsDomain, sizeof(kGlobalsDomain)));', 'Mixer folded(kSeed);', 'the globals term has no domain word', STORE)
m('sh-globals-mix', SH, 'globals->FoldInto(folded);\n        const uint64_t value = folded.Value();\n        hash = mix(hash, &value, sizeof(value));', 'globals->FoldInto(folded);\n        const uint64_t value = folded.Value();\n        (void)value;', 'the globals are folded and not mixed into the hash', STORE)
m('sh-persist-domain', SH, 'hash = mix(hash, &kPersistDomain, sizeof(kPersistDomain));', '', 'a kept entity\'s flag has no domain word', SWITCH)
m('sh-persist-flag', SH, 'hash = mix(hash, &kept, 1);', '(void)kept;', 'whether an entity is kept is not in the hash', SWITCH)

# ---- The Switch rules
m('ss-descendants', SS, 'if (anchored) kept.insert(member); else rejected.insert(member);', '(void)anchored; rejected.insert(member);', 'what hangs from a kept entity does not stay', SWITCH)
m('ss-chain-ring', SS, 'while (cursor != entt::null && registry.valid(cursor) && onChain.insert(cursor).second) {', 'while (cursor != entt::null && registry.valid(cursor)) {', 'a Parent ring in a hand-edited scene walks forever', SWITCH)
m('ss-plan-own-id', SS, 'if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) plan.reserved.insert(id);', '(void)0;', 'the ids kept entities hold are not reserved against the file\'s', SWITCH)
m('ss-plan-ref-ids', SS, 'if (reference.id != EntityIds::kNone) plan.reserved.insert(reference.id);', '(void)reference;', 'the ids a kept entity still names are not reserved', SWITCH)
m('ss-room-parent', SS, 'hierarchy.parent = entt::null;\n        TransformSystem::SetWorldMatrix(registry, entity, world);', 'TransformSystem::SetWorldMatrix(registry, entity, world);', 'a kept entity keeps a parent that is destroyed', SWITCH)
m('ss-room-world', SS, 'hierarchy.parent = entt::null;\n        TransformSystem::SetWorldMatrix(registry, entity, world);', 'hierarchy.parent = entt::null;\n        (void)world;', 'a kept entity whose parent goes jumps to its local placement', SWITCH)
m('ss-room-parent-kept', SS, 'if (registry.valid(parent) && plan.kept.count(parent) != 0) continue;', 'if (registry.valid(parent)) continue;', 'a kept entity under a parent that is not kept is left attached to it', SWITCH)
m('ss-room-joint', SS, 'joint.connectedBody = entt::null;', '(void)joint;', 'a kept joint keeps a body that went', SWITCH)
m('ss-room-joint-kept', SS, 'if (registry.valid(joint.connectedBody) && plan.kept.count(joint.connectedBody) != 0) continue;', 'if (registry.valid(joint.connectedBody)) continue;', 'a kept joint is not let go of a body that is not kept', SWITCH)
m('ss-room-doomed', SS, 'if (plan.kept.count(entity) == 0) doomed.push_back(entity);', 'if (plan.kept.count(entity) != 0) doomed.push_back(entity);', 'the kept entities are the ones destroyed', SWITCH)
m('ss-room-order', SS, 'for (const entt::entity entity : doomed) registry.destroy(entity);', 'for (auto it = doomed.rbegin(); it != doomed.rend(); ++it) registry.destroy(*it);', 'the doomed are destroyed in the reverse of the registry\'s order, so the free list and the file\'s handles differ', SWITCH)
m('ss-rewrite-apply', SS, 'reference.id = found->second;', '(void)found;', 'a renumbered entity\'s references are looked up and not rewritten', SWITCH)
m('ss-rewrite-scope', SS, 'for (const entt::entity entity : incoming) ForEachReference(registry, entity, rewrite);', '(void)incoming; for (const entt::entity entity : registry.view<entt::entity>()) ForEachReference(registry, entity, rewrite);', 'the references of the KEPT entities are rewritten too', SWITCH)
m('ss-foreach-follow', SS, 'if (auto* follow = registry.try_get<CameraFollowComponent>(entity)) visit(follow->target);', '(void)0;', 'a camera rig\'s target is not a reference', SWITCH)
m('ss-foreach-attach', SS, 'if (auto* attach = registry.try_get<BoneAttachComponent>(entity)) visit(attach->skinned);', '(void)0;', 'a socket\'s skinned entity is not a reference', SWITCH)
m('ss-foreach-described', SS, 'if (described.has(registry, entity)) described.visit(registry, entity, visitor);', '(void)described;', 'the described components\' entity fields are not references', SWITCH)
m('ss-copies-name', SS, 'if (tag == nullptr || keptNames.count(tag->tag) == 0) continue;', 'if (tag == nullptr) continue;', 'every named entity of the scene is a copy of a kept one', SWITCH)
m('ss-copies-none', SS, 'if (copies == 0) return;', '(void)0;', 'a scene with no copy still warns of "0 entities"', SWITCH)
m('ss-cut', SS, 'for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);', '(void)plan; (void)registry;', 'a kept interpolated entity slides in from the scene that was left', SWITCH)

# ---- The reader that uses them
m('sr-mode', SR, 'if (mode == LoadMode::Switch) plan = SceneSwitch::MakePlan(registry);', 'if (mode == LoadMode::Switch && false) plan = SceneSwitch::MakePlan(registry);', 'a Switch is a Replace', SWITCH)
m('sr-switching', SR, 'const bool switching = !plan.kept.empty();', 'const bool switching = mode == LoadMode::Switch;', 'a Switch of a world that keeps nothing is not a Replace (the id counter stays)', SWITCH)
m('sr-mint', SR, 'if (mint && !switching) {', 'if (mint) {', 'a Switch puts the id counter back to the file\'s', SWITCH)
m('sr-room', SR, 'SceneSwitch::MakeRoom(registry, plan);', 'registry.clear();', 'a Switch clears the registry', SWITCH)
m('sr-reserved', SR, 'if (switching && plan.reserved.count(fileId) != 0) {', 'if (false) {', 'a file entity takes the id a kept entity holds (AssignExact refuses and the entity has none)', SWITCH)
m('sr-rewrite', SR, 'SceneSwitch::RewriteReferences(registry, created, renumbered);', '(void)renumbered;', 'the references to a renumbered entity are left naming the kept one', SWITCH)
m('sr-warn', SR, 'SceneSwitch::WarnAboutCopies(registry, plan, created);', '(void)created;', 'a copy of a kept entity is not warned of', SWITCH)
m('sr-cut', SR, 'SceneSwitch::CutKept(registry, plan);', '(void)plan;', 'the kept entities are not asked to cut', SWITCH)
m('sr-runtick', SR, 'clock.runTick = previous->runTick;', '(void)previous;', 'a load starts the run\'s tick over', RECORD)
m('sr-snapshot-globals', SR, 'writeScene(registry, out, true);', 'writeScene(registry, out, false);', 'a snapshot carries no globals', STORE)
m('sr-globals-empty', SR, 'globals != nullptr && !globals->Empty()', 'globals != nullptr', 'a snapshot of an emptied store writes an empty block', STORE)
m('sr-globals-strings', SR, 'if (globals->StringCount() > 0) {', 'if (false) {', 'a snapshot writes no strings', STORE)
m('sr-globals-absent', SR, 'if (store != nullptr) store->Clear();', '(void)store;', 'a snapshot with no block leaves the store (Stop does not forget what Play set)', STORE)
m('sr-globals-warn', SR, 'if (skipped > 0) {', 'if (false) {', 'a hand-edited block that loses entries says nothing', STORE)
m('sr-globals-restore', SR, 'if (result.ok && restoreGlobals) applyGlobals(registry, root);', 'if (result.ok && (restoreGlobals || true)) applyGlobals(registry, root);', 'the New scene empties the store', STORE)

# ---- The scene manager
m('sm-mode', SM, 'outResult = SceneSerializer::Deserialize(registry, path, mode);', 'outResult = SceneSerializer::Deserialize(registry, path);', 'a load asked for as a Switch is a Replace', SWITCH)
m('sm-pending', SM, 'm_pendingPath.clear();\n    m_pendingMode = LoadMode::Replace;\n\n    outResult', 'm_pendingPath.clear();\n\n    outResult', 'the next request after a Switch is a Switch too', SWITCH)
m('sm-failed', SM, 'm_lastLoadFailed = !outResult.ok;', 'm_lastLoadFailed = false;', 'a load that failed says it did not', SWITCH + ['test_scriptabi'])
m('sm-new-globals', SM, 'SceneSerializer::DeserializeFromString(registry, "{\\"Entities\\": []}", false);', 'SceneSerializer::DeserializeFromString(registry, "{\\"Entities\\": []}");', 'a New scene empties the store', STORE)
m('sm-publish-generation', SM, 'info.generation = generationNow(registry);', 'info.generation = generationNow(registry) * 0;', 'the info does not say which replacement it was', SWITCH)
m('sm-publish-mode', SM, 'info.mode = mode;', 'info.mode = mode == LoadMode::Switch ? LoadMode::Replace : LoadMode::Replace;', 'the info says every load was a Replace', SWITCH + ['test_scriptabi'])
m('sm-publish-from', SM, 'info.from = from;', '(void)from;', 'the info does not say the scene that was left', SWITCH)
m('sm-publish-new', SM, 'info.isNew = isNew;', 'info.isNew = isNew && false;', 'a New scene is published as a load of a file', SWITCH)

# ---- The replay file
m('ir-version', IR, 'if (!recording.sceneLoads.empty()) needed = std::max(needed, 3);', '(void)0;', 'a recording with a load line is written as the version 2 file', RECORD)
m('ir-write-mode', IR, 'load.mode == LoadMode::Switch ? "switch" : "replace"', '"replace"', 'a Switch is written as a Replace', RECORD)
m('ir-write-path', IR, 'if (!load.isNew) out << \' \' << load.path;', '(void)load;', 'a load line names no scene', RECORD)
m('ir-parse-order', IR, 'if (!recording.sceneLoads.empty() && tick < recording.sceneLoads.back().tick) {', 'if (false) {', 'the loads of a file may go backwards in time', RECORD)
m('ir-parse-declared', IR, 'if (load.tick > declaredTicks) {', 'if (load.tick >= declaredTicks) {', 'a load at the last tick (a load applied after the run\'s last tick) is a run that never was', RECORD)
m('ir-parse-newpath', IR, 'if (!path.empty()) return fail(lineNumber, "a new scene names no path");', '(void)0;', 'a New scene may name a path', RECORD)
m('ir-parse-needpath', IR, 'if (path.empty()) return fail(lineNumber, "a load needs the path of the scene it opened");', '(void)0;', 'a replace or a switch may name no scene', RECORD)
m('ir-parse-switch', IR, 'if (modeToken == "switch") load.mode = LoadMode::Switch;', '(void)0;', 'a Switch is read as a Replace', RECORD)

# ---- The session that writes and compares it, and the run tick
m('rs-runtick', RS, 'return clock != nullptr ? clock->runTick : 0;', 'return clock != nullptr ? clock->tick : 0;', 'the session reads the scene\'s tick and not the run\'s', RECORD)
m('rs-record', RS, 'm_recording->sceneLoads.push_back(load);', '(void)load;', 'a recording does not write a load down', RECORD)
m('rs-next', RS, '++m_nextSceneLoad;', '(void)0;', 'a second load is compared with the first', RECORD)
m('rs-early', RS, 'if (want.tick < tick) {', 'if (false) {', 'a load listed at an earlier tick than the run made it is not a divergence', RECORD)
m('rs-late', RS, 'if (want.tick > tick) {', 'if (false) {', 'a load listed at a later tick than the run made it is not a divergence', RECORD)
m('rs-mode', RS, 'if (want.isNew != load.isNew || want.mode != load.mode) {', 'if (want.isNew != load.isNew) {', 'a Switch listed where the run made a Replace is not a divergence', RECORD)
m('rs-path', RS, 'if (want.path != load.path) {', 'if (false) {', 'another path is not said', RECORD)
m('rs-due-step', RS, 'm_replay->sceneLoads[m_nextSceneLoad].tick <= tick) {', 'm_replay->sceneLoads[m_nextSceneLoad].tick < tick) {', 'a load that is due at this tick is noticed one tick late', RECORD)
m('rs-due-finish', RS, 'm_replay->sceneLoads[m_nextSceneLoad].tick <= finalTick) {', 'm_replay->sceneLoads[m_nextSceneLoad].tick < finalTick) {', 'a load listed at the last tick that the run never made is not noticed', RECORD)
m('rs-why', RS, 'if (!m_replayDivergedWhy.empty()) {', 'if (false) {', 'a divergence on a load prints two hashes that were never compared', RECORD)
m('rs-first', RS, 'if (m_replayDiverged) return;\n    m_replayDiverged = true;\n    m_replayDivergedAtTick = tick;', 'm_replayDiverged = true;\n    m_replayDivergedAtTick = tick;', 'a second divergence replaces the first', RECORD)
m('sd-index', SD, 'if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;', 'if (!m_p.recording.Step(m_p.registry, clock.tick)) break;', 'the recording is indexed by the scene\'s tick', RECORD)
m('sd-count', SD, '++clock.runTick;', '(void)clock;', 'the run\'s tick is not counted', RECORD)
m('sd-note', SD, 'm_p.recording.NoteSceneLoaded(m_p.registry);', '(void)0;', 'the driver does not tell the session of a load', RECORD)
m('sd-stall', SD, 'TickPacer::ReplayIsStalled(m_p.pacer.StalledFrames(), in.nobodyWatching, clock.runTick,', 'TickPacer::ReplayIsStalled(m_p.pacer.StalledFrames(), in.nobodyWatching, clock.tick,', 'the stall guard counts the scene\'s ticks against the recording\'s', RECORD)
m('sx-tick', SX, 'return clock != nullptr ? clock->runTick : 0;', 'return clock != nullptr ? clock->tick : 0;', 'the headless host reports the scene\'s tick as the run\'s', RECORD)

# ---- The scene's flag
m('cc-write-always', CC, 'if (registry.all_of<PersistOnLoadComponent>(entity)) {\n        out << indent << "\\"PersistOnLoad\\": true,\\n";', 'if (true) {\n        out << indent << "\\"PersistOnLoad\\": true,\\n";', 'every entity writes the key (every scene on disk changes)', SWITCH)
m('cc-read-false', CC, 'registry.remove<PersistOnLoadComponent>(entity);', '(void)0;', 'a `false` does not take the tag off', SWITCH)
m('cc-read-twice', CC, 'if (!registry.all_of<PersistOnLoadComponent>(entity)) registry.emplace<PersistOnLoadComponent>(entity);', 'registry.emplace_or_replace<PersistOnLoadComponent>(entity);', 'the tag is emplaced a second time (equivalent in EnTT 3.13.2 for an empty tag: argued)', SWITCH)

# ---- The script ABI's globals block
m('se-globals-ctx', SE, 'ctx.globals = &blocks.globals;', '(void)blocks;', 'the pass hands a script no globals block', BLOCK)
m('gb-has', GB, 'return store != nullptr && store->HasFloat(name) ? 1 : 0;', 'return store != nullptr ? 1 : 0;', 'hasGlobal says 1 for every name once the store exists', BLOCK)
m('gb-get-fallback', GB, 'return store != nullptr ? store->GetFloat(name, fallback) : fallback;', 'return store != nullptr ? store->GetFloat(name, 0.0f) : fallback;', 'getGlobal reads 0 and not the caller\'s fallback for a name that is not there', BLOCK)
m('gb-set-answer', GB, 'sayRefusedOnce(*registry, result, "setGlobal", name);\n    return 0;', 'sayRefusedOnce(*registry, result, "setGlobal", name);\n    return 1;', 'a refused number answers 1', BLOCK)
m('gb-setstr-answer', GB, 'sayRefusedOnce(*registry, result, "setGlobalString", name);\n    return 0;', 'sayRefusedOnce(*registry, result, "setGlobalString", name);\n    return 1;', 'a refused string answers 1', BLOCK)
m('gb-say-once', GB, 'if (*flag) return;\n    *flag = true;', '*flag = true;', 'a refusal is said every time it happens', BLOCK)
m('gb-say-reason', GB, 'case GlobalState::SetResult::NotFinite: flag = &said.notFinite; break;', 'case GlobalState::SetResult::NotFinite: flag = &said.badName; break;', 'a bad name and a number that is not finite share their line', BLOCK)
m('gb-say-full', GB, 'case GlobalState::SetResult::Full: flag = &said.full; break;', 'case GlobalState::SetResult::Full: flag = &said.tooLong; break;', 'a full store and a string that is too long share their line', BLOCK)
m('gb-str-room', GB, 'const size_t room = static_cast<size_t>(outSize) - 1u;', 'const size_t room = static_cast<size_t>(outSize);', 'a string is copied one byte too far for its buffer', BLOCK)
m('gb-str-zero', GB, 'out[count] = \'\\0\';', '(void)count;', 'the copy is not zero-terminated', BLOCK)
m('gb-str-length', GB, 'return static_cast<int>(value.size());', 'return static_cast<int>(value.size() < static_cast<size_t>(outSize > 0 ? outSize - 1 : 0) ? value.size() : static_cast<size_t>(outSize > 0 ? outSize - 1 : 0));', 'getGlobalString answers the copied length and not the full one', BLOCK)
m('gb-str-empty', GB, 'if (out != nullptr && outSize > 0) out[0] = \'\\0\';', '(void)0;', 'a name that holds no string leaves the caller\'s buffer as it was', BLOCK)
m('gb-mode-unknown', GB, 'if (mode != SUPERSONIC_LOAD_REPLACE && mode != SUPERSONIC_LOAD_SWITCH) {', 'if (false) {', 'a mode that is neither number is a Replace', BLOCK)
m('gb-mode-map', GB, '(*slot)->RequestLoad(scenePath, mode == SUPERSONIC_LOAD_SWITCH ? LoadMode::Switch : LoadMode::Replace);', '(*slot)->RequestLoad(scenePath, LoadMode::Replace);', 'loadSceneMode(path, 1) is a Replace', BLOCK)
m('gb-mode-say', GB, 'if (!said.unknownMode) {', 'if (true) {', 'an unknown mode is said every time', BLOCK)
m('gb-path', GB, 'if (registry == nullptr || scenePath == nullptr || *scenePath == \'\\0\') return;', 'if (registry == nullptr || scenePath == nullptr) return;', 'an empty path queues a load', BLOCK)
m('gb-failed', GB, 'return (*slot)->LastLoadFailed() ? 1 : 0;', 'return (*slot)->LastLoadFailed() ? 0 : 1;', 'lastLoadFailed answers the opposite', BLOCK)

# ---- The sample script (the plugin is built with each)
m('ls-visits', SP, 'globals->getGlobal(globals->opaque, "visits", 0.0f) + 1.0f);', 'globals->getGlobal(globals->opaque, "visits", 0.0f) + 0.0f);', 'a level does not count its visit', ['test_scripts'], ['GameScripts'])
m('ls-first', SP, 'if (ticks == 0.0f) {\n        globals->setGlobal(globals->opaque, "visits"', 'if (ticks >= 0.0f) {\n        globals->setGlobal(globals->opaque, "visits"', 'the visit is counted on every tick', ['test_scripts'], ['GameScripts'])
m('ls-last', SP, 'globals->setGlobalString(globals->opaque, "last", name);', '(void)name;', 'the level\'s name is not written', ['test_scripts'], ['GameScripts'])
m('ls-score', SP, 'globals->getGlobal(globals->opaque, "score", 0.0f) + 0.5f);', 'globals->getGlobal(globals->opaque, "score", 0.0f) + 0.25f);', 'the score goes up by a quarter', ['test_scripts'], ['GameScripts'])
m('ls-mode', SP, 'mode >= 1.0f ? SUPERSONIC_LOAD_SWITCH : SUPERSONIC_LOAD_REPLACE', 'SUPERSONIC_LOAD_REPLACE', 'the sample always asks for a Replace', ['test_scripts'], ['GameScripts'])
m('ls-at', SP, 'if (at >= 1.0f && ticks == std::floor(at)) {', 'if (at >= 1.0f && ticks == std::floor(at) + 1.0f) {', 'the sample asks one tick late', ['test_scripts'], ['GameScripts'])
m('ls-guard', SP, 'if (!ctx->globals || !ctx->data) return;\n    const SupersonicScriptGlobals* globals = ctx->globals;', 'const SupersonicScriptGlobals* globals = ctx->globals;', 'the sample dereferences a null globals block', ['test_scripts'], ['GameScripts'])
