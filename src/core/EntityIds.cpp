#include "core/EntityIds.hpp"

#include "core/Components.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <string>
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
    // An IdComponent that was not an id (past kMax, or another entity's) has been replaced and
    // said so. One line per scene, like the exhaustion, so a loop over a bad batch is not a flood.
    bool repairLogged{false};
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

void logRepaired(AllocatorState& state, entt::entity entity, Id value, Id replacement) {
    if (state.repairLogged) return;
    state.repairLogged = true;
    const char* why = value > kMax ? "past the last id" : "an id another entity holds";
    SUPERSONIC_LOG_WARN("EntityIds")
        << "entity " << static_cast<unsigned>(entt::to_entity(entity)) << " carries an IdComponent of " << value
        << ", which is " << why << " and so no id; "
        << (replacement != kNone ? "it was given " + std::to_string(replacement) + " instead"
                                 : std::string("none was left to give, so it was removed"))
        << ". Further repairs are not logged until the next scene load." << std::endl;
}

// What an entity's own IdComponent amounts to, once the allocator has looked at it. A game can
// put one there by hand, so it is not trusted to be an id.
enum class Claim {
    None,       // no IdComponent, or one holding 0 ("no id")
    Held,       // an id, already in the lookup under this entity
    Adopted,    // an id, not in the lookup yet: it is now, and the counter is past it
    Unusable,   // past kMax, or in the lookup under another entity: not an id
};

Claim claim(entt::registry& registry, AllocatorState& state, entt::entity entity, Id& value) {
    const auto* component = registry.try_get<IdComponent>(entity);
    if (component == nullptr || component->value == kNone) return Claim::None;
    value = component->value;
    if (value > kMax) return Claim::Unusable;
    const auto found = state.byId.find(value);
    if (found == state.byId.end()) {
        state.byId.emplace(value, entity);
        state.next = std::max(state.next, value + 1);
        return Claim::Adopted;
    }
    return found->second == entity ? Claim::Held : Claim::Unusable;
}

// Every live entity in the order SceneSerializer writes them: EnTT's view walks the packed
// array back to front, so reversed it is creation order until the first destroy (a destroy
// moves the last live entity into the freed slot) and the registry's history after it.
std::vector<entt::entity> inStorageOrder(entt::registry& registry) {
    std::vector<entt::entity> entities;
    for (auto entity : registry.view<entt::entity>()) entities.push_back(entity);
    std::reverse(entities.begin(), entities.end());
    return entities;
}

} // namespace

void Attach(entt::registry& registry) {
    if (registry.ctx().contains<AllocatorState>()) return;

    AllocatorState& state = registry.ctx().emplace<AllocatorState>();
    registry.on_destroy<IdComponent>().connect<&onIdDestroyed>();

    // An entity somebody gave an IdComponent by hand before the registry was put in use. Its
    // id is honoured, so Find answers for it and the counter never hands the number out again;
    // of two entities holding the same value the earlier in storage order (the order the scene
    // is written in) is the holder. Zero, past kMax and the repeat are not ids and are left
    // exactly as they are: Assign and AssignAll are what replace them.
    if (registry.view<IdComponent>().size() == 0) return;
    for (const entt::entity entity : inStorageOrder(registry)) {
        Id value = kNone;
        claim(registry, state, entity, value);
    }
}

bool InUse(const entt::registry& registry) { return stateOf(registry) != nullptr; }

Id Assign(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return kNone;
    Attach(registry);
    AllocatorState& state = *stateOf(registry);

    // An IdComponent that is already there: a usable one is the entity's id (indexed, and the
    // counter moved past it, which is what stops the counter handing the same number to a
    // second entity); anything else - past kMax, or a number another entity holds - is no id
    // and is replaced below.
    Id existing = kNone;
    const Claim had = claim(registry, state, entity, existing);
    if (had == Claim::Held || had == Claim::Adopted) return existing;

    if (state.next > kMax) {
        logExhausted(state);
        // Left in place, Of would answer with a number Find denies.
        if (had == Claim::Unusable) {
            logRepaired(state, entity, existing, kNone);
            registry.remove<IdComponent>(entity);
        }
        return kNone;
    }

    const Id id = state.next++;
    if (had == Claim::Unusable) logRepaired(state, entity, existing, id);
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

    // An entity does not change identity: one that already has a usable id keeps it, and the
    // same id again is a no-op that succeeded. One whose IdComponent is not an id (see Assign)
    // is treated as having none.
    Id existing = kNone;
    const Claim had = claim(registry, state, entity, existing);
    if (had == Claim::Held || had == Claim::Adopted) return existing == id;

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

bool Before(const entt::registry& registry, entt::entity a, entt::entity b) {
    const Id first = Of(registry, a);
    const Id second = Of(registry, b);
    if (first != kNone && second != kNone) return first < second;
    if (first != kNone || second != kNone) return first != kNone;   // an id comes before none
    return entt::to_entity(a) < entt::to_entity(b);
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
    AllocatorState& state = *stateOf(registry);

    // Two passes, the loader's rule. First every id that is already on an entity is placed
    // (indexed, the counter past it), so a minted id can never be one that an entity later in
    // the walk already holds; the entities that are left - no id, or a value that is no id -
    // are collected first, so no pool is touched while the entity storage is walked.
    std::vector<entt::entity> needIds;
    for (const entt::entity entity : inStorageOrder(registry)) {
        Id existing = kNone;
        const Claim had = claim(registry, state, entity, existing);
        if (had == Claim::None || had == Claim::Unusable) needIds.push_back(entity);
    }

    // Then those get theirs, in the same order.
    std::size_t assigned = 0;
    for (const entt::entity entity : needIds) {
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
    state->repairLogged = false;
}

void RaiseNext(entt::registry& registry, Id minimumNext) {
    AllocatorState* state = stateOf(registry);
    if (state == nullptr) return;
    state->next = std::max(state->next, std::min(minimumNext, kMax + 1));
}

} // namespace Supersonic::EntityIds
