#include "core/AiBrain.hpp"

#include "core/Json.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>

namespace Supersonic {

// ---- the leaves --------------------------------------------------------------------------------------------------------------------------

bool AiLeafRegistry::RegisterAction(std::string name, AiActionFn function) {
    if (name.empty() || function == nullptr) return false;
    if (!m_actions.emplace(std::move(name), function).second) return false;
    ++m_version;
    return true;
}

bool AiLeafRegistry::RegisterCondition(std::string name, AiConditionFn function) {
    if (name.empty() || function == nullptr) return false;
    if (!m_conditions.emplace(std::move(name), function).second) return false;
    ++m_version;
    return true;
}

bool AiLeafRegistry::Remove(std::string_view name) {
    size_t gone = 0;
    if (const auto found = m_actions.find(name); found != m_actions.end()) {
        m_actions.erase(found);
        ++gone;
    }
    if (const auto found = m_conditions.find(name); found != m_conditions.end()) {
        m_conditions.erase(found);
        ++gone;
    }
    if (gone == 0) return false;
    ++m_version;
    return true;
}

void AiLeafRegistry::Clear() {
    m_actions.clear();
    m_conditions.clear();
    ++m_version;
}

AiActionFn AiLeafRegistry::FindAction(std::string_view name) const {
    const auto found = m_actions.find(name);
    return found == m_actions.end() ? nullptr : found->second;
}

AiConditionFn AiLeafRegistry::FindCondition(std::string_view name) const {
    const auto found = m_conditions.find(name);
    return found == m_conditions.end() ? nullptr : found->second;
}

// ---- the fingerprint ----------------------------------------------------------------------------------------------------------------------

namespace {

struct Fnv {
    uint64_t hash{14695981039346656037ull};
    void byte(uint8_t b) { hash = (hash ^ b) * 1099511628211ull; }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(v >> (8 * i)));
    }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) byte(static_cast<uint8_t>(v >> (8 * i)));
    }
    // With its length first, so that two strings side by side cannot read as two others.
    void text(const std::string& s) {
        u32(static_cast<uint32_t>(s.size()));
        for (const char c : s) byte(static_cast<uint8_t>(c));
    }
};

} // namespace

uint64_t AiBrain::Fingerprint() const {
    Fnv f;
    f.u32(period);
    f.u32(static_cast<uint32_t>(keys.size()));
    for (const AiKeyDecl& key : keys) {
        f.text(key.name);
        f.byte(static_cast<uint8_t>(key.type));
        for (const uint32_t word : key.initial) f.u32(word);
    }
    f.u32(static_cast<uint32_t>(nodes.size()));
    for (const AiNode& node : nodes) {
        f.byte(static_cast<uint8_t>(node.type));
        f.byte(node.reactive ? 1 : 0);
        f.u32(node.first);
        f.u32(node.count);
        f.u32(node.param);
        f.u32(static_cast<uint32_t>(node.leaf));
    }
    f.u32(initial);
    f.u32(static_cast<uint32_t>(states.size()));
    for (const AiState& state : states) {
        f.text(state.name);
        f.u32(static_cast<uint32_t>(state.enter));
        f.u32(static_cast<uint32_t>(state.update));
        f.u32(static_cast<uint32_t>(state.exit));
        f.u32(static_cast<uint32_t>(state.transitions.size()));
        for (const AiTransition& t : state.transitions) {
            f.u32(t.to);
            f.u32(t.afterTicks);
            f.u32(static_cast<uint32_t>(t.when.size()));
            for (const AiCondition& c : t.when) {
                f.u32(static_cast<uint32_t>(c.leaf));
                f.byte(c.negate ? 1 : 0);
            }
        }
    }
    f.u32(static_cast<uint32_t>(leaves.size()));
    for (const AiLeafRef& leaf : leaves) {
        f.text(leaf.name);
        f.byte(leaf.condition ? 1 : 0);
        f.u32(static_cast<uint32_t>(leaf.args.size()));
        for (const double arg : leaf.args) f.u64(std::bit_cast<uint64_t>(arg));
        f.u32(static_cast<uint32_t>(leaf.keys.size()));
        for (const uint16_t key : leaf.keys) f.u32(key);
    }
    return f.hash == 0 ? 1 : f.hash;
}

// ---- the reader ---------------------------------------------------------------------------------------------------------------------------

namespace {

// Reads one brain document; `error` is set, once, by the first thing that is wrong.
struct Reading {
    std::string_view name;
    const std::string& text;
    std::string& error;
    AiBrain brain{};

    bool fail(const Json::Value& at, const std::string& why) {
        if (error.empty()) error = std::string(name) + ":" + std::to_string(lineOf(at)) + ": " + why;
        return false;
    }
    int lineOf(const Json::Value& value) const { return Json::LineOfOffset(text, value.Offset()); }

    // Every property of `object` is one of `allowed`.
    bool only(const Json::Value& object, std::initializer_list<std::string_view> allowed, const std::string& where) {
        for (const std::string& key : object.OrderedKeys()) {
            if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) {
                return fail(object[key], where + " has no property \"" + key + "\"");
            }
        }
        return true;
    }

    // A whole number from `low` to `high`.
    bool whole(const Json::Value& value, uint32_t low, uint32_t high, const std::string& what, uint32_t& out) {
        const double v = value.AsNumber(-1.0);
        if (!value.IsNumber() || !(v >= static_cast<double>(low) && v <= static_cast<double>(high)) || v != std::floor(v)) {
            return fail(value, "\"" + what + "\" is a whole number from " + std::to_string(low) + " to " + std::to_string(high));
        }
        out = static_cast<uint32_t>(v);
        return true;
    }

    // A name of 1 to kMaxBrainName bytes.
    bool word(const Json::Value& object, const std::string& property, std::string& out) {
        if (!object.Has(property)) return fail(object, "\"" + property + "\" is missing");
        const Json::Value& value = object[property];
        out = value.AsString();
        if (!value.IsString() || out.empty() || out.size() > kMaxBrainName) {
            return fail(value, "\"" + property + "\" is a name of 1 to " + std::to_string(kMaxBrainName) + " bytes");
        }
        return true;
    }

    bool keys(const Json::Value& root) {
        if (!root.Has("Blackboard")) return true;
        const Json::Value& list = root["Blackboard"];
        if (!list.IsArray()) return fail(list, "\"Blackboard\" is a list of keys");
        if (list.AsArray().size() > kMaxBrainKeys) return fail(list, "\"Blackboard\" has more than " + std::to_string(kMaxBrainKeys) + " keys");
        for (const Json::Value& entry : list.AsArray()) {
            if (!entry.IsObject()) return fail(entry, "a blackboard key is an object");
            if (!only(entry, {"Key", "Type", "Default"}, "a blackboard key")) return false;
            AiKeyDecl key;
            if (!word(entry, "Key", key.name)) return false;
            for (const AiKeyDecl& other : brain.keys) {
                if (other.name == key.name) return fail(entry["Key"], "the key \"" + key.name + "\" is declared twice");
            }
            const std::string type = entry["Type"].AsString();
            if (type == "Int") key.type = AiType::Int;
            else if (type == "Float") key.type = AiType::Float;
            else if (type == "Id") key.type = AiType::Id;
            else if (type == "Vec3") key.type = AiType::Vec3;
            else return fail(entry.Has("Type") ? entry["Type"] : entry, "\"Type\" is \"Int\", \"Float\", \"Id\" or \"Vec3\"");
            if (entry.Has("Default") && !initialValue(entry["Default"], key)) return false;
            brain.keys.push_back(std::move(key));
        }
        return true;
    }

    static bool finiteFloat(const Json::Value& value, float& out) {
        out = value.AsFloat();
        return value.IsNumber() && std::isfinite(out);
    }

    bool initialValue(const Json::Value& value, AiKeyDecl& key) {
        switch (key.type) {
            case AiType::Int: {
                const double v = value.AsNumber();
                if (!value.IsNumber() || !(v >= -2147483648.0 && v <= 2147483647.0) || v != std::floor(v)) {
                    return fail(value, "the \"Default\" of an Int is a whole number of 32 bits");
                }
                key.initial[0] = static_cast<uint32_t>(static_cast<int32_t>(v));
                return true;
            }
            case AiType::Float: {
                float v = 0.0f;
                if (!finiteFloat(value, v)) return fail(value, "the \"Default\" of a Float is a number");
                key.initial[0] = std::bit_cast<uint32_t>(v);
                return true;
            }
            case AiType::Id:
                // An id names an entity of one load of one scene; a file has none to name.
                if (!value.IsNumber() || value.AsNumber() != 0.0) return fail(value, "the \"Default\" of an Id is 0, or left out");
                return true;
            case AiType::Vec3: {
                const Json::Array& parts = value.AsArray();
                for (size_t i = 0; i < 3; ++i) {
                    float v = 0.0f;
                    if (parts.size() != 3 || !finiteFloat(parts[i], v)) return fail(value, "the \"Default\" of a Vec3 is three numbers");
                    key.initial[i] = std::bit_cast<uint32_t>(v);
                }
                return true;
            }
        }
        return fail(value, "a \"Default\" of an unknown type");
    }

    // "Leaf", "Args" and "Keys" of an object.
    bool leafProperties(const Json::Value& object, AiLeafRef& ref) {
        if (!word(object, "Leaf", ref.name)) return false;
        if (object.Has("Args")) {
            const Json::Value& args = object["Args"];
            if (!args.IsArray() || args.AsArray().size() > kMaxLeafArgs) return fail(args, "\"Args\" is at most " + std::to_string(kMaxLeafArgs) + " numbers");
            for (const Json::Value& arg : args.AsArray()) {
                if (!arg.IsNumber() || !std::isfinite(arg.AsNumber())) return fail(arg, "\"Args\" are numbers");
                ref.args.push_back(arg.AsNumber());
            }
        }
        if (object.Has("Keys")) {
            const Json::Value& list = object["Keys"];
            if (!list.IsArray() || list.AsArray().size() > kMaxLeafArgs) return fail(list, "\"Keys\" is at most " + std::to_string(kMaxLeafArgs) + " key names");
            for (const Json::Value& entry : list.AsArray()) {
                const std::string key = entry.AsString();
                const auto found = std::find_if(brain.keys.begin(), brain.keys.end(), [&key](const AiKeyDecl& k) { return k.name == key; });
                if (!entry.IsString() || found == brain.keys.end()) return fail(entry, "no blackboard key \"" + key + "\" is declared");
                ref.keys.push_back(static_cast<uint16_t>(found - brain.keys.begin()));
            }
        }
        return true;
    }

    // A state's hook or a transition's condition: a leaf's name, or { "Leaf", "Args", "Keys" } (and "Not" for a condition).
    bool leafUse(const Json::Value& value, const std::string& property, bool condition, int32_t& out, bool* negate) {
        AiLeafRef ref;
        ref.condition = condition;
        ref.line = lineOf(value);
        if (value.IsString()) {
            ref.name = value.AsString();
            if (ref.name.empty() || ref.name.size() > kMaxBrainName) return fail(value, "\"" + property + "\" names a leaf of 1 to " + std::to_string(kMaxBrainName) + " bytes");
        } else if (value.IsObject()) {
            if (negate != nullptr ? !only(value, {"Leaf", "Args", "Keys", "Not"}, "a condition") : !only(value, {"Leaf", "Args", "Keys"}, "a hook")) return false;
            if (!leafProperties(value, ref)) return false;
            if (negate != nullptr && value.Has("Not")) {
                if (!value["Not"].IsBool()) return fail(value["Not"], "\"Not\" is true or false");
                *negate = value["Not"].AsBool();
            }
        } else {
            return fail(value, "\"" + property + "\" is a leaf's name or { \"Leaf\", \"Args\", \"Keys\" }");
        }
        out = static_cast<int32_t>(brain.leaves.size());
        brain.leaves.push_back(std::move(ref));
        return true;
    }

    static std::optional<AiNodeType> nodeType(const std::string& type) {
        static constexpr std::pair<std::string_view, AiNodeType> kTypes[] = {
            {"Sequence", AiNodeType::Sequence}, {"Selector", AiNodeType::Selector},   {"Parallel", AiNodeType::Parallel},
            {"Inverter", AiNodeType::Inverter}, {"Repeater", AiNodeType::Repeater},   {"Cooldown", AiNodeType::Cooldown},
            {"Wait", AiNodeType::Wait},         {"Condition", AiNodeType::Condition}, {"Action", AiNodeType::Action},
        };
        for (const auto& [word, value] : kTypes) {
            if (word == type) return value;
        }
        return std::nullopt;
    }

    // A node's own properties, leaving its children to the walk.
    bool nodeProperties(const Json::Value& value, const std::string& type, AiNode& node) {
        const std::string where = "a " + type;
        switch (node.type) {
            case AiNodeType::Sequence:
            case AiNodeType::Selector:
                if (!only(value, {"Type", "Children", "Reactive"}, where)) return false;
                if (value.Has("Reactive")) {
                    if (!value["Reactive"].IsBool()) return fail(value["Reactive"], "\"Reactive\" is true or false");
                    node.reactive = value["Reactive"].AsBool();
                }
                return true;
            case AiNodeType::Parallel:
                return only(value, {"Type", "Children", "Need"}, where);
            case AiNodeType::Inverter:
                return only(value, {"Type", "Children"}, where);
            case AiNodeType::Repeater:
                if (!only(value, {"Type", "Children", "Times"}, where)) return false;
                return !value.Has("Times") || whole(value["Times"], 0, kMaxRepeaterTimes, "Times", node.param);
            case AiNodeType::Cooldown:
            case AiNodeType::Wait:
                if (node.type == AiNodeType::Cooldown ? !only(value, {"Type", "Children", "Ticks"}, where) : !only(value, {"Type", "Ticks"}, where)) return false;
                if (!value.Has("Ticks")) return fail(value, where + " needs \"Ticks\"");
                return whole(value["Ticks"], 0, kMaxBrainTicks, "Ticks", node.param);
            case AiNodeType::Condition:
            case AiNodeType::Action: {
                if (!only(value, {"Type", "Leaf", "Args", "Keys"}, where)) return false;
                AiLeafRef ref;
                ref.condition = node.type == AiNodeType::Condition;
                ref.line = lineOf(value);
                if (!leafProperties(value, ref)) return false;
                node.leaf = static_cast<int32_t>(brain.leaves.size());
                brain.leaves.push_back(std::move(ref));
                return true;
            }
        }
        return fail(value, where + " is not a node");
    }

    // Breadth first, so that a node's children sit one after another, after it.
    bool tree(const Json::Value& root) {
        struct Waiting {
            const Json::Value* value;
            size_t node;
            size_t depth;
        };
        std::deque<Waiting> queue{{&root, 0, 1}};
        brain.nodes.emplace_back();
        while (!queue.empty()) {
            const Waiting next = queue.front();
            queue.pop_front();
            const Json::Value& value = *next.value;
            if (!value.IsObject()) return fail(value, "a node is an object");
            std::string type;
            if (!word(value, "Type", type)) return false;
            const std::optional<AiNodeType> found = nodeType(type);
            if (!found) return fail(value["Type"], "there is no node \"" + type + "\"");
            AiNode node;
            node.type = *found;
            if (!nodeProperties(value, type, node)) return false;

            const bool childless = node.type == AiNodeType::Condition || node.type == AiNodeType::Action || node.type == AiNodeType::Wait;
            if (!childless) {
                const std::string where = "a " + type;
                const Json::Value& list = value["Children"];
                if (!list.IsArray() || list.AsArray().empty()) return fail(value.Has("Children") ? list : value, where + " needs \"Children\"");
                const size_t count = list.AsArray().size();
                const bool decorator = node.type == AiNodeType::Inverter || node.type == AiNodeType::Repeater || node.type == AiNodeType::Cooldown;
                if (decorator && count != 1) return fail(list, where + " has one child");
                if (count > kMaxBrainChildren) return fail(list, where + " has more than " + std::to_string(kMaxBrainChildren) + " children");
                if (next.depth >= kMaxBrainDepth) return fail(list, "the tree is more than " + std::to_string(kMaxBrainDepth) + " levels deep");
                if (brain.nodes.size() + count > kMaxBrainNodes) return fail(list, "the tree has more than " + std::to_string(kMaxBrainNodes) + " nodes");
                if (node.type == AiNodeType::Parallel) {
                    node.param = static_cast<uint32_t>(count);
                    if (value.Has("Need") && !whole(value["Need"], 1, static_cast<uint32_t>(count), "Need", node.param)) return false;
                }
                node.first = static_cast<uint16_t>(brain.nodes.size());
                node.count = static_cast<uint16_t>(count);
                for (size_t i = 0; i < count; ++i) queue.push_back({&list.AsArray()[i], brain.nodes.size() + i, next.depth + 1});
                brain.nodes.resize(brain.nodes.size() + count);
            }
            brain.nodes[next.node] = node;
        }
        return true;
    }

    std::optional<uint16_t> stateNamed(const std::string& wanted) const {
        for (size_t i = 0; i < brain.states.size(); ++i) {
            if (brain.states[i].name == wanted) return static_cast<uint16_t>(i);
        }
        return std::nullopt;
    }

    bool hook(const Json::Value& state, const std::string& property, int32_t& out) {
        return !state.Has(property) || leafUse(state[property], property, false, out, nullptr);
    }

    bool transitions(const Json::Value& list, AiState& state) {
        if (!list.IsArray()) return fail(list, "\"Transitions\" is a list");
        if (list.AsArray().size() > kMaxStateTransitions) return fail(list, "a state has more than " + std::to_string(kMaxStateTransitions) + " transitions");
        for (const Json::Value& entry : list.AsArray()) {
            if (!entry.IsObject()) return fail(entry, "a transition is an object");
            if (!only(entry, {"To", "When", "AfterTicks"}, "a transition")) return false;
            AiTransition t;
            std::string to;
            if (!word(entry, "To", to)) return false;
            const std::optional<uint16_t> found = stateNamed(to);
            if (!found) return fail(entry["To"], "there is no state \"" + to + "\"");
            t.to = *found;
            if (entry.Has("AfterTicks") && !whole(entry["AfterTicks"], 0, kMaxBrainTicks, "AfterTicks", t.afterTicks)) return false;
            if (entry.Has("When")) {
                const Json::Value& when = entry["When"];
                if (!when.IsArray() || when.AsArray().size() > kMaxTransitionConditions) {
                    return fail(when, "\"When\" is a list of at most " + std::to_string(kMaxTransitionConditions) + " conditions");
                }
                for (const Json::Value& item : when.AsArray()) {
                    AiCondition condition;
                    if (!leafUse(item, "When", true, condition.leaf, &condition.negate)) return false;
                    t.when.push_back(condition);
                }
            }
            state.transitions.push_back(std::move(t));
        }
        return true;
    }

    bool states(const Json::Value& list, const Json::Value& root) {
        if (!list.IsArray() || list.AsArray().empty()) return fail(list, "\"States\" is a list of at least one state");
        if (list.AsArray().size() > kMaxBrainStates) return fail(list, "\"States\" has more than " + std::to_string(kMaxBrainStates) + " states");
        // Names first, so that a transition may name a state written after it.
        for (const Json::Value& entry : list.AsArray()) {
            if (!entry.IsObject()) return fail(entry, "a state is an object");
            if (!only(entry, {"Name", "Enter", "Update", "Exit", "Transitions"}, "a state")) return false;
            AiState state;
            if (!word(entry, "Name", state.name)) return false;
            if (stateNamed(state.name)) return fail(entry["Name"], "the state \"" + state.name + "\" is given twice");
            brain.states.push_back(std::move(state));
        }
        for (size_t s = 0; s < brain.states.size(); ++s) {
            const Json::Value& entry = list.AsArray()[s];
            AiState state = brain.states[s];
            if (!hook(entry, "Enter", state.enter) || !hook(entry, "Update", state.update) || !hook(entry, "Exit", state.exit)) return false;
            if (entry.Has("Transitions") && !transitions(entry["Transitions"], state)) return false;
            brain.states[s] = std::move(state);
        }
        if (root.Has("Initial")) {
            const std::string initial = root["Initial"].AsString();
            const std::optional<uint16_t> found = stateNamed(initial);
            if (!found) return fail(root["Initial"], "there is no state \"" + initial + "\"");
            brain.initial = *found;
        }
        return true;
    }

    bool read(const Json::Value& root) {
        if (!root.IsObject()) return fail(root, "a brain is an object");
        if (!only(root, {"Version", "Period", "Blackboard", "Tree", "States", "Initial"}, "a brain")) return false;
        if (!root.Has("Version")) return fail(root, "\"Version\" is missing");
        if (!root["Version"].IsNumber() || root["Version"].AsNumber() != 1.0) return fail(root["Version"], "\"Version\" is 1");
        if (root.Has("Period") && !whole(root["Period"], 1, kMaxBrainPeriod, "Period", brain.period)) return false;
        if (!keys(root)) return false;
        const bool hasTree = root.Has("Tree");
        const bool hasStates = root.Has("States");
        if (hasTree && hasStates) return fail(root["States"], "a brain has \"Tree\" or \"States\", not both");
        if (!hasTree && !hasStates) return fail(root, "a brain needs \"Tree\" or \"States\"");
        if (hasStates) return states(root["States"], root);
        if (root.Has("Initial")) return fail(root["Initial"], "\"Initial\" is a state machine's, and this brain has no \"States\"");
        return tree(root["Tree"]);
    }
};

} // namespace

bool ParseAiBrain(std::string_view name, std::string_view text, AiBrain& out, std::string& error) {
    error.clear();
    const std::string document(text);
    Json::Value root;
    Json::Parser parser(document, true);
    if (!parser.Parse(root)) {
        error = std::string(name) + ":" + std::to_string(Json::LineOfOffset(document, parser.ErrorOffset())) + ": " + parser.ErrorWhy();
        return false;
    }
    Reading reading{name, document, error};
    if (!reading.read(root)) return false;
    out = std::move(reading.brain);
    return true;
}

} // namespace Supersonic
