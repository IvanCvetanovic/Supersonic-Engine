#include "core/EntityIds.hpp"

#include "core/Components.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace Supersonic::EntityIds {

namespace detail {

// The allocator, in the registry context. Not in an anonymous namespace: the context keys
// a type by its name, and every anonymous namespace spells the same, so a second file's
// own `State` would have been the same entry.
struct AllocatorState {
    Id next{1};
    // Lookup only. Nothing iterates this to produce output (see the header).
    std::unordered_map<Id, entt::entity> byId;
    bool exhaustionLogged{false};
};

} // namespace detail

namespace {

using detail::AllocatorState;

// Fired by EnTT just before the component is removed, so the value is still readable. It
// covers registry.destroy() and registry.clear() alike: the mixin publishes the destruction
// signal for every element when a pool is cleared (read in the vendored EnTT). What pins it
// against an upgrade is test_entityids, through AssignExact: a destroyed or cleared id must
// be free to be given again, which a map entry the eraser missed would refuse. Find cannot
// show it, because Find re-validates the handle and answers null for a stale entry anyway.
void onIdDestroyed(entt::registry& registry, entt::entity entity) {
    auto* state = registry.ctx().find<AllocatorState>();
    if (state == nullptr) return;
    const IdComponent& component = registry.get<IdComponent>(entity);
    const auto found = state->byId.find(component.value);
    // Only if it is still this entity's: an id handed to a different entity is not
    // taken back by the first one dying.
    if (found != state->byId.end() && found->second == entity) state->byId.erase(found);
}

AllocatorState* stateOf(entt::registry& registry) { return registry.ctx().find<AllocatorState>(); }

const AllocatorState* stateOf(const entt::registry& registry) {
    return registry.ctx().find<const AllocatorState>();
}

void logExhausted(AllocatorState& state) {
    if (state.exhaustionLogged) return;
    state.exhaustionLogged = true;
    SUPERSONIC_LOG_ERROR("EntityIds")
        << "the entity ids are exhausted (the last one, " << kMax
        << ", has been handed out): new entities are left without an id." << std::endl;
}

} // namespace

void Attach(entt::registry& registry) {
    if (registry.ctx().contains<AllocatorState>()) return;

    AllocatorState& state = registry.ctx().emplace<AllocatorState>();
    registry.on_destroy<IdComponent>().connect<&onIdDestroyed>();

    // An entity somebody gave an IdComponent by hand before the registry was put in use.
    // Its id is honoured, so Find answers for it and the counter never reissues it. Zero,
    // out of range and repeated values are not ids, and are left as they are.
    for (auto entity : registry.view<IdComponent>()) {
        const Id value = registry.get<IdComponent>(entity).value;
        if (value == kNone || value > kMax) continue;
        if (!state.byId.emplace(value, entity).second) continue;
        state.next = std::max(state.next, value + 1);
    }
}

bool InUse(const entt::registry& registry) { return stateOf(registry) != nullptr; }

Id Assign(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return kNone;
    Attach(registry);
    AllocatorState& state = *stateOf(registry);

    if (const auto* existing = registry.try_get<IdComponent>(entity);
        existing != nullptr && existing->value != kNone) {
        return existing->value;
    }
    if (state.next > kMax) {
        logExhausted(state);
        return kNone;
    }

    const Id id = state.next++;
    registry.emplace_or_replace<IdComponent>(entity, IdComponent{id});
    state.byId[id] = entity;
    return id;
}

Id AssignIfInUse(entt::registry& registry, entt::entity entity) {
    if (!InUse(registry)) return kNone;
    return Assign(registry, entity);
}

bool AssignExact(entt::registry& registry, entt::entity entity, Id id) {
    if (id == kNone || id > kMax) return false;
    if (entity == entt::null || !registry.valid(entity)) return false;
    Attach(registry);
    AllocatorState& state = *stateOf(registry);

    if (const auto* existing = registry.try_get<IdComponent>(entity);
        existing != nullptr && existing->value != kNone) {
        // An entity does not change identity. The same id again is a no-op that succeeded.
        return existing->value == id;
    }
    if (const auto taken = state.byId.find(id); taken != state.byId.end()) return false;

    registry.emplace_or_replace<IdComponent>(entity, IdComponent{id});
    state.byId[id] = entity;
    state.next = std::max(state.next, id + 1);
    return true;
}

Id Reserve(entt::registry& registry) {
    AllocatorState* state = stateOf(registry);
    if (state == nullptr) return kNone;
    if (state->next > kMax) {
        logExhausted(*state);
        return kNone;
    }
    return state->next++;
}

Id Of(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return kNone;
    const auto* component = registry.try_get<IdComponent>(entity);
    return component != nullptr ? component->value : kNone;
}

entt::entity Find(const entt::registry& registry, Id id) {
    const AllocatorState* state = stateOf(registry);
    if (state == nullptr) return entt::null;
    const auto found = state->byId.find(id);
    if (found == state->byId.end()) return entt::null;

    // Belt and braces: the eraser keeps the map right, and a handle that has gone stale
    // or been given another id since is still never returned for this one.
    const entt::entity entity = found->second;
    if (!registry.valid(entity)) return entt::null;
    const auto* component = registry.try_get<IdComponent>(entity);
    return (component != nullptr && component->value == id) ? entity : entt::null;
}

Id NextToAllocate(const entt::registry& registry) {
    const AllocatorState* state = stateOf(registry);
    return state != nullptr ? state->next : Id{1};
}

std::size_t AssignAll(entt::registry& registry) {
    if (!InUse(registry)) return 0;

    // Collected first, so no pool is touched while the entity storage is walked. EnTT's view
    // yields the packed array back to front; reversed it is the order the scene writer uses.
    std::vector<entt::entity> idless;
    for (auto entity : registry.view<entt::entity>()) {
        const auto* component = registry.try_get<IdComponent>(entity);
        if (component == nullptr || component->value == kNone) idless.push_back(entity);
    }
    std::reverse(idless.begin(), idless.end());

    std::size_t assigned = 0;
    for (const entt::entity entity : idless) {
        if (Assign(registry, entity) != kNone) ++assigned;
    }
    return assigned;
}

void ResetForLoad(entt::registry& registry) {
    AllocatorState* state = stateOf(registry);
    if (state == nullptr) return;
    state->byId.clear();
    state->next = 1;
    state->exhaustionLogged = false;
}

void RaiseNext(entt::registry& registry, Id minimumNext) {
    AllocatorState* state = stateOf(registry);
    if (state == nullptr) return;
    state->next = std::max(state->next, std::min(minimumNext, kMax + 1));
}

} // namespace Supersonic::EntityIds
