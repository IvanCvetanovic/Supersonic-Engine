# The mutants of S27 (feedback and juice): the effect lifetime and its arithmetic, Effects::Play and Stop, the built-in TimedDestroyScript, the queued form, the animation glue,
# the audio system's drain of the cue requests, the sound cue and the presentation stream.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_s27 python3 run_mutants.py WT OUT [ids|all]   (the harness of S13's, from S2's)
EF = 'src/core/Effects.cpp'
SE = 'src/core/ScriptEngine.cpp'
AF = 'src/core/AnimationFeedback.cpp'
AU = 'src/core/AudioSystem.cpp'
SC = 'src/core/SoundCue.cpp'
PR = 'src/core/PresentationRandom.cpp'
EB = 'src/core/ScriptEffectsBlock.cpp'
DEFAULT_SUITES = ['test_feedback', 'test_simdriver', 'test_scriptabi', 'test_scripts']
FB = ['test_feedback']
FBS = ['test_feedback', 'test_scriptabi', 'test_scripts']
GLUE = ['test_feedback', 'test_simdriver']

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- Effects: the arithmetic (what ends an entity is a tick count, and a tick count is in the hash)
m('ef-lifetime-no-half', EF, 'static_cast<double>(tickSeconds) + 0.5;', 'static_cast<double>(tickSeconds);', 'a lifetime is floored to a tick and not rounded to the nearest', FB)
m('ef-lifetime-min', EF, 'return whole < 1u ? 1u : whole;', 'return whole;', 'a lifetime shorter than half a tick is no ticks at all', FB)
m('ef-lifetime-cap', EF, 'const double ticks = static_cast<double>(seconds) / static_cast<double>(tickSeconds) + 0.5;\n    if (!(ticks < static_cast<double>(kMaxLifetimeTicks))) return kMaxLifetimeTicks;',
  'const double ticks = static_cast<double>(seconds) / static_cast<double>(tickSeconds) + 0.5;\n    if (!(ticks < static_cast<double>(kMaxLifetimeTicks))) return kMaxLifetimeTicks - 1;', 'the longest lifetime is one tick short of 2^24', FB)
m('ef-scale-infinite', EF, 'if (!(scale > 0.0f) || !std::isfinite(scale)) return count;   // nonsense is no scale (a NaN is not above zero either)', 'if (!(scale > 0.0f)) return count;', 'an infinite count scale is the largest count and not no scale', FB)
m('ef-scale-floor-one', EF, 'return scaled < 1.0 ? 1u : static_cast<uint32_t>(scaled);', 'return static_cast<uint32_t>(scaled);', 'a count scaled to under half is nothing', FB)
m('ef-stop-hair', EF, 'constexpr double kHair = 1.0e-4;', 'constexpr double kHair = 0.0;', 'one second at 50 Hz costs a tick of its own (51)', FB)

# ---- Effects::Play: the parameters
m('ef-tint-alpha', EF, 'emitter.startColor = glm::vec4(colour.x, colour.y, colour.z, emitter.startColor.w * colour.w);', 'emitter.startColor = glm::vec4(colour.x, colour.y, colour.z, emitter.startColor.w);', 'the start alpha is not multiplied by the tint\'s', FB)
m('ef-play-position', EF, 'if (auto* transform = registry.try_get<TransformComponent>(root)) transform->position = position;', 'if (auto* transform = registry.try_get<TransformComponent>(root)) transform->position = transform->position + 0.0f * position;', 'the root stays where the prefab put it', FB)
m('ef-play-flag-colour', EF, 'if ((parameters->flags & kApplyColour) != 0 && finite4(parameters->colour)) {', 'if (finite4(parameters->colour)) {', 'a colour is applied whether or not the flag asked for it', FB)
m('ef-play-nan-colour', EF, 'if ((parameters->flags & kApplyColour) != 0 && finite4(parameters->colour)) {', 'if ((parameters->flags & kApplyColour) != 0 && (finite4(parameters->colour) || true)) {', 'a colour that is not a number is written into the emitters', FB)
m('ef-give-other', EF, 'if (script->scriptName != kTimedDestroyScript) {', 'if (false) {', 'another script on the root is given a Lifetime parameter and nothing is said', FB)

# ---- Effects::Stop
m('ef-stop-emitter', EF, 'ParticleSystem::Stop(*emitter);', '(void)emitter;', 'a stopped effect keeps emitting', FB)
m('ef-stop-subtree', EF, 'TransformSystem::CollectSubtree(registry, root, subtree);', 'subtree.push_back(root);', 'only the root\'s own emitter is stopped', FB)
m('ef-stop-lengthen', EF, 'if (existing && *existing >= 0.0f && *existing <= end) return true;', 'if (existing && *existing >= 0.0f && *existing <= end && false) return true;', 'a second stop moves the end', FB)
m('ef-stop-ran', EF, 'const float end = ran + static_cast<float>(ticks);', 'const float end = ran * 0.0f + static_cast<float>(ticks);', 'the end is counted from the effect\'s first run and not from the stop', FB)

# ---- The built-in script
m('se-td-ge', SE, 'if (ran >= end) ctx->world->destroyEntity(ctx->world->opaque, self);', 'if (ran > end) ctx->world->destroyEntity(ctx->world->opaque, self);', 'the entity ends a tick late', FBS)
m('se-td-endat', SE, 'if (endAt >= 0.0f && endAt < end) end = endAt;   // a NaN is neither', 'if (endAt >= 0.0f && endAt > end) end = endAt;', 'a stop can lengthen an effect', FBS)
m('se-td-store', SE, 'data.setState(data.opaque, self, Effects::kTicksRunState, ran);', '(void)ran;', 'the run count is not kept', FBS)
m('se-td-step', SE, 'float end = static_cast<float>(Effects::LifetimeTicks(lifetime, ctx->deltaTime));', 'float end = static_cast<float>(Effects::LifetimeTicks(lifetime, 1.0f / 60.0f));', 'the lifetime is read in ticks of 1/60 whatever the fixed step is', FBS)
m('se-td-default', SE, 'const float lifetime = data.param(data.opaque, self, Effects::kLifetimeParameter, Effects::kDefaultLifetimeSeconds);', 'const float lifetime = data.param(data.opaque, self, Effects::kLifetimeParameter, 0.0f);', 'an effect with no Lifetime lives one tick and not a second', FBS)

# ---- The queued form
m('se-q-cap', SE, 'ScriptEngine::PendingCommands& queue = commandsFor(registry);\n    if (queue.spawns.size() >= kMaxSpawnsPerFrame) return SUPERSONIC_ENTITY_NONE;\n\n    EntityIds::Attach(registry);', 'ScriptEngine::PendingCommands& queue = commandsFor(registry);\n    if (queue.spawns.size() > kMaxSpawnsPerFrame) return SUPERSONIC_ENTITY_NONE;\n\n    EntityIds::Attach(registry);', 'a tick can queue one effect past the cap of 256', FBS)
m('se-q-params', SE, 'spawn.hasParameters = true;\n        spawn.parameters = *parameters;', 'spawn.parameters = *parameters;', 'an effect asked for with parameters is spawned plain', FBS)
m('se-q-position', SE, 'spawn.position = position;\n    spawn.reservedId = reserved;', 'spawn.position = position * 0.0f;\n    spawn.reservedId = reserved;', 'an effect is made at the origin', FBS)
m('se-q-reserve', SE, 'spawn.reservedId = reserved;\n    if (parameters) {', 'if (parameters) {', 'the effect is made with an id of its own and the token names nothing', FBS)

# ---- The ABI block
m('eb-flags', EB, 'parameters.flags = params->flags & (Effects::kApplyColour | Effects::kApplyCountScale | Effects::kApplyLifetime);', 'parameters.flags = params->flags;', 'a flag of a later minor is read as a part this engine has', FBS)

# ---- The glue
m('af-prefix-anywhere', AF, 'if (eventName.size() > kCueEventPrefix.size() && eventName.substr(0, kCueEventPrefix.size()) == kCueEventPrefix) {', 'if (eventName.size() > kCueEventPrefix.size() && eventName.find(kCueEventPrefix) != std::string_view::npos) {', 'a name that has `cue:` anywhere is a cue', GLUE)
m('af-sprite-counter', AF, 'pushCue(registry, event.entity, named.path, tick, false);', 'pushCue(registry, event.entity, named.path, tick - tick, false);', 'a sprite cue\'s counter is not the tick', GLUE)
m('af-sprite-flag', AF, 'pushCue(registry, event.entity, named.path, tick, false);', 'pushCue(registry, event.entity, named.path, tick, true);', 'a sprite cue is marked as a frame request', GLUE)
m('af-skeletal-flag', AF, 'pushCue(registry, event.entity, named.path, 0, true);', 'pushCue(registry, event.entity, named.path, 0, false);', 'a skeletal cue is not marked as a frame request, and its counter is 0', GLUE)
m('af-skeletal-spawn', AF, '++queue.refusedEffects;', '++queue.refusedEffects;\n        ScriptEngine::QueueEffect(registry, std::string(named.path).c_str(), positionOf(registry, event.entity), nullptr);', 'a skeletal effect is made, from frame state', GLUE)
m('af-cap', AF, 'if (queue.requests.size() >= kMaxPresentationCues) {', 'if (queue.requests.size() > kMaxPresentationCues) {', 'the queue holds one past its bound', GLUE)
m('af-key', AF, 'request.key = RandomService::EntitySalt(registry, entity);', 'request.key = 0;', 'every entity\'s footstep is the same draw', GLUE)

# ---- The audio system's drain
m('au-ordinal', AU, 'ordinal = entry.count++;', 'ordinal = entry.count;', 'two sounds of one cue and key in a frame draw alike', FB)
m('au-key', AU, 'resolve.key = request.key;', 'resolve.key = 0;', 'the entity\'s key is not in the draw', FB)
m('au-restore', AU, 'history = before;', '(void)before;', 'a sound the engine did not start is remembered by the cue', FB)
m('au-gain-zero', AU, 'if (!(spatial.gain > 0.0f)) continue;', '', 'a sound from past the range starts a voice at no volume', FB)
m('au-drain-spent', AU, 'requests.swap(queue->requests);', 'requests = queue->requests;', 'a request is played again every frame', FB)

# ---- The sound cue and the presentation stream (their bits are held to tools/cue_ref.py; these are the mutants of the arithmetic a replay does not see)
m('sc-cooldown-eq', SC, 'now - history.lastAt < static_cast<double>(cooldown)', 'now - history.lastAt <= static_cast<double>(cooldown)', 'a cue is quiet for the whole cooldown and one instant more', FB)
m('sc-norepeat', SC, 'units[static_cast<size_t>(history.last)] = 0;', '(void)units;', 'NoRepeat repeats', FB)
m('sc-shuffle-swap', SC, 'if (order[0].second == before[static_cast<size_t>(k - 1)].second) std::swap(order[0], order[1]);', '', 'a shuffle round begins with the clip the last one ended on', FB)
m('sc-last', SC, 'history.last = pick;', '', 'the cue forgets what it played', FB)
m('sc-volume-draw', SC, 'result.volume = PresentationRandom::Lerp(volumeMin, volumeMax, PresentationRandom::Draw(key, PresentationRandom::kDrawVolume));', 'result.volume = PresentationRandom::Lerp(volumeMin, volumeMax, PresentationRandom::Draw(key, PresentationRandom::kDrawPitch));', 'volume and pitch are one draw', FB)
m('pr-ordinal', PR, 'return RandomService::Hash(key, ordinal);', 'return RandomService::Hash(key, ordinal & 0u);', 'the ordinal is not in the key', FB)
m('pr-caller', PR, 'key = RandomService::Hash(key, callerKey);', 'key = RandomService::Hash(key, callerKey & 0u);', 'the caller is not in the key', FB)
m('pr-below', PR, 'return static_cast<uint32_t>((high * static_cast<uint64_t>(total)) >> 32);', 'return static_cast<uint32_t>((high * static_cast<uint64_t>(total)) >> 31);', 'a pick is out of range', FB)


# ---- The second tier: the same code, one boundary or one statement at a time (cheap to run, so they are all kept)
m('ef-lifetime-ceil', EF, 'const uint32_t whole = static_cast<uint32_t>(std::floor(ticks));', 'const uint32_t whole = static_cast<uint32_t>(std::ceil(ticks));', 'a lifetime rounds up a tick when it is not a whole number of ticks', FB)
m('ef-lifetime-step-nan', EF, '    if (!(tickSeconds > 0.0f) || !std::isfinite(tickSeconds)) return 1;\n    if (!(seconds > 0.0f) || !std::isfinite(seconds)) return 1;', '    if (!(tickSeconds > 0.0f)) return 1;\n    if (!(seconds > 0.0f) || !std::isfinite(seconds)) return 1;', 'an infinite step is a lifetime of no ticks and not one', FB)
m('ef-scale-no-half', EF, 'static_cast<double>(count) * static_cast<double>(scale) + 0.5);', 'static_cast<double>(count) * static_cast<double>(scale));', 'a count is floored and not rounded to the nearest', FB)
m('ef-scale-cap', EF, 'if (!(scaled < static_cast<double>(kMaxScaledCount))) return kMaxScaledCount;', 'if (!(scaled < static_cast<double>(kMaxScaledCount))) return kMaxScaledCount - 1;', 'the largest scaled count is one short of the cap', FB)
m('ef-stop-floor', EF, 'const double ticks = std::ceil(static_cast<double>(particleLifetime) / static_cast<double>(tickSeconds) - kHair);', 'const double ticks = std::floor(static_cast<double>(particleLifetime) / static_cast<double>(tickSeconds) - kHair);', 'a stopped effect ends before its last particle has gone', FB)
m('ef-stop-min', EF, 'return ticks < 1.0 ? 1u : static_cast<uint32_t>(ticks);', 'return static_cast<uint32_t>(ticks);', 'an effect with no emitters ends in no ticks', FB)
m('ef-tint-end', EF, 'emitter.endColor = glm::vec4(colour.x, colour.y, colour.z, emitter.endColor.w * colour.w);', 'emitter.endColor = glm::vec4(emitter.endColor);', 'the end colour is not tinted', FB)
m('ef-scale-rate', EF, 'emitter.emitRate *= scale;', 'emitter.emitRate += 0.0f;', 'the rate is not scaled', FB)
m('ef-scale-bursts', EF, 'for (EmitterBurst& burst : emitter.bursts) burst.count = ScaleCount(burst.count, scale);', 'for (EmitterBurst& burst : emitter.bursts) burst.count = burst.count + 0u;', 'the bursts are not scaled', FB)
m('ef-scale-capacity', EF, 'emitter.maxParticles = ScaleCount(emitter.maxParticles, scale);', 'emitter.maxParticles = emitter.maxParticles + 0u;', 'the capacity is not scaled', FB)
m('ef-play-flag-scale', EF, 'if ((parameters->flags & kApplyCountScale) != 0 && parameters->countScale > 0.0f && std::isfinite(parameters->countScale)) {', 'if (parameters->countScale > 0.0f && std::isfinite(parameters->countScale)) {', 'a count scale is applied whether or not the flag asked for it', FB)
m('ef-play-flag-life', EF, 'if ((parameters->flags & kApplyLifetime) != 0) {', 'if (true) {', 'a lifetime is given whether or not the flag asked for it', FB)
m('ef-play-usable', EF, 'giveLifetime(registry, root, usableSeconds(parameters->lifetime, tick));', 'giveLifetime(registry, root, parameters->lifetime + 0.0f * usableSeconds(parameters->lifetime, tick));', 'a lifetime that is not a number is written into the parameter', FB)
m('ef-usable-fallback', EF, 'return (seconds > 0.0f && std::isfinite(seconds)) ? seconds : tickSeconds;', 'return (seconds > 0.0f && std::isfinite(seconds)) ? seconds : seconds + 0.0f * tickSeconds;', 'the same: the fallback of an unusable lifetime is gone', FB)
m('ef-give-replace', EF, '*found = lifetimeSeconds;', '*found = *found + 0.0f * lifetimeSeconds;', 'a root that has the lifetime script keeps its authored lifetime', FB)
m('ef-give-enabled', EF, 'script.isEnabled = true;\n    script.parameters.emplace_back(kLifetimeParameter, lifetimeSeconds);\n    return true;', 'script.parameters.emplace_back(kLifetimeParameter, lifetimeSeconds);\n    return true;', 'the script given to a script-less root is not enabled', FB)
m('ef-stop-longest', EF, 'if (emitter->particleLifetime > longest && std::isfinite(emitter->particleLifetime)) longest = emitter->particleLifetime;', 'if (emitter->particleLifetime < longest && std::isfinite(emitter->particleLifetime)) longest = emitter->particleLifetime;', 'the end waits for no particle', FB)
m('ef-stop-script-life', EF, 'script->parameters.emplace_back(kLifetimeParameter, 2.0f * static_cast<float>(kMaxLifetimeTicks) * tick);', 'script->parameters.emplace_back(kLifetimeParameter, 1.0f * tick);', 'the script given to a script-less root ends it after a tick whatever the stop says', FB)
m('ef-stop-other', EF, 'if (script && script->scriptName != kTimedDestroyScript) {', 'if (false) {', 'a root with another script is written an end it will never read, and the stop says it ended it', FB)
m('ef-stop-invalid', EF, 'if (root == entt::null || !registry.valid(root)) return false;', 'if (root == entt::null) return false;', 'a stale root is read', FB)
m('se-td-endat-negative', SE, 'if (endAt >= 0.0f && endAt < end) end = endAt;   // a NaN is neither', 'if (endAt < end) end = endAt;', 'an unset end (-1) ends the entity at once', FBS)
m('se-td-guard', SE, 'if (!ctx->data || !ctx->world || !ctx->world->destroyEntity) return;\n    const SupersonicScriptData& data = *ctx->data;\n    const SupersonicEntity self = ctx->entityId;', 'const SupersonicScriptData& data = *ctx->data;\n    const SupersonicEntity self = ctx->entityId;', 'a context with no data block is dereferenced', FBS)
m('se-stop-cap', SE, 'if (queue.stopEffects.size() >= kMaxSpawnsPerFrame) return 0;', 'if (queue.stopEffects.size() > kMaxSpawnsPerFrame) return 0;', 'a tick can queue one stop past the cap', FBS)
m('se-stop-sort', SE, 'const PendingCommands::StopEffectOp& b) { return a.id < b.id; });', 'const PendingCommands::StopEffectOp& b) { return a.id > b.id; });', 'the stops are applied in descending id order (EQUIVALENT if Stop is idempotent in the order of distinct effects)', FBS)
m('se-stop-unique', SE, 'const PendingCommands::StopEffectOp& b) { return a.id == b.id; }),', 'const PendingCommands::StopEffectOp& b) { return a.id == b.id && false; }),', 'two stops of one effect are both applied (EQUIVALENT: a second stop never lengthens the first)', FBS)
m('se-stop-after-spawns', SE, 'if (root == entt::null || !registry.valid(root)) continue;\n            Effects::Stop(registry, root);', 'if (root == entt::null || !registry.valid(root)) continue;\n            if (false) Effects::Stop(registry, root);', 'the queued stops do nothing', FBS)
m('eb-colour', EB, 'parameters.colour = glm::vec4(params->colour[0], params->colour[1], params->colour[2], params->colour[3]);', 'parameters.colour = glm::vec4(params->colour[0], params->colour[1], params->colour[2], 1.0f);', 'the tint\'s alpha is lost', FBS)
m('eb-null-position', EB, 'const glm::vec3 where = position ? glm::vec3(position[0], position[1], position[2]) : glm::vec3(0.0f);', 'const glm::vec3 where = glm::vec3(position[0], position[1], position[2]);', 'a null position is dereferenced', FBS)
m('eb-null-opaque', EB, 'if (registry == nullptr || prefabPath == nullptr || *prefabPath == \'\\0\') return SUPERSONIC_ENTITY_NONE;', 'if (prefabPath == nullptr || *prefabPath == \'\\0\') return SUPERSONIC_ENTITY_NONE;', 'a null opaque is dereferenced', FBS)
m('af-prefix-empty', AF, 'if (eventName.size() > kCueEventPrefix.size() && eventName.substr(0, kCueEventPrefix.size()) == kCueEventPrefix) {', 'if (eventName.size() >= kCueEventPrefix.size() && eventName.substr(0, kCueEventPrefix.size()) == kCueEventPrefix) {', '`cue:` alone is a cue with no path', GLUE)
m('af-prefix-fx-empty', AF, 'if (eventName.size() > kEffectEventPrefix.size() && eventName.substr(0, kEffectEventPrefix.size()) == kEffectEventPrefix) {', 'if (eventName.size() >= kEffectEventPrefix.size() && eventName.substr(0, kEffectEventPrefix.size()) == kEffectEventPrefix) {', '`fx:` alone is an effect with no path', GLUE)
m('af-prefix-swapped', AF, 'return {Kind::Cue, eventName.substr(kCueEventPrefix.size())};', 'return {Kind::Effect, eventName.substr(kCueEventPrefix.size())};', 'a cue is an effect', GLUE)
m('af-sprite-finished', AF, 'if (event.kind != AnimationEvent::SpriteFrame) continue;', 'if (false) continue;', 'a Finished entry is read as a name (EQUIVALENT: it has none)', GLUE)
m('af-sprite-valid', AF, 'if (!registry.valid(event.entity)) continue;\n        if (named.kind == Kind::Cue) {\n            pushCue(registry, event.entity, named.path, tick, false);', 'if (named.kind == Kind::Cue) {\n            pushCue(registry, event.entity, named.path, tick, false);', 'an event on an entity that is gone is read', GLUE)
m('af-sprite-position', AF, 'ScriptEngine::QueueEffect(registry, path.c_str(), positionOf(registry, event.entity), nullptr);', 'ScriptEngine::QueueEffect(registry, path.c_str(), glm::vec3(0.0f), nullptr);', 'an effect is made at the origin', GLUE)
m('af-skeletal-kind', AF, 'if (event.kind != AnimationEvent::SkeletalKey) continue;', 'if (event.kind != AnimationEvent::SkeletalFinished) continue;', 'a skeletal key is ignored', GLUE)
m('af-skeletal-refuse', AF, '++queue.refusedEffects;', '(void)queue;', 'a refused effect is not counted', GLUE)
m('af-warn-once', AF, 'if (!queue.warnedSkeletalEffect) {\n            queue.warnedSkeletalEffect = true;', 'if (true) {\n            queue.warnedSkeletalEffect = true;', 'the refusal is logged on every key', GLUE)
m('af-dropped', AF, '        ++queue.dropped;\n        return;', '        return;', 'a refused request is not counted', GLUE)
m('af-nonfinite', AF, 'if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) return glm::vec3(0.0f);', '', 'a position that is not a number is queued', GLUE)
m('au-frame-counter', AU, 'resolve.counter = request.frameCounter ? histories.frames : request.counter;', 'resolve.counter = request.counter;', 'a frame request is drawn for the counter it carries (0)', FB)
m('au-tick-counter', AU, 'resolve.counter = request.frameCounter ? histories.frames : request.counter;', 'resolve.counter = histories.frames;', 'a tick request is drawn for the frame count', FB)
m('au-ordinal-clock', AU, 'entry.frameCounter == request.frameCounter) {', 'true) {', 'a tick request and a frame request share their ordinals', FB)
m('au-now', AU, 'resolve.now = histories.now;', 'resolve.now = 0.0;', 'a cooldown never ends', FB)
m('au-volume', AU, 'params.volume = std::clamp(numberOrZero(chosen.volume) * spatial.gain, 0.0f, 1.0f);', 'params.volume = std::clamp(numberOrZero(chosen.volume), 0.0f, 1.0f);', 'distance does not make a sound quieter', FB)
m('au-cue-volume', AU, 'params.volume = std::clamp(numberOrZero(chosen.volume) * spatial.gain, 0.0f, 1.0f);', 'params.volume = std::clamp(spatial.gain, 0.0f, 1.0f);', 'the cue\'s volume is lost', FB)
m('au-pan', AU, 'params.pitch = chosen.pitch;\n        params.pan = spatial.pan;', 'params.pitch = chosen.pitch;\n        params.pan = 0.0f;', 'a sound from the right is heard in the middle', FB)
m('au-pitch', AU, 'params.pitch = chosen.pitch;', 'params.pitch = 1.0f;', 'the cue\'s pitch is lost', FB)
m('au-group', AU, 'params.group = AudioGroups::Sfx;\n        params.priority = 128;\n        const std::string& clip', 'params.group = AudioGroups::Music;\n        params.priority = 128;\n        const std::string& clip', 'the sound is in another group', FB)
m('au-played-clear', AU, 'queue->played.clear();', '', 'what the last drain started is kept', FB)
m('au-empty-return', AU, 'if (queue->requests.empty()) return;', '', 'EQUIVALENT: an empty queue is a loop of nothing (but the histories are made)', FB)
m('au-update-call', AU, 'drainCueRequests(registry, audio, listener);', 'if (false) drainCueRequests(registry, audio, listener);', 'the audio system never drains the queue', FB)
m('au-cue-missing', AU, 'const SoundCue* cue = library.Acquire(request.cue);\n        if (!cue) continue;', 'const SoundCue* cue = library.Acquire(request.cue);', 'a missing cue is dereferenced', FB)
m('sc-cooldown-first', SC, 'if (history.plays > 0 && cooldown > 0.0f &&', 'if (cooldown > 0.0f &&', 'a cue that has never sounded is in its cooldown at time 0', FB)
m('sc-now-nan', SC, 'const double now = std::isfinite(request.now) ? request.now : 0.0;', 'const double now = request.now;', 'a time that is not a number is kept as the cue\'s last sound', FB)
m('sc-empty', SC, 'if (eligible == 0) return result;   // Empty', 'if (false) return result;', 'a cue with no clip that can play is asked for one', FB)
m('sc-plays', SC, '++history.plays;', '', 'the cue forgets how many it has played', FB)
m('sc-last-at', SC, 'history.lastAt = now;', '', 'the cue forgets when it played', FB)
m('sc-clip-draw', SC, 'PresentationRandom::Below(PresentationRandom::Draw(key, PresentationRandom::kDrawClip), static_cast<uint32_t>(total));', 'PresentationRandom::Below(PresentationRandom::Draw(key, PresentationRandom::kDrawVolume), static_cast<uint32_t>(total));', 'the clip and the volume are one draw', FB)
m('pr-lerp-order', PR, 'if (!(hi > lo)) return lo;', 'if (!(hi >= lo)) return lo;', 'EQUIVALENT: hi == lo is lo + 0 * unit', FB)
