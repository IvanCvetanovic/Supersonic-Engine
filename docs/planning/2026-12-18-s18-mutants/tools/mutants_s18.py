# The mutants of S18 (easing and tween, sprite events, skeletal events, sockets, the script ABI's animation block 14.12, the sample AnimationDemoScript, the hash fold, the codec keys, the tick's and the app's wiring).
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
# MUTANTS_MODULE=mutants_s18 python3 run_mutants.py WT OUT [ids|all]   (the S13 harness, from S2's)
ES = 'src/core/Easing.cpp'
TW = 'src/core/TweenSystem.cpp'
SV = 'src/core/SpriteEvents.cpp'
CE = 'src/core/ClipEvents.cpp'
AS = 'src/core/AnimationSystem.cpp'
SK = 'src/core/SocketSystem.cpp'
SE = 'src/core/ScriptEngine.cpp'
SH = 'src/core/StateHash.cpp'
CC = 'src/core/ComponentCodec.cpp'
SD = 'src/core/SimulationDriver.cpp'
SA = 'src/core/SupersonicApp.cpp'
SP = 'plugins/sample_scripts/SampleScripts.cpp'
DEFAULT_SUITES = ['test_tween', 'test_sprite', 'test_skeletal', 'test_scriptabi', 'test_scripts', 'test_simdriver']
EASE = ['test_tween', 'test_scriptabi']
TWEEN = ['test_tween', 'test_scriptabi', 'test_simdriver']
SPRITE = ['test_sprite', 'test_simdriver']
SKEL = ['test_skeletal']
ABI = ['test_scriptabi', 'test_scripts']
HASH = ['test_tween', 'test_simdriver']
CODEC = ['test_sprite', 'test_skeletal', 'test_serialize']

M = []
def m(id, file, old, new, what, suites=None, build=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites, build=build))

# ---- Easing (pure; the bits are pinned against tools/easing_ref.py)
m('e1-end-not-exact', ES, 'if (t >= 1.0f) return 1.0f;', 'if (t > 1.0f) return 1.0f;', 'a t of exactly 1 goes through the curve, so an elastic or a back curve does not land on its target to the bit', EASE)
m('e1-nan-through', ES, 'if (!(t > 0.0f)) return 0.0f; // also a NaN', 'if (t < 0.0f) return 0.0f; // also a NaN', 'a NaN reaches the curve and comes out NaN', EASE)
m('e1-back-c2', ES, 'constexpr double kBackC2 = kBackC1 * 1.525;', 'constexpr double kBackC2 = kBackC1 * 1.5;', 'the in-out back curve overshoots by another constant', EASE)
m('e1-bounce-n1', ES, 'constexpr double kBounceN1 = 7.5625;', 'constexpr double kBounceN1 = 7.5;', 'every bounce curve', EASE)
m('e1-expo-in-offset', ES, 'if (mode == In) return pow2(10.0 * t - 10.0);', 'if (mode == In) return pow2(10.0 * t - 9.0);', 'in-expo is shifted', EASE)
m('e1-power-loop', ES, 'for (int i = 1; i < n; ++i) r = r * x;', 'for (int i = 1; i <= n; ++i) r = r * x;', 'every polynomial curve is one degree too high', EASE)
m('e1-quart-scale', ES, 'n == 4 ? 8.0', 'n == 4 ? 4.0', 'in-out quart rises at the wrong rate', EASE)
m('e1-circ-out-sign', ES, 'if (mode == Out) return std::sqrt(1.0 - (t - 1.0) * (t - 1.0));', 'if (mode == Out) return std::sqrt(1.0 - (t + 1.0) * (t + 1.0));', 'out-circ takes the root of a negative', EASE)
m('e1-name-outback', ES, '"InBack",    "OutBack",    "InOutBack"', '"InBack",    "OutBak",    "InOutBack"', 'a curve is called by the wrong name', EASE)
m('e1-kind-past-table', ES, 'if (kind == kLinear || kind >= kCount) return t;', 'if (kind == kLinear || kind > kCount) return t;', 'kind 31, one past the table, is read as a bounce', EASE)
m('e1-sine-out', ES, 'if (mode == Out) return dsin(t * kHalfPi);', 'if (mode == Out) return dcos(t * kHalfPi);', 'out-sine is a cosine', EASE)
m('e1-elastic-c5', ES, 'constexpr double kElasticC5 = (2.0 * kPi) / 4.5;', 'constexpr double kElasticC5 = (2.0 * kPi) / 4.0;', 'in-out elastic rings at another rate', EASE)
m('e1-mode-decode', ES, 'const uint32_t mode = (kind - 1u) % 3u;', 'const uint32_t mode = kind % 3u;', 'every curve takes the wrong mode', EASE)
m('e1-family-decode', ES, 'const uint32_t family = (kind - 1u) / 3u;', 'const uint32_t family = kind / 3u;', 'every curve takes the wrong family', EASE)

# ---- TweenSystem
m('t1-pingpong-return', TW, '(2.0f * tween.duration - tween.elapsed) / tween.duration', '(tween.duration - tween.elapsed) / tween.duration', 'the return half of a ping-pong runs the wrong way', TWEEN)
m('t1-pingpong-boundary', TW, 'tween.loop == TweenLoop::PingPong && tween.elapsed > tween.duration', 'tween.loop == TweenLoop::PingPong && tween.elapsed >= tween.duration', 'EQUIVALENT: at elapsed == duration the forward fraction and the return fraction are both exactly 1', ['test_tween', 'test_simdriver'])
m('t1-once-end-strict', TW, 'if (tween.elapsed >= tween.duration) {\n            tween.elapsed = tween.duration;', 'if (tween.elapsed > tween.duration) {\n            tween.elapsed = tween.duration;', 'a Once tween whose step lands exactly on the duration finishes a tick late', TWEEN)
m('t1-loop-fmod', TW, 'if (tween.elapsed >= tween.duration) tween.elapsed = std::fmod(tween.elapsed, tween.duration);', 'if (tween.elapsed >= tween.duration) tween.elapsed = 0.0f;', 'a loop loses the part of the step past its end', TWEEN)
m('t1-pingpong-period', TW, 'const float period = 2.0f * tween.duration;', 'const float period = tween.duration;', 'a ping-pong has the period of a loop', TWEEN)
m('t1-negative-dt', TW, 'if (dt > 0.0f) tween.elapsed += dt;', 'tween.elapsed += dt;', 'a negative step runs a tween backwards', TWEEN)
m('t1-sample-lerp', TW, 'tween.from[i] * (1.0f - e) + tween.to[i] * e', 'tween.from[i] + (tween.to[i] - tween.from[i]) * e', 'the lerp that does not land on `to` exactly', TWEEN)
m('t1-sample-channels', TW, 'out[i] = i < channels ? tween.from[i]', 'out[i] = i < channels - 1 ? tween.from[i]', 'a sample loses its last channel (a tint its alpha)', TWEEN)
m('t1-sample-unused-zero', TW, ': 0.0f;\n    }\n}\n\nvoid Current', ': 1.0f;\n    }\n}\n\nvoid Current', 'the unused channels of a sample are not zero', TWEEN)
m('t1-start-instant-finished', TW, 'Sample(tween, 1.0f, value);\n        tween.finished = true;', 'Sample(tween, 1.0f, value);', 'an instant tween never finishes', TWEEN)
m('t1-start-first-value', TW, 'Sample(tween, 0.0f, value);', 'Sample(tween, 1.0f, value);', 'a tween starts at its end', TWEEN)
m('t1-start-loop-zero', TW, 'if (loop != TweenLoop::Once && !(duration > 0.0f)) return 0;', 'if (false) return 0;', 'a looping tween of no length is accepted', TWEEN)
m('t1-start-cap', TW, 'if (component.tweens.size() >= kMaxTweensPerEntity) return 0;', 'if (component.tweens.size() > kMaxTweensPerEntity) return 0;', 'a seventeenth tween is accepted', TWEEN)
m('t1-start-state-name', TW, "if (target == TweenTarget::StateValue && (name == nullptr || name[0] == '\\0')) return 0;", '', 'a state tween with no name is accepted', TWEEN)
m('t1-start-negative-duration', TW, 'if (!std::isfinite(duration) || duration < 0.0f) return 0;', 'if (!std::isfinite(duration)) return 0;', 'a negative duration is accepted', TWEEN)
m('t1-start-nonfinite-to', TW, 'if (!allFinite(from, channels) || !allFinite(to, channels)) return 0;', 'if (!allFinite(from, channels)) return 0;', 'a non-finite end value is accepted', TWEEN)
m('t1-start-no-target', TW, 'if (!hasTarget(registry, entity, target)) return 0;', 'if (!hasTarget(registry, entity, target) && false) return 0;', 'a tween of a component the entity lacks is accepted', TWEEN)
m('t1-stop-all', TW, 'return id == 0 || tween.id == id;', 'return tween.id == id;', 'Stop with id 0 stops nothing', TWEEN)
m('t1-stop-removes-component', TW, 'if (component->tweens.empty()) registry.remove<TweenComponent>(entity);', '', 'the last Stop leaves an empty component (and a hash fold)', TWEEN)
m('t1-isactive-finished', TW, 'if (tween.id == id) return !tween.finished;', 'if (tween.id == id) return true;', 'a finished tween is still active', TWEEN)
m('t1-update-keeps-finished', TW, '[](const Tween& tween) { return tween.finished; }),', '[](const Tween& tween) { return tween.finished && false; }),', 'a finished tween is never removed', TWEEN)
m('t1-update-inactive', TW, 'if (anyInactive && !Activation::IsActive(registry, entity)) continue;', 'if (anyInactive && !Activation::IsActive(registry, entity) && false) continue;', 'a tween on a switched-off entity runs', TWEEN)
m('t1-update-lost-target', TW, 'if (!write(registry, entity, tween, value)) tween.finished = true;', 'write(registry, entity, tween, value);', 'a tween whose component went away runs for ever', TWEEN)
m('t1-update-spent', TW, 'for (const entt::entity entity : spent) registry.remove<TweenComponent>(entity);', '', 'an emptied TweenComponent is kept', TWEEN)
m('t1-write-state-new', TW, 'script->state.emplace_back(tween.name, v[0]);', '', 'a state entry that does not exist is never made', TWEEN)
m('t1-write-scale', TW, 'transform->scale = glm::vec3(v[0], v[1], v[2]);', 'transform->scale = glm::vec3(v[0], v[0], v[0]);', 'a scale tween writes one channel three times', TWEEN)
m('t1-write-ortho', TW, 'camera->orthoHeight = v[0];', 'camera->orthoHeight = v[1];', 'a camera tween writes the wrong channel', TWEEN)
m('t1-channels-tint', TW, 'case TweenTarget::MaterialTint: return 4;', 'case TweenTarget::MaterialTint: return 3;', 'a tint has three channels', TWEEN)
m('t1-fraction-finished', TW, 'if (tween.finished || !(tween.duration > 0.0f)) return 1.0f;', 'if (!(tween.duration > 0.0f)) return 1.0f;', 'EQUIVALENT: a finished Once tween has elapsed == duration, which is fraction 1 either way', TWEEN)

# ---- SpriteEvents
m('v1-wrap-cell-zero', SV, 'out.entered.push_back(0);', '', 'a loop wrapping to cell 0 enters nothing', SPRITE)
m('v1-finished-flag', SV, 'out.finished = true;', '', 'a run that stops reports no finish', SPRITE)
m('v1-budget-off-by-one', SV, 'if (budget-- == 0) {', 'if (--budget == 0) {', 'the event step budget is one less than Advance\'s', SPRITE)
m('v1-still-frame', SV, 'if (count == 1) {\n        sprite.frame = 0;', 'if (count == 1) {', 'a still keeps a frame Advance would reset', SPRITE)
m('v1-finish-elapsed', SV, 'sprite.playing = false;\n        sprite.elapsed = 0.0f;\n        out.finished = true;', 'sprite.playing = false;\n        out.finished = true;', 'the copy keeps the time Advance zeroes on stopping', SPRITE)
m('v1-isfinished-loop', SV, 'if (sprite.loop || sprite.playing) return false;', 'if (sprite.playing) return false;', 'a looping run that is stopped on its last cell reads as finished', SPRITE)
m('v1-isfinished-stills', SV, 'return count > 1 && sprite.frame == count - 1;', 'return count > 0 && sprite.frame == count - 1;', 'a still reads as finished', SPRITE)
m('v1-collect-no-clear', SV, '    events->sprite.clear();\n\n    const bool anyInactive', '\n    const bool anyInactive', 'last tick\'s sprite events are still in the list', SPRITE)
m('v1-collect-empty-view', SV, 'if (view.begin() == view.end()) {\n        Clear(registry);', 'if (view.begin() == view.end()) {', 'removing the last track leaves its events in the list', SPRITE)
m('v1-collect-inactive', SV, 'if (anyInactive && !Activation::IsActive(registry, entity)) continue;', 'if (anyInactive && !Activation::IsActive(registry, entity) && false) continue;', 'a switched-off flipbook speaks', SPRITE)
m('v1-collect-key-match', SV, 'if (key.frame != cell) continue;', 'if (key.frame > cell) continue;', 'a key fires for every later cell', SPRITE)
m('v1-collect-name-id', SV, 'event.nameId = EventQueue::NameId(key.name);', 'event.nameId = 0;', 'an event has no name id', SPRITE)
m('v1-collect-cap', SV, 'if (events->sprite.size() >= kMaxEventsPerList) {', 'if (events->sprite.size() > kMaxEventsPerList) {', 'the list holds one entry too many', SPRITE)
m('v1-collect-truncated', SV, 'if (step.truncated) ++events->dropped;', '', 'a step past the budget is not counted', SPRITE)
m('v1-collect-finish-frame', SV, 'event.frame = step.after.frame;', 'event.frame = 0;', 'a finish names cell 0', SPRITE)
m('v1-clear-held', SV, 'if (auto* events = registry.ctx().find<AnimationEvents>()) events->sprite.clear();', 'if (auto* events = registry.ctx().find<AnimationEvents>()) (void)events;', 'a held tick leaves last tick\'s events', SPRITE)
m('v1-kind-finished', SV, 'event.kind = AnimationEvent::SpriteFinished;', 'event.kind = AnimationEvent::SpriteFrame;', 'a finish is reported as a frame event', SPRITE)

# ---- ClipEvents and the animator
m('c1-start-included', CE, 'for (uint32_t i = upper(start); i < last; ++i) keys.push_back(i);', 'for (uint32_t i = lower(start); i < last; ++i) keys.push_back(i);', 'a key at the start of an advance fires twice', SKEL)
m('c1-end-excluded', CE, 'const uint32_t last = upper(end);', 'const uint32_t last = lower(end);', 'a key at the end of an advance is missed', SKEL)
m('c1-reached-end-strict', CE, 'result.reachedEnd = end >= duration;', 'result.reachedEnd = end > duration;', 'a clip that lands exactly on its end does not finish', SKEL)
m('c1-backward-first', CE, 'for (uint32_t i = lower(start); i-- > first;) keys.push_back(i);\n            result.reachedEnd = end <= 0.0f;', 'for (uint32_t i = lower(start); i-- > first + 1;) keys.push_back(i);\n            result.reachedEnd = end <= 0.0f;', 'a non-looping backward advance misses its last key', SKEL)
m('c1-backward-ceil', CE, 'const double lapLow = std::ceil(static_cast<double>(advanced) / d) - 1.0;', 'const double lapLow = std::ceil(static_cast<double>(advanced) / d);', 'a backward loop misses the lap its end lands in', SKEL)
m('c1-laps-truncate', CE, 'lapLow = lapHigh - kMaxLapsPerAdvance;', 'lapLow = lapHigh - kMaxLapsPerAdvance - 1;', 'a hitch of many laps reports one lap too many', SKEL)
m('c1-delta-zero', CE, '|| !std::isfinite(delta) || delta == 0.0f) {', '|| !std::isfinite(delta)) {', 'EQUIVALENT (argued): a zero delta crosses nothing by arithmetic in both branches', SKEL)
m('c1-time-range', CE, 'time < 0.0 || time > static_cast<double>(clip->duration)', 'time < 0.0', 'a key past the end of its clip is kept', SKEL)
m('c1-name-required', CE, "if (!entry[\"name\"].IsString() || entry[\"name\"].AsString().empty()) {", "if (!entry[\"name\"].IsString()) {", 'a key with an empty name is kept', SKEL)
m('c1-cap', CE, 'if (clip->events.size() >= kMaxEventsPerClip) {', 'if (clip->events.size() > kMaxEventsPerClip) {', 'a clip keeps one key more than 256', SKEL)
m('c1-sort', CE, 'return a.time < b.time; });\n        result.attached', 'return a.time > b.time; });\n        result.attached', 'keys are sorted latest first', SKEL)
m('c1-load-clears', CE, 'for (AnimationClip& clip : clips) clip.events.clear();\n\n    const std::string path', 'const std::string path', 'a reload that lost its sidecar keeps its events', SKEL)
m('a1-finished-strict', AS, 'animator.time >= clip->duration) ||', 'animator.time > clip->duration) ||', 'a clip that plays once never finishes (the clock clamps at the end)', SKEL)
m('a1-finished-no-clip', AS, 'animator.finished = false;\n            continue;', 'continue;', 'an animator whose clip went away stays finished', SKEL)
m('a1-clear-list', AS, 'if (events != nullptr) events->skeletal.clear();', '', 'last frame\'s skeletal events are still in the list', SKEL)
m('a1-event-time', AS, 'event.time = key.time;', 'event.time = 0.0f;', 'a skeletal event has no time', SKEL)
m('a1-event-clip', AS, 'event.clip = clip->name;\n            pushSkeletal(registry, events, std::move(event));\n        }\n        if (crossed.truncated', 'pushSkeletal(registry, events, std::move(event));\n        }\n        if (crossed.truncated', 'a skeletal key does not name its clip', SKEL)
m('a1-skip-no-events', AS, 'if (clip->events.empty() && animator.loop) continue;', 'if (clip->events.empty()) continue;', 'a clip with no keys that plays once never reports its finish', SKEL)
m('a1-truncated', AS, 'if (crossed.truncated && events != nullptr) ++events->dropped;', '', 'a hitch past the laps limit is not counted', SKEL)
m('a1-joint-matrix', AS, 'return jointMatrices[joint] * glm::inverse(skeleton.joints[joint].inverseBind);', 'return jointMatrices[joint];', 'the joint matrix keeps the inverse bind', SKEL)

# ---- Sockets
m('k1-placed-order', SK, 'registry.get<WorldTransformComponent>(item.target).matrix * item.joint * item.offset;', 'item.joint * registry.get<WorldTransformComponent>(item.target).matrix * item.offset;', 'the target\'s world matrix is on the wrong side of the joint', SKEL)
m('k1-offset-order', SK, '.matrix * item.joint * item.offset;', '.matrix * item.offset * item.joint;', 'the offset is on the wrong side of the joint', SKEL)
m('k1-save-prop', SK, 'state->saved.push_back({item.entity, world.matrix});', '', 'the prop\'s own matrix is not remembered', SKEL)
m('k1-save-child', SK, 'state->saved.push_back({child, childWorld.matrix});', '', 'a child\'s matrix is not remembered', SKEL)
m('k1-child-follows', SK, 'childWorld.matrix = registry.get<WorldTransformComponent>(parent).matrix * registry.get<TransformComponent>(child).getModelMatrix();', 'childWorld.matrix = childWorld.matrix;', 'a child does not follow its socketed parent', SKEL)
m('k1-restore-order', SK, 'for (auto it = state->saved.rbegin(); it != state->saved.rend(); ++it) {', 'for (auto it = state->saved.begin(); it != state->saved.end(); ++it) {', 'EQUIVALENT (argued): nothing is saved twice in one Apply', SKEL)
m('k1-restore-clear', SK, 'state->saved.clear();\n}\n\n} // namespace Supersonic', '}\n\n} // namespace Supersonic', 'a Restore after the next transform pass, with no Apply between, writes the last frame\'s matrices over the new ones', SKEL)
m('k1-apply-clear', SK, 'if (state != nullptr) state->saved.clear();', '', 'a repeated Apply keeps the first one\'s saves, and the Restore puts the oldest back', SKEL)
m('k1-target-id', SK, 'if (attach.skinned.id != EntityIds::kNone) {', 'if (false) {', 'the target id is ignored (the hierarchy parent is always used)', SKEL)
m('k1-joint-cache-generation', SK, 'cache.generation != generation || ', '', 'a reloaded rig keeps the joint index of the old one', SKEL)
m('k1-joint-cache-name', SK, ' || cache.joint != attach.joint) {', ') {', 'a changed joint name keeps the old index', SKEL)
m('k1-cycle-detect', SK, 'if (items[static_cast<size_t>(dependency)].state == 1) {', 'if (items[static_cast<size_t>(dependency)].state == 99) {', 'a cycle of sockets is placed', SKEL)
m('k1-chain-cap', SK, '} else if (path.size() >= kMaxChain) {', '} else if (path.size() > kMaxChain) {', 'a chain one link too long is followed', SKEL)
m('k1-inactive-prop', SK, 'if (anyInactive && !Activation::IsActive(registry, entity)) continue; // nothing is drawn from it', '', 'a switched-off prop is placed', SKEL)
m('k1-inactive-target', SK, 'if (anyInactive && !Activation::IsActive(registry, target)) { unresolved(entity, "the entity it follows is switched off"); continue; }', '', 'a prop follows a switched-off character', SKEL)
m('k1-offset-rotation', SK, 'offset.rotation = attach.offsetRotation;', '', 'the offset has no rotation', SKEL)
m('k1-offset-scale', SK, 'offset.scale = attach.offsetScale;', '', 'the offset has no scale', SKEL)
m('k1-no-pose', SK, 'skin->jointMatrices.size() != skeleton->joints.size()', 'false', 'a rig that has not been evaluated is read', SKEL)
m('k1-findjoint-empty', SK, 'if (name.empty()) return -1;', '', 'an empty joint name finds a joint with an empty name', SKEL)
m('k1-count-attached', SK, '++result.attached;', '', 'the pass does not count what it placed', SKEL)

# ---- The script ABI's animation block
m('x1-null-opaque', SE, 'outRegistry = static_cast<entt::registry*>(opaque);\n    if (!outRegistry) return entt::null;\n    return ScriptEngine::EntityOf(*outRegistry, entityId);\n}\n\nunsigned int scriptAnimExTweenStart', 'outRegistry = static_cast<entt::registry*>(opaque);\n    return ScriptEngine::EntityOf(*outRegistry, entityId);\n}\n\nunsigned int scriptAnimExTweenStart', 'a block with no registry dereferences null', ABI)
m('x1-start-pointers', SE, 'if (entity == entt::null || !from || !to) return 0;', 'if (entity == entt::null) return 0;', 'tweenStart reads null arrays', ABI)
m('x1-start-target-range', SE, 'if (target < 0 || static_cast<uint32_t>(target) >= kTweenTargetCount ||', 'if (target < 0 ||', 'EQUIVALENT: TweenSystem::Start refuses an unknown target itself, so the glue\'s test is a second guard', ABI)
m('x1-start-negative-guards', SE, 'if (target < 0 || static_cast<uint32_t>(target) >= kTweenTargetCount || loop < 0 ||', 'if (static_cast<uint32_t>(target) >= kTweenTargetCount ||', 'EQUIVALENT: a negative number cast to unsigned is past the table', ABI)
m('x1-start-easing-negative', SE, 'easing < 0 ? 0u : static_cast<uint32_t>(easing)', 'static_cast<uint32_t>(easing)', 'EQUIVALENT: a negative curve cast to unsigned is past the table and reads as linear', ABI)
m('x1-isactive-any', SE, 'if (id != 0) return TweenSystem::IsActive(*registry, entity, id) ? 1 : 0;', 'return TweenSystem::IsActive(*registry, entity, id) ? 1 : 0;', 'id 0 asks about no tween', ABI)
m('x1-isactive-any-unfinished', SE, 'if (!tween.finished) return 1;', 'if (!tween.finished || true) return 1;', 'id 0 says active for a finished tween', ABI)
m('x1-isfinished-any', SE, 'if (tween.finished) return 1;', 'if (tween.finished || true) return 1;', 'id 0 says finished for a running tween', ABI)
m('x1-isfinished-any-missing', SE, 'if (id != 0) return TweenSystem::IsFinished(*registry, entity, id) ? 1 : 0;', 'return TweenSystem::IsFinished(*registry, entity, id) ? 1 : 0;', 'id 0 asks about no tween', ABI)
m('x1-play-rewind', SE, 'if (SpriteEvents::IsFinished(*sprite)) {', 'if (false) {', 'play on a finished run stays on the last cell and stops again', ABI)
m('x1-play-playing', SE, '    }\n    sprite->playing = true;\n}\n\nvoid scriptAnimExSpriteStop', '    }\n}\n\nvoid scriptAnimExSpriteStop', 'play does not play', ABI)
m('x1-stop', SE, 'if (SpriteAnimationComponent* sprite = animExSprite(opaque, entityId)) sprite->playing = false;', 'if (SpriteAnimationComponent* sprite = animExSprite(opaque, entityId)) sprite->playing = true;', 'stop plays', ABI)
m('x1-restart-elapsed', SE, 'sprite->frame = 0;\n    sprite->elapsed = 0.0f;\n    sprite->playing = true;\n}', 'sprite->frame = 0;\n    sprite->playing = true;\n}', 'restart keeps the time carried into the cell', ABI)
m('x1-restart-frame', SE, 'sprite->frame = 0;\n    sprite->elapsed = 0.0f;\n    sprite->playing = true;\n}', 'sprite->elapsed = 0.0f;\n    sprite->playing = true;\n}', 'restart does not go back to the first cell', ABI)
m('x1-setframe-clamp', SE, 'sprite->frame = std::min<uint32_t>(frame, count - 1);', 'sprite->frame = frame;', 'setFrame goes past the last cell', ABI)
m('x1-setframe-elapsed', SE, 'sprite->frame = std::min<uint32_t>(frame, count - 1);\n    sprite->elapsed = 0.0f;', 'sprite->frame = std::min<uint32_t>(frame, count - 1);', 'setFrame keeps the carried time', ABI)
m('x1-setframe-no-cells', SE, 'if (count == 0) return;\n    sprite->frame', 'sprite->frame', 'setFrame on a run of no cells writes a frame', ABI)
m('x1-eventat-bounds', SE, 'if (!out || index < 0 || static_cast<size_t>(index) >= list.size()) return 0;', 'if (!out || index < 0 || static_cast<size_t>(index) > list.size()) return 0;', 'an index one past the list is read', ABI)
m('x1-eventat-negative', SE, 'if (!out || index < 0 || static_cast<size_t>(index) >= list.size()) return 0;', 'if (!out || static_cast<size_t>(index) >= list.size()) return 0;', 'EQUIVALENT: a negative index cast to size_t is past the list', ABI)
m('x1-eventat-clip', SE, 'out->clip = event.clip.empty() ? 0u : EventQueue::NameId(event.clip);', 'out->clip = 0u;', 'a skeletal event names no clip to the script', ABI)
m('x1-eventat-frame', SE, 'out->frame = event.frame;', 'out->frame = 0;', 'a sprite event has no cell for the script', ABI)
m('x1-eventat-time', SE, 'out->time = event.time;', 'out->time = 0.0f;', 'a skeletal event has no time for the script', ABI)
m('x1-eventat-kind', SE, 'out->entity = ScriptEngine::TokenOf(registry, event.entity);\n    out->kind = event.kind;', 'out->entity = ScriptEngine::TokenOf(registry, event.entity);\n    out->kind = 0;', 'every event is a sprite frame to the script', ABI)
m('x1-eventat-name', SE, 'out->name = event.nameId;', 'out->name = 0;', 'an event has no name for the script', ABI)
m('x1-skeletal-list', SE, 'return events ? animExEventAt(*registry, events->skeletal, index, out) : 0;', 'return events ? animExEventAt(*registry, events->sprite, index, out) : 0;', 'the skeletal reader reads the sprite list', ABI)
m('x1-sprite-count', SE, 'return events ? static_cast<int>(events->sprite.size()) : 0;', 'return events ? static_cast<int>(events->skeletal.size()) : 0;', 'the sprite count counts the skeletal list', ABI)
m('x1-animator-finished', SE, 'return (animator && animator->finished) ? 1 : 0;', 'return animator ? 1 : 0;', 'every animator is finished', ABI)
m('x1-sprite-finished', SE, 'return (sprite && SpriteEvents::IsFinished(*sprite)) ? 1 : 0;', 'return sprite ? 1 : 0;', 'every flipbook is finished', ABI)
m('x1-stop-entity', SE, 'if (entity == entt::null) return 0;\n    return TweenSystem::Stop(*registry, entity, id);', 'return TweenSystem::Stop(*registry, entity, id);', 'a stop on a destroyed entity is not refused', ABI)

# ---- The hash fold
m('h1-fold-nextid', SH, 'hash = mix(hash, &tweens->nextId, sizeof(tweens->nextId));', '', 'a stopped and restarted tween hashes as the first', HASH)
m('h1-fold-elapsed', SH, 'hash = mixFloat(hash, tween.elapsed);', '', 'the hash does not see how far a tween has run', HASH)
m('h1-fold-name', SH, 'hash = mix(hash, tween.name.data(), tween.name.size());', '', 'the hash does not see which state entry a tween drives', HASH)
m('h1-fold-finished', SH, 'static_cast<unsigned char>(tween.finished ? 1u : 0u)', '0u', 'the hash does not see a finished flag', HASH)
m('h1-fold-easing', SH, 'hash = mix(hash, &tween.easing, sizeof(tween.easing));', '', 'the hash does not see the curve', HASH)
m('h1-fold-to', SH, 'for (const float value : tween.to) hash = mixFloat(hash, value);', '', 'the hash does not see where a tween is going', HASH)
m('h1-fold-count', SH, 'const auto count = static_cast<uint32_t>(tweens->tweens.size());\n            hash = mix(hash, &count, sizeof(count));', 'const auto count = static_cast<uint32_t>(tweens->tweens.size());\n            hash = mix(hash, &count, 0);', 'the hash does not see how many tweens run', HASH)

# ---- The codec keys
m('q1-events-frame', CC, 'key.frame = asU32(entry["Frame"].AsNumber(0.0));', 'key.frame = 0;', 'every sprite event key reads as cell 0', CODEC)
m('q1-events-cap', CC, 'if (track.events.size() >= kMaxSpriteEventKeys) break;', 'if (track.events.size() > kMaxSpriteEventKeys) break;', 'a scene keeps one sprite event key too many', CODEC)
m('q1-events-name', CC, 'if (!entry.IsObject() || !entry["Name"].IsString() || entry["Name"].AsString().empty()) continue;', 'if (!entry.IsObject() || !entry["Name"].IsString()) continue;', 'a sprite event key with an empty name is kept', CODEC)
m('q1-events-empty', CC, 'if (track.events.empty()) {\n            registry.remove<SpriteEventsComponent>(entity);', 'if (false) {\n            registry.remove<SpriteEventsComponent>(entity);', 'a scene with no valid keys leaves an empty track', CODEC)
m('q1-events-write-empty', CC, 'if (!track->events.empty()) {\n            out << indent << "\\"SpriteEvents\\": [";', 'if (true) {\n            out << indent << "\\"SpriteEvents\\": [";', 'an empty track is written (every scene with one changes)', CODEC)
m('q1-attach-scale-default', CC, 'attach.offsetScale = readVec3(b["Scale"], glm::vec3(1.0f));', 'attach.offsetScale = readVec3(b["Scale"], glm::vec3(0.0f));', 'a socket with no Scale key is squashed to nothing', CODEC)
m('q1-attach-skinned', CC, 'attach.skinned.id = b["Skinned"].IsNumber() ? asId(b["Skinned"].AsNumber(0.0)) : EntityIds::kNone;', 'attach.skinned.id = EntityIds::kNone;', 'a socket forgets its target', CODEC)
m('q1-attach-not-object', CC, 'if (!b.IsObject()) {\n            registry.remove<BoneAttachComponent>(entity);', 'if (false) {\n            registry.remove<BoneAttachComponent>(entity);', 'a BoneAttach that is not an object makes an attachment', CODEC)
m('q1-attach-write-skinned', CC, 'if (attach->skinned.id != EntityIds::kNone) out << indent << "  \\"Skinned\\": " << attach->skinned.id << ",\\n";', 'if (false) out << indent << "  \\"Skinned\\": " << attach->skinned.id << ",\\n";', 'a socket\'s target is not saved', CODEC)

# ---- The tick and the app
m('d1-clear-held', SD, 'SpriteEvents::Clear(m_p.registry);', '', 'a held tick leaves last tick\'s sprite events', ['test_simdriver', 'test_sprite'])
m('d1-collect-after', SD, 'SpriteEvents::Collect(m_p.registry, gameTick);\n            SUPERSONIC_PROFILE(Sprites);\n            SpriteAnimationSystem::Update(m_p.registry, gameTick);', 'SUPERSONIC_PROFILE(Sprites);\n            SpriteAnimationSystem::Update(m_p.registry, gameTick);\n            SpriteEvents::Collect(m_p.registry, gameTick);', 'events are collected after the flipbooks have moved', ['test_simdriver', 'test_sprite'])
m('d1-tween-before', SD, 'SpriteAnimationSystem::Update(m_p.registry, gameTick);\n            TweenSystem::Update(m_p.registry, gameTick);', 'TweenSystem::Update(m_p.registry, gameTick);\n            SpriteAnimationSystem::Update(m_p.registry, gameTick);', 'tweens run before the flipbooks', ['test_simdriver', 'test_tween'])
m('d1-tween-missing', SD, 'TweenSystem::Update(m_p.registry, gameTick);', '', 'no tween ever runs', ['test_simdriver', 'test_tween', 'test_scripts'])
m('d1-tween-held', SD, '        } else {\n            SpriteEvents::Clear(m_p.registry);\n        }', '        }\n        TweenSystem::Update(m_p.registry, gameTick);\n        if (false) {\n            SpriteEvents::Clear(m_p.registry);\n        }', 'a tween runs in a held tick (and the events are never cleared)', ['test_simdriver', 'test_tween'])
m('d1-app-restore', SA, 'SocketSystem::Restore(m_registry);', '', 'the tick reads matrices the sockets wrote', ['test_skeletal', 'test_simdriver'])
m('d1-app-apply', SA, 'SocketSystem::Apply(m_registry, *m_animationLibrary);', '', 'no socket is ever placed', ['test_skeletal', 'test_simdriver'])

# ---- The sample AnimationDemoScript
m('p1-restart-on-finish', SP, 'a->spriteRestart(a->opaque, strip);', '', 'the strip is not restarted when it finishes', ['test_scripts', 'test_simdriver'], ['GameScripts'])
m('p1-finish-kind', SP, 'event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED) {', 'event.kind == SUPERSONIC_ANIM_EVENT_SKELETAL_FINISHED) {', 'the script listens for the wrong finish', ['test_scripts', 'test_simdriver'], ['GameScripts'])
m('p1-restart-spin', SP, 'if (spin != 0u && a->tweenIsFinished(a->opaque, prop, spin)) {', 'if (false) {', 'the spin tween is never restarted', ['test_scripts', 'test_simdriver'], ['GameScripts'])
m('p1-step-name', SP, 'event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FRAME && event.name == stepId) {', 'event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FRAME && event.name == landId) {', 'steps are counted as lands', ['test_scripts', 'test_simdriver'], ['GameScripts'])
m('p1-only-strip', SP, '|| event.entity != strip) continue;', ') continue;', 'the script counts the events of every entity', ['test_scripts', 'test_simdriver'], ['GameScripts'])
m('p1-position-loop', SP, 'a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_POSITION, easing, SUPERSONIC_TWEEN_PING_PONG, from, to, duration, nullptr);', 'a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_POSITION, easing, SUPERSONIC_TWEEN_LOOP, from, to, duration, nullptr);', 'the prop jumps back instead of returning', ['test_scripts', 'test_simdriver'], ['GameScripts'])
