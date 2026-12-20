# The mutants of X4 (async and additive scene loading), steps 3 to 5: the decode cache (core/AssetPrefetch.cpp), the scene manager's Prepare family (core/SceneManager.cpp), the
# consumers that take a decode (TextureRegistry, MeshRegistry, AudioEngine), JobSystem::Dispatch's handle and its first user (MeshData::computeTangents), the tick scope and the launch
# option that switches the cache on. Steps 1 and 2 (the additive loader, the AssetDatabase lock, JobSystem::Submit) are NOT in this list, and this header used to say they had been passed through
# the same harness by their own suites: no record of that exists and the README did not say so (review pass, finding 7). They were mutated in the review pass: mutants_x4_review.py, and the sweeps.
# (id, file, old, new, what it breaks, and the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_x4 python3 run_mutants.py WT OUT [ids|all]   (the harness of S13's, from S2's, as S19 used it; a device suite runs under xvfb-run -a)
AP = 'src/core/AssetPrefetch.cpp'
SM = 'src/core/SceneManager.cpp'
JS = 'src/core/JobSystem.cpp'
MD = 'src/core/MeshData.hpp'
SD = 'src/core/SimulationDriver.cpp'
LO = 'src/core/LaunchOptions.hpp'
TR = 'src/renderer/TextureRegistry.cpp'
MR = 'src/renderer/MeshRegistry.cpp'
AE = 'src/core/AudioEngine.cpp'
CACHE = ['test_assetprefetch', 'test_sceneload']
MANAGER = ['test_sceneload', 'test_assetprefetch']
DRIVER = ['test_simdriver', 'test_sceneload']
JOBS = ['test_jobs', 'test_assetprefetch']
DEVICE = ['test_device', 'test_assetprefetch']
DEFAULT_SUITES = CACHE

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

COND = 'if (state == PrefetchState::Pending || state == PrefetchState::Ready) {'
# ---- The cache: one decode per key, and what a take is
m('ap-dedupe-off', AP, COND, 'if (false && (state == PrefetchState::Pending || state == PrefetchState::Ready)) {', 'a second request of a key in flight or ready decodes it again', CACHE)
m('ap-dedupe-ready-only', AP, COND, 'if (state == PrefetchState::Ready) {', 'a second request of a key still being decoded starts another decode', CACHE)
m('ap-failed-sticky', AP, COND, 'if (state != PrefetchState::Installed) {', 'a failed decode is never asked for again (a file that was not there, and is now)', CACHE)
m('ap-installed-sticky', AP, COND, 'if (state == PrefetchState::Pending || state == PrefetchState::Ready || state == PrefetchState::Installed) {', 'an entry already taken is never decoded again for a registry that dropped its texture', CACHE)
m('ap-dedupe-count', AP, '++m_counts.deduplicated;\n', '', 'the cache does not count the requests it shared', CACHE)
m('ap-take-nowait', AP, '        waited = true;\n        handle.Wait();', '        waited = true;', 'a take of an entry still being decoded does not wait: a miss, and the consumer decodes the same file again', CACHE)
m('ap-take-waited-count', AP, 'if (waited) ++m_counts.waited;', '(void)waited; ++m_counts.waited;', 'every hit counts as a wait', CACHE)
m('ap-take-no-installed', AP, '    entry->state.store(PrefetchState::Installed, std::memory_order_release);\n    ++m_counts.hits;', '    ++m_counts.hits;', 'a taken entry stays Ready, so it can be taken twice', CACHE)
m('ap-failed-installed', AP, 'entry->state.store(ok ? PrefetchState::Ready : PrefetchState::Failed, std::memory_order_release);', '(void)ok; entry->state.store(PrefetchState::Ready, std::memory_order_release);', 'a decode that failed is Ready, so a registry would install its empty picture', CACHE)
m('ap-throw-ok', AP, '} catch (const std::exception&) {\n            ok = false;', '} catch (const std::exception&) {\n            ok = true;', 'a decoder that throws is a decode that worked', CACHE)
m('ap-disabled-take', AP, '        if (!m_enabled) return false;   // not a miss: a cache that is off was never asked\n', '', 'a cache that is off counts a miss for every take (and would hand over what a test left in it)', CACHE)
m('ap-disabled-request', AP, '    if (!m_enabled) return false;\n\n    const MapKey mapKey{kind, key};', '    const MapKey mapKey{kind, key};', 'a cache that is off decodes what it is asked for', CACHE)
m('ap-pending-orphan', AP, 'if (state == PrefetchState::Pending && handle.IsDone()) {', 'if (false) {', 'an entry whose job ended without a verdict stays Pending for ever (cannot happen today)', CACHE)
m('ap-waitfor-nowait', AP, '    handle.Wait();\n}\n\nstd::vector<PrefetchEntryInfo> AssetPrefetch::Entries', '    (void)handle;\n}\n\nstd::vector<PrefetchEntryInfo> AssetPrefetch::Entries', 'WaitFor returns at once, so a swap does not wait for the batch it was told to wait for', CACHE)
# ---- Keys, kinds and the default decoders
m('ap-key-srgb', AP, 'return (srgb ? "srgb:" : "data:") + path;', '(void)srgb; return "srgb:" + path;', 'a data texture is keyed as a colour one: the registry would never find it', CACHE)
m('ap-gltf-ext', AP, 'return extension == ".gltf" || extension == ".glb";', 'return extension == ".gltf";', 'a .glb is not a model to read ahead', CACHE)
m('ap-gltf-case', AP, 'std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });', '(void)0;', 'a .GLB in capitals is not a model', CACHE)
m('ap-decode-height', AP, '    out.height = height;', '    out.height = width;', 'a decoded picture is as tall as it is wide', CACHE)
m('ap-decode-fail', AP, 'if (!decoded || width <= 0 || height <= 0) {', 'if (width <= 0 || height <= 0) {', 'a file stb_image cannot read is a decode that worked', CACHE)
m('ap-request-empty', AP, 'if (path.empty()) return false;\n    return request(PrefetchKind::Texture', 'return request(PrefetchKind::Texture', 'an empty texture path is asked for', CACHE)
# ---- When an entry goes
m('ap-epoch-early', AP, 'if (it->second->epoch + 1 < m_epoch) {', 'if (it->second->epoch < m_epoch) {', 'an entry is released one load after its request, before the load it was read for has finished', CACHE)
m('ap-epoch-late', AP, 'if (it->second->epoch + 1 < m_epoch) {', 'if (it->second->epoch + 2 < m_epoch) {', 'an entry is kept three loads', CACHE)
m('ap-request-epoch', AP, '    entry->epoch = m_epoch;\n    m_entries[mapKey] = entry;', '    entry->epoch = 0;\n    m_entries[mapKey] = entry;', 'every entry is as old as the first load', CACHE)
m('ap-keep-noop', AP, 'if (found != m_entries.end()) found->second->epoch = m_epoch;', '(void)found;', 'Keep stamps nothing: a decode asked for before another load goes with that load', CACHE)
m('ap-keep-future', AP, 'if (found != m_entries.end()) found->second->epoch = m_epoch;', 'if (found != m_entries.end()) found->second->epoch = m_epoch + 1;', 'Keep stamps an entry as wanted by the load AFTER this one', CACHE)
m('ap-forgetpath-noop', AP, 'if (it->second->path == path) {', 'if (path.empty() && false) {', 'a changed file leaves its stale decode in the cache', CACHE)
m('ap-clear-partial', AP, 'while (!m_entries.empty()) releaseLocked(m_entries.begin());', 'if (!m_entries.empty()) releaseLocked(m_entries.begin());', 'Clear drops one entry', CACHE)
m('ap-released-count', AP, 'if (state != PrefetchState::Installed) ++m_counts.released;', '(void)state; ++m_counts.released;', 'an entry that was used and is dropped counts as waste', CACHE)
# ---- The upload budget
m('ap-order-swap', AP, 'static constexpr PrefetchKind kOrder[3] = {PrefetchKind::Mesh, PrefetchKind::Texture, PrefetchKind::Clip};', 'static constexpr PrefetchKind kOrder[3] = {PrefetchKind::Texture, PrefetchKind::Mesh, PrefetchKind::Clip};', 'pictures are offered before models', CACHE)
m('ap-offered-ignored', AP, 'if (found == m_entries.end() || found->second->offered) continue;', 'if (found == m_entries.end()) continue;', 'an entry whose installer did not take it is offered again every frame', CACHE)
m('ap-count-offers', AP, 'if (entry->state.load(std::memory_order_acquire) == PrefetchState::Installed) ++installed;', '++installed;', 'the budget counts offers and not uploads', CACHE)
m('ap-budget-over', AP, 'for (const PrefetchEntryInfo& info : Entries(kind)) {\n            if (installed >= maxInstalls) break;', 'for (const PrefetchEntryInfo& info : Entries(kind)) {\n            if (installed > maxInstalls) break;', 'a frame does one upload more than it was given', CACHE)
m('ap-sequence', AP, 'entry->sequence = ++m_sequence;', 'entry->sequence = 0;', 'the uploads are not in the order of the requests', CACHE)
# ---- The manager: Prepare, Progress, and what a swap waits for
m('sm-progress-guard', SM, 'if (TickScope::Active()) {', 'if (false) {', 'Progress answers from inside a tick', MANAGER + ['test_simdriver'])
m('sm-progress-said', SM, 'if (!m_saidProgressIsUnavailable) {', 'if (true) {', 'the refusal is logged on every call and not once', MANAGER)
m('sm-progress-failed-done', SM, 'if (state != PrefetchState::Pending) ++progress.done;', 'if (state == PrefetchState::Ready || state == PrefetchState::Installed) ++progress.done;', 'a failed decode is not finished, so a loading bar never fills', MANAGER)
m('sm-progress-failed-count', SM, '        if (state == PrefetchState::Failed) ++progress.failed;\n', '', 'Progress does not say how many decodes failed', MANAGER)
m('sm-isprepared-known', SM, 'return progress.available && progress.known && progress.done == progress.total;', 'return progress.available && progress.done == progress.total;', 'a path nobody prepared is prepared (nothing of nothing is done)', MANAGER)
m('sm-isprepared-available', SM, 'return progress.available && progress.known && progress.done == progress.total;', 'return progress.known && progress.done == progress.total;', 'IsPrepared inside a tick answers', MANAGER + ['test_simdriver'])
m('sm-prepare-badfile', SM, '    if (!parsed.ok) return parsed;   // prepares nothing, and LastLoadFailed is the primary scene\'s loads\' answer, not this one\'s\n', '', 'a file that does not load is prepared (from the half a failed parse left in the staging registry)', MANAGER)
m('sm-prepare-twice', SM, '    if (m_prepared.count(path) != 0) return { true, "\'" + path + "\' is already prepared." };\n', '', 'a second Prepare of a path replaces its batch and loses what the first asked for', MANAGER)
m('sm-prepare-quiet', SM, 'AssetDatabase::ScopedLoadContext rehearsal(true);', 'AssetDatabase::ScopedLoadContext rehearsal(false);', 'the rehearsal writes the asset database\'s counts and warnings that belong to the real load', MANAGER)
m('sm-prepare-colour', SM, 'const bool decodeColour = settings == nullptr || settings->decodesColourTextures();', 'const bool decodeColour = ((void)settings, true);', 'a scene that reads its pictures as data has them decoded under the colour key', MANAGER)
m('sm-prepare-space', SM, 'const bool srgb = ref.row->space != TextureSpace::Data && decodeColour;', 'const bool srgb = decodeColour;', 'a normal map is decoded under the colour key', MANAGER)
m('sm-prepare-dedupe', SM, 'if (asked && seen.insert({static_cast<int>(kind), key}).second) batch.entries.push_back({static_cast<int>(kind), key});', 'if (asked) batch.entries.push_back({static_cast<int>(kind), key});', 'a texture named by two entities is two entries of the batch (and counted twice by Progress)', MANAGER)
m('sm-prepare-asked', SM, 'if (asked && seen.insert({static_cast<int>(kind), key}).second) batch.entries.push_back({static_cast<int>(kind), key});', '(void)asked; if (seen.insert({static_cast<int>(kind), key}).second) batch.entries.push_back({static_cast<int>(kind), key});', 'with the cache off the batch lists decodes nobody asked for (Progress never fills)', MANAGER)
m('sm-prepare-derived', SM, '{.bulk = true, .derived = true}', '{.bulk = true, .derived = false}', 'the clips a sound cue names are not read ahead', MANAGER)
m('sm-prepare-bulk', SM, '{.bulk = true, .derived = true}', '{.bulk = false, .derived = true}', 'the pictures and models of bulk rows (tile maps, terrain layers) are not read ahead', MANAGER)
m('sm-prepare-empty', SM, 'if (ref.row == nullptr || ref.path.empty()) continue;', 'if (ref.row == nullptr) continue;', 'an empty path is dereferenced as a file to read', MANAGER)
m('sm-wait-primary', SM, '    waitForBatch(path);   // a scene prepared and not finished is waited for here, never deferred: the swap\'s tick is the request\'s (Prepare)\n', '', 'a swap of a scene whose decodes are not done goes ahead: the registries decode the same files again on the main thread', MANAGER)
m('sm-wait-additive', SM, '        waitForBatch(operation.path);   // a scene prepared and not finished is waited for here, never deferred (Prepare)\n', '', 'an additive load does not wait for the batch', MANAGER)
m('sm-wait-entries', SM, 'for (const PreparedEntry& entry : found->second.entries) cache.WaitFor(static_cast<PrefetchKind>(entry.kind), entry.key);', '(void)cache;', 'waitForBatch waits for nothing', MANAGER)
m('sm-keep-primary', SM, '        forgetBatchKeepingDecodes(path);   // the batch is spent; its decodes are the registries\' to take after the swap, and age out two loads on\n', '        forgetBatch(path);\n', 'the swap drops the decodes the registries were about to take', MANAGER)
m('sm-keep-leak', SM, '        forgetBatchKeepingDecodes(path);   // the batch is spent; its decodes are the registries\' to take after the swap, and age out two loads on\n', '', 'the batch of a loaded scene is never let go of (a second load of the path finds it prepared)', MANAGER)
m('sm-keep-additive', SM, 'if (outResult.result.ok) forgetBatchKeepingDecodes(operation.path);', 'forgetBatchKeepingDecodes(operation.path);', 'an additive load that failed spends the batch (the retry has nothing prepared)', MANAGER)
m('sm-keep-entries', SM, 'for (const PreparedEntry& entry : found->second.entries) cache.Keep(static_cast<PrefetchKind>(entry.kind), entry.key);', '(void)cache;', 'the swap stamps no decode as wanted by the load it just made', MANAGER)
m('sm-endofload-primary', SM, '        AssetPrefetch::Get().EndOfLoad();\n    }\n    return true;\n}', '    }\n    return true;\n}', 'a loaded scene ages nothing out of the cache', MANAGER)
m('sm-endofload-new', SM, '        AssetPrefetch::Get().EndOfLoad();   // what the level before this one left unclaimed in the decode cache goes now (core/AssetPrefetch.hpp)\n', '', 'a New scene ages nothing out of the cache', MANAGER)
m('sm-endofload-failed', SM, '        AssetPrefetch::Get().EndOfLoad();\n    }\n    return true;\n}', '    } else {\n        AssetPrefetch::Get().EndOfLoad();\n    }\n    return true;\n}', 'a load that failed ages the cache (and the one that worked does not)', MANAGER)
m('sm-forget-shared', SM, 'if (!shared) cache.Forget(static_cast<PrefetchKind>(entry.kind), entry.key);', 'cache.Forget(static_cast<PrefetchKind>(entry.kind), entry.key);', 'unpreparing one scene drops a decode another prepared scene asked for', MANAGER)
m('sm-unprepare-noop', SM, '    forgetBatch(path);\n}\n\nbool SceneManager::IsPrepared', '    (void)path;\n}\n\nbool SceneManager::IsPrepared', 'Unprepare leaves the batch and its decodes', MANAGER)
m('sm-dtor-forget', SM, '    for (const std::string& path : paths) forgetBatch(path);\n}', '    (void)paths;\n}', 'a manager that goes leaves its decodes in the process-wide cache', MANAGER)
m('sm-prewarm-noop', SM, 'return AssetPrefetch::Get().InstallReady(maxUploads);', '(void)maxUploads; return 0;', 'PrewarmStep uploads nothing', MANAGER)
m('sm-prewarm-budget', SM, 'return AssetPrefetch::Get().InstallReady(maxUploads);', 'return AssetPrefetch::Get().InstallReady(maxUploads + 1);', 'PrewarmStep does one more upload than it was given', MANAGER)
# ---- The tick scope, the launch option, the job handle
m('sd-tickscope', SD, '    const TickScope tickScope;\n', '', 'a tick does not hold the scope: Progress answers from a layer', DRIVER)
m('ts-depth-reset', 'src/core/TickScope.hpp', '~TickScope() { --depth(); }', '~TickScope() { depth() = 0; }', 'a tick that runs a tick leaves the scope when the inner one ends', DRIVER)
m('ts-global', 'src/core/TickScope.hpp', 'static thread_local int value = 0;', 'static int value = 0;', 'the scope is the process\'s and not the thread\'s: a worker thread reads it as inside a tick', DRIVER + ['test_assetprefetch'])
m('lo-hidden', LO, 'return !hidden && !headless && replayPath.empty();', 'return !headless && replayPath.empty();', 'a --hidden capture switches the cache on', ['test_launchoptions'], None)
m('lo-headless', LO, 'return !hidden && !headless && replayPath.empty();', 'return !hidden && replayPath.empty();', 'a --headless run switches the cache on', ['test_launchoptions'], None)
m('lo-replay', LO, 'return !hidden && !headless && replayPath.empty();', 'return !hidden && !headless;', 'a --replay run switches the cache on', ['test_launchoptions'], None)
m('js-handle-early', JS, 'if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {', 'if (remaining->fetch_sub(1, std::memory_order_acq_rel) >= 1) {', 'a dispatch is done when its first group is', JOBS)
m('js-handle-never', JS, '    if (job.finished) job.finished();\n', '', 'a dispatch\'s handle is never done: every wait on it hangs', JOBS)
m('md-wait-global', MD, 'tangentJobs.Wait();', 'JobSystem::Wait();', 'computeTangents waits for the whole pool: a glTF decoded on a worker waits for itself', JOBS)
# ---- The consumers (a device)
m('tr-take-skip', TR, 'const bool prefetchHit = AssetPrefetch::Get().TakeImage(key, prefetched);', 'const bool prefetchHit = false;', 'the texture registry decodes what a worker already decoded', DEVICE)
m('tr-forgetpath', TR, '    AssetPrefetch::Get().ForgetPath(path);\n', '', 'a reloaded texture file keeps its stale decode in the cache', DEVICE)
m('mr-take-skip', MR, 'if (!AssetPrefetch::Get().TakeMesh(key, scene)) scene = GltfLoader::Load(filePath);', 'scene = GltfLoader::Load(filePath);', 'the mesh registry parses what a worker already parsed', DEVICE)
m('mr-forget', MR, '    AssetPrefetch::Get().Forget(PrefetchKind::Mesh, key);\n', '', 'a model that was reloaded keeps its stale parse in the cache', DEVICE)
m('ae-take-skip', AE, '!AssetPrefetch::Get().TakeClip(AssetPrefetch::ClipKey(path), clip) && !AudioClip::Load(path, clip, error)', '!AudioClip::Load(path, clip, error)', 'the audio engine decodes what a worker already decoded', ['test_assetprefetch', 'test_audio'])
m('ae-forget', AE, '    AssetPrefetch::Get().Forget(PrefetchKind::Clip, AssetPrefetch::ClipKey(path));', '    (void)path;', 'a clip that was reloaded keeps its stale decode in the cache', ['test_assetprefetch', 'test_audio'])
