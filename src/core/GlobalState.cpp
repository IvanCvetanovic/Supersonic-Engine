#include "core/GlobalState.hpp"

#include <cmath>

namespace Supersonic {

const char* GlobalState::Describe(SetResult result) {
    switch (result) {
        case SetResult::Ok:        return "accepted";
        case SetResult::BadName:   return "a name is 1 to 64 bytes with no control character";
        case SetResult::NotFinite: return "a number must be finite (not a NaN or an infinity)";
        case SetResult::TooLong:   return "a string is at most 1024 bytes";
        case SetResult::Full:      return "the store already holds 256 of that kind, and this name is a new one";
    }
    return "refused";
}

GlobalState& GlobalState::Of(entt::registry& registry) {
    if (auto* found = registry.ctx().find<GlobalState>()) return *found;
    return registry.ctx().emplace<GlobalState>();
}

const GlobalState* GlobalState::Find(const entt::registry& registry) { return registry.ctx().find<GlobalState>(); }
GlobalState* GlobalState::Find(entt::registry& registry) { return registry.ctx().find<GlobalState>(); }

bool GlobalState::ValidName(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameBytes) return false;
    for (const char c : name) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7f) return false;
    }
    return true;
}

bool GlobalState::HasFloat(std::string_view name) const { return m_floats.find(name) != m_floats.end(); }

float GlobalState::GetFloat(std::string_view name, float fallback) const {
    const auto found = m_floats.find(name);
    return found == m_floats.end() ? fallback : found->second;
}

GlobalState::SetResult GlobalState::SetFloat(std::string_view name, float value) {
    if (!ValidName(name)) return SetResult::BadName;
    if (!std::isfinite(value)) return SetResult::NotFinite;
    const auto found = m_floats.find(name);
    if (found != m_floats.end()) {
        found->second = value;
        return SetResult::Ok;
    }
    if (m_floats.size() >= kMaxEntries) return SetResult::Full;
    m_floats.emplace(std::string(name), value);
    return SetResult::Ok;
}

bool GlobalState::HasString(std::string_view name) const { return m_strings.find(name) != m_strings.end(); }

const std::string& GlobalState::GetString(std::string_view name) const {
    static const std::string kNone;
    const auto found = m_strings.find(name);
    return found == m_strings.end() ? kNone : found->second;
}

GlobalState::SetResult GlobalState::SetString(std::string_view name, std::string_view value) {
    if (!ValidName(name)) return SetResult::BadName;
    if (value.size() > kMaxStringBytes) return SetResult::TooLong;
    const auto found = m_strings.find(name);
    if (found != m_strings.end()) {
        found->second.assign(value.data(), value.size());
        return SetResult::Ok;
    }
    if (m_strings.size() >= kMaxEntries) return SetResult::Full;
    m_strings.emplace(std::string(name), std::string(value));
    return SetResult::Ok;
}

void GlobalState::Clear() {
    m_floats.clear();
    m_strings.clear();
}

void GlobalState::FoldInto(StateHash::Mixer& out) const {
    out.Named("numbers").U64(static_cast<uint64_t>(m_floats.size()));
    out.Named("strings").U64(static_cast<uint64_t>(m_strings.size()));

    // Each entry mixed on its own and ADDED, so the order is not state: the same argument the entity walk and the random service make. The two kinds
    // start from different seeds, so a number called "a" and a string called "a" are two different things in the hash as they are in the store.
    uint64_t numbers = 0;
    for (const auto& [name, value] : m_floats) {
        StateHash::Mixer one = out.Part(0xcbf29ce484222325ull, "number", name);
        one.Named("name").Text(name);
        one.Named("value").F32(value);
        numbers += one.Value();
    }
    out.Named("numberSum").U64(numbers);

    uint64_t strings = 0;
    for (const auto& [name, value] : m_strings) {
        StateHash::Mixer one = out.Part(0x84222325cbf29ce4ull, "string", name);
        // The length of the name goes in before the value, so "ab" + "c" and "a" + "bc" are two entries (Text mixes bytes with no framing).
        one.Named("name").Text(name);
        one.Named("nameBytes").U64(static_cast<uint64_t>(name.size()));
        one.Named("value").Text(value);
        one.Named("valueBytes").U64(static_cast<uint64_t>(value.size()));
        strings += one.Value();
    }
    out.Named("stringSum").U64(strings);
}

} // namespace Supersonic
