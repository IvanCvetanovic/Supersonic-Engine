# The mutants of X4's REVIEW PASS (20 December 2026). Two kinds:
#   (A) the fixes of this pass, one defect at a time: the owner-scoped JobHandle::Wait, SceneManager's `lost` count and batch key, TextureRegistry::Prewarm, the atomic glTF extraction, and the
#       "reserve every id" alternative that review finding 1 would have asked for (it must break the case that pins what holds);
#   (B) steps 1 and 2 of the item (the additive loader, SceneMembership, the StateHash folds, the replay lines, the AssetDatabase's thread-bound context), which the first mutation pass
#       (mutants_x4.py) did not cover: its header said they were "passed through the same harness by their own suites", and no record of that exists (review finding 7).
# (id, file, old, new, what it breaks, the suites that can see it). Each `old` occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_x4_review python3 run_mutants.py WT OUT [ids|all]   (WT is a scratch worktree with its own build/ ; a device suite runs under xvfb-run -a)
JS = 'src/core/JobSystem.cpp'
SM = 'src/core/SceneManager.cpp'
TR = 'src/renderer/TextureRegistry.cpp'
GL = 'src/core/GltfLoader.cpp'
SS = 'src/core/SceneSerializer.cpp'
MS = 'src/core/SceneMembership.cpp'
SH = 'src/core/StateHash.cpp'
RS = 'src/core/RecordingSession.cpp'
AD = 'src/core/AssetDatabase.cpp'
JOBS = ['test_jobs']
MAN = ['test_sceneload']
SCENE = ['test_sceneload']
HASH = ['test_sceneload', 'test_replay']
REPLAY = ['test_replay', 'test_sceneload']
DEVICE = ['test_device']
GLTF = ['test_gltf']
DB = ['test_assetdatabase']
DEFAULT_SUITES = SCENE

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- (A) the fixes of this pass
m('rv-wait-any', JS, 'if (!JobSystem::tryRunOneJob(m_state.get())) std::this_thread::yield();', 'if (!JobSystem::tryRunOneJob()) std::this_thread::yield();', 'a handle\'s Wait runs ANY queued job again (a level\'s decodes on the main thread, and nested inside workers)', JOBS)
m('rv-wait-filter-off', JS, 'if (onlyOwnedBy != nullptr) {\n            next = std::find_if', 'if (false && onlyOwnedBy != nullptr) {\n            next = std::find_if', 'the owner filter of tryRunOneJob is never applied', JOBS)
m('rv-wait-owner-submit', JS, 'enqueue(wrapped, state.get());   // inline, here, when the pool is not running', 'enqueue(wrapped, nullptr);   // inline, here, when the pool is not running', 'a Submit job is nobody\'s: its own Wait cannot run it, and waits for a worker that a small pool may not have', JOBS)
m('rv-wait-owner-dispatch', JS, '            job.owner = state.get();\n', '', 'a Dispatch group is nobody\'s: a job that waits for its own dispatch on a pool smaller than the jobs waits for ever', JOBS)
m('rv-wait-null-matches', JS, '[onlyOwnedBy](const Job& queued) { return queued.owner == onlyOwnedBy; }', '[onlyOwnedBy](const Job& queued) { return queued.owner == onlyOwnedBy || queued.owner == nullptr; }', 'a handle\'s wait also runs the pool\'s anonymous jobs (Execute)', JOBS)
m('rv-lost-done', SM, 'case PrefetchState::None: ++progress.lost; break;', 'case PrefetchState::None: ++progress.done; break;', 'a released decode counts as finished: a batch the swap would find empty reads as prepared', MAN)
m('rv-lost-uncounted', SM, 'case PrefetchState::None: ++progress.lost; break;', 'case PrefetchState::None: break;', 'a released decode is neither done nor lost nor pending', MAN)
m('rv-prepare-lost-noop', SM, 'found != m_prepared.end() && measure(found->second).lost == 0)', 'found != m_prepared.end())', 'a second Prepare of a batch that lost decodes says already prepared and asks for nothing', MAN)
m('rv-batchkey-raw', SM, 'return std::filesystem::path(path).lexically_normal().generic_string();', 'return path;', 'a scene prepared as "a/../b.scene" is not prepared as "b.scene"', MAN)
m('rv-prewarm-caches-fallback', TR, '        // A prewarm leaves it to the consumer\'s own Acquire, which decodes the file again, logs this and caches ITS fallback: see Prewarm in the header.\n        if (prewarm) return kNoTexture;\n', '', 'a prewarm of a picture the device refuses caches the fallback it was given (kNoTexture) against the key', DEVICE)
m('rv-prewarm-decodes', TR, '    if (prewarm && !prefetchHit) return kNoTexture;', '', 'a prewarm that finds nothing ready reads the file on the main thread', DEVICE)
m('rv-prewarm-held', TR, 'return prewarm ? kNoTexture : it->second;', 'return it->second;', 'a prewarm of a key the registry already holds says it uploaded one', DEVICE)
m('rv-prewarm-takes-first', TR, '    DecodedImage prefetched;\n    const bool prefetchHit = AssetPrefetch::Get().TakeImage(key, prefetched);\n    if (prewarm && !prefetchHit) return kNoTexture;', '    DecodedImage prefetched;\n    const bool prefetchHit = AssetPrefetch::Get().TakeImage(key, prefetched);\n    if (prewarm && !prefetchHit) return kNoTexture;\n    if (prewarm) { m_lookup.emplace(key, m_checkerTexture); return m_checkerTexture; }', 'the app\'s first installer, in effect: a prewarm caches the checker for every picture it takes', DEVICE)
m('rv-gltf-inplace', GL, '''    AtomicFile file(outPath.string(), /*binary*/ true, /*sweepStaleTemps*/ false);
    if (!file.IsOpen()) {
        SUPERSONIC_LOG_ERROR("GltfLoader")
            << "Could not write " << outPath.string() << std::endl;
        return {};
    }
    file.Stream().write(reinterpret_cast<const char*>(buffer.data.data() + view.byteOffset),
                        static_cast<std::streamsize>(view.byteLength));
    if (!file.Commit()) {''', '''    std::ofstream file(outPath, std::ios::binary);
    if (!file.is_open()) {
        SUPERSONIC_LOG_ERROR("GltfLoader")
            << "Could not write " << outPath.string() << std::endl;
        return {};
    }
    file.write(reinterpret_cast<const char*>(buffer.data.data() + view.byteOffset),
               static_cast<std::streamsize>(view.byteLength));
    file.close();
    if (!file) {''', 'the extraction is written in place onto its final name (the version before the review pass)', GLTF)
m('rv-gltf-reuse-always', GL, 'return !srcEc && !dstEc && cachedTime >= sourceTime;', '(void)sourceTime; (void)cachedTime; return !srcEc && !dstEc;', 'an extraction older than its model is reused (hot reload of an embedded texture stops working)', GLTF)
m('rv-reserve-every-id', SS, '    return reserved;\n}\n\n// Parses and checks `text`', '    for (EntityIds::Id id = 1; id < EntityIds::NextToAllocate(registry); ++id) reserved.insert(id);   // the alternative finding 1 would have asked for\n    return reserved;\n}\n\n// Parses and checks `text`', 'every number the counter ever handed out is withheld from an additive file: the case that pins what holds (a reload gets its numbers back) must fail', SCENE)

# ---- (B) steps 1 and 2 of the item
m('s1-add-no-marker', SS, '            registry.emplace_or_replace<SceneMember>(entity, SceneMember{sceneId});\n', '', 'the entities of an additive file carry no SceneMember: nothing can be unloaded', SCENE)
m('s1-add-reserved-off', SS, 'if (reserved.count(fileId) != 0) {', 'if (false) {', 'an additive file\'s id that a live entity holds is placed anyway (two entities, one id)', SCENE)
m('s1-add-reserved-refs', SS, '        SceneSwitch::ForEachReference(registry, entity, [&reserved](EntityRef& reference) {\n            if (reference.id != EntityIds::kNone) reserved.insert(reference.id);\n        });\n', '', 'an id a live entity\'s EntityRef still names is given to a new entity (the stale reference finds it)', SCENE)
m('s1-add-rewrite-off', SS, '    SceneSwitch::RewriteReferences(registry, created, renumbered);\n    if (!renumbered.empty()) {\n        SUPERSONIC_LOG_INFO("SceneMembership")', '    if (!renumbered.empty()) {\n        SUPERSONIC_LOG_INFO("SceneMembership")', 'the file\'s references to a renumbered id are not rewritten', SCENE)
m('s1-add-raise-next', SS, 'and the file\'s own NextEntityId only ever raises it.\n        EntityIds::RaiseNext(registry, declaredNext);\n', 'and the file\'s own NextEntityId only ever raises it.\n        (void)declaredNext;\n', 'the file\'s own NextEntityId never raises the counter', SCENE)
m('s1-add-mint-off', SS, '    const bool mint = carriesIds || EntityIds::InUse(registry);\n    const uint64_t declaredNext = root.Has("NextEntityId") ? asNextId(root["NextEntityId"].AsNumber(0.0)) : 0;\n\n    AssetDatabase::Instance().ResetStats();\n    if (mint) EntityIds::Attach(registry);\n\n    // The ids the file may not have', '    const bool mint = carriesIds;\n    const uint64_t declaredNext = root.Has("NextEntityId") ? asNextId(root["NextEntityId"].AsNumber(0.0)) : 0;\n\n    AssetDatabase::Instance().ResetStats();\n    if (mint) EntityIds::Attach(registry);\n\n    // The ids the file may not have', 'a registry already in use that loads a file with no ids numbers nothing', SCENE)
m('s1-add-id0', SS, 'if (sceneId == kPrimaryScene) {\n        return { false, "Scene id 0 is the primary scene\'s', 'if (false) {\n        return { false, "Scene id 0 is the primary scene\'s', 'scene 0 can be loaded additively: its entities carry the primary scene\'s marker', SCENE)
m('s1-add-already', SS, 'if (scene.id == sceneId) {\n                return { false, "Scene " + std::to_string(sceneId) + " is already loaded', 'if (false) {\n                return { false, "Scene " + std::to_string(sceneId) + " is already loaded', 'a scene id can be loaded twice: an unload takes both', SCENE)
m('s1-add-count', SS, 'loaded->scenes.push_back(AdditiveScene{sceneId, source, static_cast<uint32_t>(created.size())});', 'loaded->scenes.push_back(AdditiveScene{sceneId, source, 0});', 'LoadedScenes remembers no entity count (the hash folds it)', HASH)
m('s1-add-ops', SS, '    ++loaded->operations;\n\n    return { true, "Loaded "', '\n    return { true, "Loaded "', 'an additive load does not count as an operation (the recording reads the counter)', REPLAY)
m('s1-unload-keeps-all', MS, 'if (going.count(entity) == 0) plan.kept.insert(entity);', 'plan.kept.insert(entity);', 'an unload destroys nothing', SCENE)
m('s1-unload-erases-none', MS, '    loaded->scenes.erase(std::find_if(loaded->scenes.begin(), loaded->scenes.end(), [id](const AdditiveScene& scene) { return scene.id == id; }));\n', '', 'an unloaded scene is still loaded', SCENE)
m('s1-unload-ops', MS, '    loaded->last = SceneOperation{SceneOperation::Kind::Unload, id, std::string{}, static_cast<uint32_t>(members.size())};\n    ++loaded->operations;\n', '', 'an unload leaves no mark for the recording', REPLAY)
m('s1-members-primary', MS, '    if (id == kPrimaryScene) return members;\n', '', 'MembersOf(0) is every entity that carries the marker by hand', SCENE)
m('s1-forgetall', MS, 'if (LoadedScenes* loaded = Find(registry)) loaded->scenes.clear();', '(void)Find(registry);', 'a Replace forgets no additive scene', SCENE)
m('s1-flatten-marker', MS, 'if (const auto* storage = std::as_const(registry).storage<SceneMember>(); storage != nullptr && !storage->empty()) registry.clear<SceneMember>();', '(void)registry;', 'a Switch leaves the marker on the entities it keeps', SCENE)
m('s1-hash-entities', SH, '            folded.U64(scene.entities);\n', '', 'the hash does not see how many entities a loaded scene made', HASH)
m('s1-hash-sceneid', SH, '            folded.U64(scene.id);\n', '', 'the hash does not see which scene ids are loaded', HASH)
m('s1-hash-guard', SH, 'loaded != nullptr && !loaded->scenes.empty()) {\n        Mixer folded', 'loaded != nullptr) {\n        Mixer folded', 'a world that loaded and unloaded every scene hashes unlike one that never did (the guard)', HASH)
m('s1-hash-member', SH, '            hash = mix(hash, &scene, sizeof(scene));\n        }\n\n        // Addition', '            (void)scene;\n        }\n\n        // Addition', 'the hash does not see which scene an entity belongs to', HASH)
m('s1-hash-member-domain', SH, '            hash = mix(hash, &kSceneMemberDomain, sizeof(kSceneMemberDomain));\n', '', 'the member term has no domain word of its own', HASH)
m('s1-rec-kind', RS, 'line.op = loaded->last.kind == SceneOperation::Kind::Additive ? ReplaySceneLoad::Op::Additive : ReplaySceneLoad::Op::Unload;', 'line.op = ReplaySceneLoad::Op::Additive;', 'an unload is recorded as an additive load', REPLAY)
m('s1-rec-id', RS, '    line.sceneId = loaded->last.id;\n', '', 'the recording line carries no scene id', REPLAY)
m('s1-rec-path', RS, 'if (line.op == ReplaySceneLoad::Op::Additive) line.path = loaded->last.path;', '', 'an additive line carries no path', REPLAY)
m('s2-ctx-global', AD, 'thread_local AssetDatabase::ScopedLoadContext* t_loadContext = nullptr;', 'AssetDatabase::ScopedLoadContext* t_loadContext = nullptr;', 'a load context is the process\'s, not the thread\'s: a worker\'s counts land in the main thread\'s context', DB)
m('s2-ctx-restore', AD, '    t_loadContext = m_previous;\n}', '    t_loadContext = nullptr;\n}', 'a nested context ends and the outer one is gone', DB)
m('s2-ctx-stats', AD, '    if (t_loadContext != nullptr) return t_loadContext->m_stats;\n    std::lock_guard<std::mutex> lock(m_mutex);\n    return m_stats;', '    std::lock_guard<std::mutex> lock(m_mutex);\n    return m_stats;', 'stats() on a thread with a context reads the shared counts', DB)
m('s2-lock-stats', AD, '    std::lock_guard<std::mutex> lock(m_mutex);\n    return m_stats;', '    return m_stats;', 'stats() reads the shared counts without the lock (a race: only a sanitizer sees it)', DB)
m('s2-lock-size', AD, 'size_t AssetDatabase::size() const {\n    std::lock_guard<std::mutex> lock(m_mutex);', 'size_t AssetDatabase::size() const {', 'size() reads the map without the lock (a race: only a sanitizer sees it)', DB)
