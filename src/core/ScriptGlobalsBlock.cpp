#include "core/ScriptGlobalsBlock.hpp"

#include <cstring>
#include <string>

#include "core/GlobalState.hpp"
#include "core/Log.hpp"
#include "core/SceneManager.hpp"

namespace Supersonic {

namespace ScriptGlobalsBlock {

namespace {

static_assert(SUPERSONIC_LOAD_REPLACE == static_cast<int>(LoadMode::Replace) && SUPERSONIC_LOAD_SWITCH == static_cast<int>(LoadMode::Switch),
              "the ABI's load modes are the engine's: the conversion is a check and a cast, and the two can not drift");

// Which refusals have been said, in the registry's context: a script that sets a number every tick and is refused every tick says it once and not sixty times a second. Not state (it is a log's memory):
// nothing hashes it, nothing saves it, and a Stop does not put it back. One flag per reason, because "a bad name" and "the store is full" are two things a person has to fix.
struct SaidOnce {
    bool badName{false};
    bool notFinite{false};
    bool tooLong{false};
    bool full{false};
    bool unknownMode{false};
};

SaidOnce& saidOf(entt::registry& registry) {
    return registry.ctx().contains<SaidOnce>() ? registry.ctx().get<SaidOnce>() : registry.ctx().emplace<SaidOnce>();
}

// A null opaque (a plugin that calls with the pointer it was never given) answers the fallback and writes nothing, as the effects block does.
entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

// Says a refusal once per reason per registry. A null name or value is the caller's plain mistake and is refused before this is reached, without a line: there is no name to print and the call's answer, 0, is the line.
void sayRefusedOnce(entt::registry& registry, GlobalState::SetResult result, const char* call, const char* name) {
    SaidOnce& said = saidOf(registry);
    bool* flag = nullptr;
    switch (result) {
        case GlobalState::SetResult::BadName: flag = &said.badName; break;
        case GlobalState::SetResult::NotFinite: flag = &said.notFinite; break;
        case GlobalState::SetResult::TooLong: flag = &said.tooLong; break;
        case GlobalState::SetResult::Full: flag = &said.full; break;
        case GlobalState::SetResult::Ok: return;
    }
    if (*flag) return;
    *flag = true;
    // The name is cut for the line: it may be as long as a script cared to make it, and the line is for a person.
    const std::string shown = std::string(name).substr(0, 40);
    Log::Submit(Log::Level::Warning, "ScriptGlobals",
                std::string(call) + " '" + shown + "' refused: " + GlobalState::Describe(result) + " (said once for this reason; the call answers 0)");
}

int hasGlobal(void* opaque, const char* name) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || name == nullptr) return 0;
    const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(*registry));
    return store != nullptr && store->HasFloat(name) ? 1 : 0;
}

float getGlobal(void* opaque, const char* name, float fallback) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || name == nullptr) return fallback;
    const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(*registry));
    return store != nullptr ? store->GetFloat(name, fallback) : fallback;
}

int setGlobal(void* opaque, const char* name, float value) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || name == nullptr) return 0;
    const GlobalState::SetResult result = GlobalState::Of(*registry).SetFloat(name, value);
    if (result == GlobalState::SetResult::Ok) return 1;
    sayRefusedOnce(*registry, result, "setGlobal", name);
    return 0;
}

// snprintf's contract: at most outSize - 1 bytes and a zero, nothing written for a null buffer or an outSize of 0, and the FULL length returned so a caller that wants all of it can ask again with room. A name that
// holds no string writes an empty string (a caller that does not check the answer reads "" and not what its buffer held) and answers -1.
int getGlobalString(void* opaque, const char* name, char* out, int outSize) {
    const auto writeEmpty = [&]() {
        if (out != nullptr && outSize > 0) out[0] = '\0';
    };
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || name == nullptr) {
        writeEmpty();
        return -1;
    }
    const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(*registry));
    if (store == nullptr || !store->HasString(name)) {
        writeEmpty();
        return -1;
    }
    const std::string& value = store->GetString(name);
    if (out != nullptr && outSize > 0) {
        const size_t room = static_cast<size_t>(outSize) - 1u;
        const size_t count = value.size() < room ? value.size() : room;
        std::memcpy(out, value.data(), count);
        out[count] = '\0';
    }
    return static_cast<int>(value.size());
}

int setGlobalString(void* opaque, const char* name, const char* value) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || name == nullptr || value == nullptr) return 0;
    const GlobalState::SetResult result = GlobalState::Of(*registry).SetString(name, value);
    if (result == GlobalState::SetResult::Ok) return 1;
    sayRefusedOnce(*registry, result, "setGlobalString", name);
    return 0;
}

void loadSceneMode(void* opaque, const char* scenePath, int mode) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || scenePath == nullptr || *scenePath == '\0') return;
    // A mode that is neither number asks for nothing: a typo must not pick a kind of load, and Switch is the one that keeps entities, so a guess either way is a wrong guess about what is lost.
    if (mode != SUPERSONIC_LOAD_REPLACE && mode != SUPERSONIC_LOAD_SWITCH) {
        SaidOnce& said = saidOf(*registry);
        if (!said.unknownMode) {
            said.unknownMode = true;
            Log::Submit(Log::Level::Warning, "ScriptGlobals",
                        "loadSceneMode(" + std::to_string(mode) + ") is not a load mode (0 replaces the world, 1 switches and keeps what is tagged PersistOnLoad); nothing was queued (said once)");
        }
        return;
    }
    // The manager is published by whoever drives a frame loop (SupersonicApp, SimulationHost); absent, a request is a no-op, as loadScene's is.
    auto* slot = registry->ctx().find<SceneManager*>();
    if (slot == nullptr || *slot == nullptr) return;
    // Deferred by the manager: the load is applied at the end of the frame, after every tick of it, as loadScene's is.
    (*slot)->RequestLoad(scenePath, mode == SUPERSONIC_LOAD_SWITCH ? LoadMode::Switch : LoadMode::Replace);
}

int lastLoadFailed(void* opaque) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    auto* slot = registry->ctx().find<SceneManager*>();
    if (slot == nullptr || *slot == nullptr) return 0;
    return (*slot)->LastLoadFailed() ? 1 : 0;
}

} // namespace

SupersonicScriptGlobals Make(entt::registry& registry) {
    return SupersonicScriptGlobals{&registry, &hasGlobal, &getGlobal, &setGlobal, &getGlobalString, &setGlobalString, &loadSceneMode, &lastLoadFailed};
}

} // namespace ScriptGlobalsBlock

} // namespace Supersonic
