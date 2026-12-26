#include "core/AnimationGraph.hpp"
#include "core/AssetIO.hpp"

#include "core/Json.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace Supersonic {

namespace {

constexpr size_t kMaxGraphNameBytes = 128;

// The reading of one graph: the first fault wins, and it is the line of the value that was at fault.
struct Reader {
    const std::string& text;
    AnimationGraphParse& out;

    bool failed() const { return !out.error.empty(); }

    bool fail(const Json::Value& at, const std::string& what) {
        if (!failed()) {
            out.line = Json::LineOfOffset(text, at.Offset());
            out.error = what;
        }
        return false;
    }

    bool object(const Json::Value& value, const char* what, std::initializer_list<const char*> keys) {
        if (!value.IsObject()) return fail(value, std::string(what) + " is not an object");
        for (const auto& [key, member] : value.AsObject()) {
            if (std::none_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; })) {
                return fail(member, std::string(what) + " has no key \"" + key + "\"");
            }
        }
        return true;
    }

    // A list of at most `most` items.
    const Json::Array* list(const Json::Value& owner, const char* key, size_t most, const char* what) {
        const Json::Value& value = owner[key];
        if (!value.IsArray()) {
            fail(owner.Has(key) ? value : owner, std::string(what) + " needs a list \"" + key + "\"");
            return nullptr;
        }
        if (value.AsArray().size() > most) {
            fail(value, std::string("\"") + key + "\" has more than " + std::to_string(most) + " entries");
            return nullptr;
        }
        return &value.AsArray();
    }

    bool name(const Json::Value& owner, const char* key, const char* what, std::string& into) {
        const Json::Value& value = owner[key];
        if (!value.IsString() || value.AsString().empty()) {
            return fail(owner.Has(key) ? value : owner, std::string(what) + " needs a non-empty string \"" + key + "\"");
        }
        into = value.AsString();
        if (into.size() > kMaxGraphNameBytes) return fail(value, std::string("\"") + key + "\" is longer than 128 bytes");
        return true;
    }

    // A finite number in [low, high]; absent is `into` as it was.
    bool number(const Json::Value& owner, const char* key, double low, double high, double& into) {
        if (!owner.Has(key)) return true;
        const Json::Value& value = owner[key];
        const double n = value.AsNumber(low - 1.0);
        if (!value.IsNumber() || !std::isfinite(n) || n < low || n > high) {
            return fail(value, std::string("\"") + key + "\" must be a number from " + trimmed(low) + " to " + trimmed(high));
        }
        into = n;
        return true;
    }

    static std::string trimmed(double n) {
        std::ostringstream s;
        s << n;
        return s.str();
    }

    bool parameterIndex(const Json::Value& owner, const char* key, bool numeric, int& into) {
        std::string named;
        if (!name(owner, key, "a parameter reference", named)) return false;
        into = out.graph.findParameter(named);
        if (into < 0) return fail(owner[key], "no parameter is named \"" + named + "\"");
        const AnimGraphParamType type = out.graph.parameters[static_cast<size_t>(into)].type;
        if (numeric && type != AnimGraphParamType::Float && type != AnimGraphParamType::Int) {
            return fail(owner[key], "\"" + named + "\" is not a Float or Int parameter");
        }
        return true;
    }
};

bool readParameters(Reader& r, const Json::Value& root) {
    if (!root.Has("Parameters")) return true;
    const Json::Array* items = r.list(root, "Parameters", kMaxGraphParameters, "a graph");
    if (items == nullptr) return false;
    for (const Json::Value& item : *items) {
        if (!r.object(item, "a parameter", {"Name", "Type", "Default"})) return false;
        AnimGraphParameter parameter;
        if (!r.name(item, "Name", "a parameter", parameter.name)) return false;
        if (r.out.graph.findParameter(parameter.name) >= 0) return r.fail(item["Name"], "a second parameter named \"" + parameter.name + "\"");
        std::string type;
        if (!r.name(item, "Type", "a parameter", type)) return false;
        if (type == "Float") parameter.type = AnimGraphParamType::Float;
        else if (type == "Int") parameter.type = AnimGraphParamType::Int;
        else if (type == "Bool") parameter.type = AnimGraphParamType::Bool;
        else if (type == "Trigger") parameter.type = AnimGraphParamType::Trigger;
        else return r.fail(item["Type"], "\"" + type + "\" is not Float, Int, Bool or Trigger");

        if (item.Has("Default")) {
            const Json::Value& value = item["Default"];
            if (parameter.type == AnimGraphParamType::Trigger) return r.fail(value, "a Trigger has no Default");
            if (parameter.type == AnimGraphParamType::Bool) {
                if (!value.IsBool()) return r.fail(value, "a Bool's Default is true or false");
                parameter.defaultValue = value.AsBool() ? 1.0 : 0.0;
            } else {
                double n = 0.0;
                if (!r.number(item, "Default", -1.0e9, 1.0e9, n)) return false;
                if (parameter.type == AnimGraphParamType::Int && std::floor(n) != n) {
                    return r.fail(value, "an Int's Default is a whole number");
                }
                parameter.defaultValue = n;
            }
        }
        r.out.graph.parameters.push_back(std::move(parameter));
    }
    return true;
}

bool readSample(Reader& r, const Json::Value& item, bool twoD, AnimGraphSample& sample) {
    if (!r.object(item, "a blend point", {"Clip", "At"})) return false;
    if (!r.name(item, "Clip", "a blend point", sample.clip)) return false;
    const Json::Value& at = item["At"];
    if (twoD) {
        const Json::Array& xy = at.AsArray();
        if (!at.IsArray() || xy.size() != 2 || !xy[0].IsNumber() || !xy[1].IsNumber() || !std::isfinite(xy[0].AsNumber()) ||
            !std::isfinite(xy[1].AsNumber())) {
            return r.fail(item.Has("At") ? at : item, "a 2D blend point's \"At\" is two numbers");
        }
        sample.at = {xy[0].AsNumber(), xy[1].AsNumber()};
    } else {
        if (!at.IsNumber() || !std::isfinite(at.AsNumber())) return r.fail(item.Has("At") ? at : item, "a blend point's \"At\" is a number");
        sample.at = {at.AsNumber(), 0.0};
    }
    return true;
}

bool readBlend(Reader& r, const Json::Value& blend, bool twoD, AnimGraphState& state) {
    if (twoD) {
        if (!r.object(blend, "a Blend2D", {"X", "Y", "Points"})) return false;
        if (!r.parameterIndex(blend, "X", true, state.parameterX) || !r.parameterIndex(blend, "Y", true, state.parameterY)) return false;
    } else {
        if (!r.object(blend, "a Blend1D", {"Parameter", "Points"})) return false;
        if (!r.parameterIndex(blend, "Parameter", true, state.parameterX)) return false;
    }
    const Json::Array* points = r.list(blend, "Points", kMaxGraphSamples, "a blend");
    if (points == nullptr) return false;
    if (points->empty()) return r.fail(blend["Points"], "a blend needs at least one point");
    for (const Json::Value& item : *points) {
        AnimGraphSample sample;
        if (!readSample(r, item, twoD, sample)) return false;
        if (twoD) {
            for (const AnimGraphSample& before : state.samples) {
                if (before.at == sample.at) return r.fail(item, "two points at the same place");
            }
        } else if (!state.samples.empty() && !(sample.at.x > state.samples.back().at.x)) {
            return r.fail(item, "the points of a Blend1D are in increasing order of \"At\"");
        }
        state.samples.push_back(std::move(sample));
    }
    state.motion = twoD ? AnimGraphMotion::Blend2D : AnimGraphMotion::Blend1D;
    return true;
}

bool readState(Reader& r, const Json::Value& item, AnimGraphLayer& layer) {
    if (!r.object(item, "a state", {"Name", "Clip", "Blend1D", "Blend2D", "Speed", "SpeedParameter", "Loop"})) return false;
    AnimGraphState state;
    if (!r.name(item, "Name", "a state", state.name)) return false;
    if (state.name == "*") return r.fail(item["Name"], "\"*\" means any state and cannot name one");
    if (layer.findState(state.name) >= 0) return r.fail(item["Name"], "a second state named \"" + state.name + "\"");
    const int motions = (item.Has("Clip") ? 1 : 0) + (item.Has("Blend1D") ? 1 : 0) + (item.Has("Blend2D") ? 1 : 0);
    if (motions > 1) return r.fail(item, "a state has one of Clip, Blend1D and Blend2D");
    if (item.Has("Clip")) {
        AnimGraphSample sample;
        if (!r.name(item, "Clip", "a state", sample.clip)) return false;
        state.samples.push_back(std::move(sample));
        state.motion = AnimGraphMotion::Clip;
    } else if (item.Has("Blend1D")) {
        if (!readBlend(r, item["Blend1D"], false, state)) return false;
    } else if (item.Has("Blend2D")) {
        if (!readBlend(r, item["Blend2D"], true, state)) return false;
    }
    if (!r.number(item, "Speed", 0.0, 1000.0, state.speed)) return false;
    if (item.Has("SpeedParameter") && !r.parameterIndex(item, "SpeedParameter", true, state.speedParameter)) return false;
    if (item.Has("Loop")) {
        if (!item["Loop"].IsBool()) return r.fail(item["Loop"], "\"Loop\" is true or false");
        state.loop = item["Loop"].AsBool();
    }
    layer.states.push_back(std::move(state));
    return true;
}

bool readCondition(Reader& r, const Json::Value& item, AnimGraphTransition& transition) {
    if (!r.object(item, "a condition", {"Param", "Op", "Value"})) return false;
    AnimGraphCondition condition;
    if (!r.parameterIndex(item, "Param", false, condition.parameter)) return false;
    const AnimGraphParameter& parameter = r.out.graph.parameters[static_cast<size_t>(condition.parameter)];
    if (parameter.type == AnimGraphParamType::Trigger) {
        if (item.Has("Op") || item.Has("Value")) return r.fail(item, "a Trigger's condition is its name alone, with no Op and no Value");
        condition.op = AnimGraphCompare::Set;
    } else if (parameter.type == AnimGraphParamType::Bool && !item.Has("Op") && !item.Has("Value")) {
        condition.op = AnimGraphCompare::Equal;
        condition.value = 1.0;
    } else {
        std::string op;
        if (!r.name(item, "Op", "a condition", op)) return false;
        if (op == ">") condition.op = AnimGraphCompare::Greater;
        else if (op == "<") condition.op = AnimGraphCompare::Less;
        else if (op == ">=") condition.op = AnimGraphCompare::GreaterEqual;
        else if (op == "<=") condition.op = AnimGraphCompare::LessEqual;
        else if (op == "==") condition.op = AnimGraphCompare::Equal;
        else if (op == "!=") condition.op = AnimGraphCompare::NotEqual;
        else return r.fail(item["Op"], "\"" + op + "\" is not >, <, >=, <=, == or !=");
        if (parameter.type == AnimGraphParamType::Bool) {
            if (condition.op != AnimGraphCompare::Equal && condition.op != AnimGraphCompare::NotEqual) {
                return r.fail(item["Op"], "a Bool is compared with == or !=");
            }
            if (!item["Value"].IsBool()) return r.fail(item, "a Bool's Value is true or false");
            condition.value = item["Value"].AsBool() ? 1.0 : 0.0;
        } else {
            if (!item.Has("Value")) return r.fail(item, "a condition with an Op needs a Value");
            if (!r.number(item, "Value", -1.0e9, 1.0e9, condition.value)) return false;
        }
    }
    transition.when.push_back(condition);
    return true;
}

bool readTransition(Reader& r, const Json::Value& item, AnimGraphLayer& layer) {
    if (!r.object(item, "a transition", {"From", "To", "When", "Duration", "ExitTime", "StartPhase"})) return false;
    AnimGraphTransition transition;
    std::string from;
    std::string to;
    if (!r.name(item, "From", "a transition", from) || !r.name(item, "To", "a transition", to)) return false;
    if (from != "*") {
        transition.from = layer.findState(from);
        if (transition.from < 0) return r.fail(item["From"], "no state is named \"" + from + "\"");
    }
    transition.to = layer.findState(to);
    if (transition.to < 0) return r.fail(item["To"], "no state is named \"" + to + "\"");
    if (transition.from == transition.to) return r.fail(item["To"], "a transition goes from a state to another one");
    if (item.Has("When")) {
        const Json::Array* when = r.list(item, "When", kMaxGraphConditions, "a transition");
        if (when == nullptr) return false;
        for (const Json::Value& condition : *when) {
            if (!readCondition(r, condition, transition)) return false;
        }
    }
    if (!r.number(item, "Duration", 0.0, 3600.0, transition.duration)) return false;
    if (!r.number(item, "StartPhase", 0.0, 1.0, transition.startPhase)) return false;
    if (item.Has("ExitTime")) {
        if (!r.number(item, "ExitTime", 0.0, 1.0, transition.exitTime)) return false;
        if (!(transition.exitTime > 0.0)) return r.fail(item["ExitTime"], "\"ExitTime\" is a phase above 0 and at most 1");
    }
    if (transition.when.empty() && transition.exitTime < 0.0) {
        return r.fail(item, "a transition needs a condition or an ExitTime, or it would be taken at once");
    }
    layer.transitions.push_back(std::move(transition));
    return true;
}

bool readLayer(Reader& r, const Json::Value& item, bool base) {
    if (!r.object(item, "a layer", {"Name", "Weight", "WeightParameter", "Mode", "Mask", "Entry", "States", "Transitions"})) return false;
    AnimGraphLayer layer;
    if (!r.name(item, "Name", "a layer", layer.name)) return false;
    for (const AnimGraphLayer& other : r.out.graph.layers) {
        if (other.name == layer.name) return r.fail(item["Name"], "a second layer named \"" + layer.name + "\"");
    }
    if (base) {
        for (const char* key : {"Weight", "WeightParameter", "Mode", "Mask"}) {
            if (item.Has(key)) return r.fail(item[key], std::string("the base layer is the whole body and has no \"") + key + "\"");
        }
    }
    double weight = 1.0;
    if (!r.number(item, "Weight", 0.0, 1.0, weight)) return false;
    layer.weight = static_cast<float>(weight);
    if (item.Has("WeightParameter") && !r.parameterIndex(item, "WeightParameter", true, layer.weightParameter)) return false;
    if (item.Has("Mode")) {
        std::string mode;
        if (!r.name(item, "Mode", "a layer", mode)) return false;
        if (mode == "Override") layer.mode = AnimGraphLayerMode::Override;
        else if (mode == "Additive") layer.mode = AnimGraphLayerMode::Additive;
        else return r.fail(item["Mode"], "\"" + mode + "\" is not Override or Additive");
    }
    if (item.Has("Mask")) {
        const Json::Array* mask = r.list(item, "Mask", kMaxGraphMask, "a layer");
        if (mask == nullptr) return false;
        if (mask->empty()) return r.fail(item["Mask"], "an empty Mask weighs no joint; leave it out for every joint");
        for (const Json::Value& entry : *mask) {
            if (!r.object(entry, "a mask entry", {"Joint", "Weight"})) return false;
            AnimGraphMaskEntry masked;
            if (!r.name(entry, "Joint", "a mask entry", masked.joint)) return false;
            double w = 1.0;
            if (!r.number(entry, "Weight", 0.0, 1.0, w)) return false;
            masked.weight = static_cast<float>(w);
            layer.mask.push_back(std::move(masked));
        }
    }
    const Json::Array* states = r.list(item, "States", kMaxGraphStates, "a layer");
    if (states == nullptr) return false;
    if (states->empty()) return r.fail(item["States"], "a layer's \"States\" needs at least one state");
    for (const Json::Value& state : *states) {
        if (!readState(r, state, layer)) return false;
    }
    if (item.Has("Entry")) {
        std::string entry;
        if (!r.name(item, "Entry", "a layer", entry)) return false;
        layer.entry = layer.findState(entry);
        if (layer.entry < 0) return r.fail(item["Entry"], "no state is named \"" + entry + "\"");
    }
    if (item.Has("Transitions")) {
        const Json::Array* transitions = r.list(item, "Transitions", kMaxGraphTransitions, "a layer");
        if (transitions == nullptr) return false;
        for (const Json::Value& transition : *transitions) {
            if (!readTransition(r, transition, layer)) return false;
        }
    }
    r.out.graph.layers.push_back(std::move(layer));
    return true;
}

// FNV-1a, over values written one after another.
struct Digest {
    std::uint64_t value{1469598103934665603ull};
    void bytes(const void* data, size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            value ^= p[i];
            value *= 1099511628211ull;
        }
    }
    void number(std::uint64_t v) {
        unsigned char le[8];
        for (int i = 0; i < 8; ++i) le[i] = static_cast<unsigned char>(v >> (8 * i));
        bytes(le, sizeof le);
    }
    void integer(int v) { number(static_cast<std::uint64_t>(static_cast<std::int64_t>(v))); }
    void real(double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        number(bits);
    }
    void text(const std::string& s) {
        number(s.size());
        bytes(s.data(), s.size());
    }
};

bool readFile(const std::string& path, std::string& into) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) return false;
    std::ostringstream buffer;
    buffer << file->rdbuf();
    into = buffer.str();
    return true;
}

} // namespace

int AnimGraphLayer::findState(const std::string& stateName) const {
    for (size_t i = 0; i < states.size(); ++i) {
        if (states[i].name == stateName) return static_cast<int>(i);
    }
    return -1;
}

int AnimationGraph::findParameter(const std::string& parameterName) const {
    for (size_t i = 0; i < parameters.size(); ++i) {
        if (parameters[i].name == parameterName) return static_cast<int>(i);
    }
    return -1;
}

std::uint64_t AnimationGraph::digest() const {
    Digest d;
    d.number(parameters.size());
    for (const AnimGraphParameter& p : parameters) {
        d.text(p.name);
        d.integer(static_cast<int>(p.type));
        d.real(p.defaultValue);
    }
    d.number(layers.size());
    for (const AnimGraphLayer& layer : layers) {
        d.text(layer.name);
        d.real(layer.weight);
        d.integer(layer.weightParameter);
        d.integer(static_cast<int>(layer.mode));
        d.number(layer.mask.size());
        for (const AnimGraphMaskEntry& m : layer.mask) {
            d.text(m.joint);
            d.real(m.weight);
        }
        d.integer(layer.entry);
        d.number(layer.states.size());
        for (const AnimGraphState& s : layer.states) {
            d.text(s.name);
            d.integer(static_cast<int>(s.motion));
            d.number(s.samples.size());
            for (const AnimGraphSample& sample : s.samples) {
                d.text(sample.clip);
                d.real(sample.at.x);
                d.real(sample.at.y);
            }
            d.integer(s.parameterX);
            d.integer(s.parameterY);
            d.real(s.speed);
            d.integer(s.speedParameter);
            d.integer(s.loop ? 1 : 0);
        }
        d.number(layer.transitions.size());
        for (const AnimGraphTransition& t : layer.transitions) {
            d.integer(t.from);
            d.integer(t.to);
            d.real(t.duration);
            d.real(t.exitTime);
            d.real(t.startPhase);
            d.number(t.when.size());
            for (const AnimGraphCondition& c : t.when) {
                d.integer(c.parameter);
                d.integer(static_cast<int>(c.op));
                d.real(c.value);
            }
        }
    }
    return d.value;
}

AnimationGraphParse ParseAnimationGraph(const std::string& text) {
    AnimationGraphParse out;
    Json::Value root;
    Json::Parser parser(text, true);
    if (!parser.Parse(root)) {
        out.line = Json::LineOfOffset(text, parser.ErrorOffset());
        out.error = parser.ErrorWhy();
        return out;
    }
    Reader r{text, out};
    const auto finish = [&]() {
        out.ok = !r.failed();
        if (!out.ok) out.graph = AnimationGraph{};
        return out;
    };
    if (!r.object(root, "a graph", {"Version", "Parameters", "Layers"})) return finish();
    if (!root["Version"].IsNumber() || root["Version"].AsNumber() != 1.0) {
        r.fail(root.Has("Version") ? root["Version"] : root, "\"Version\" must be 1");
        return finish();
    }
    if (!readParameters(r, root)) return finish();
    const Json::Array* layers = r.list(root, "Layers", kMaxGraphLayers, "a graph");
    if (layers == nullptr) return finish();
    if (layers->empty()) {
        r.fail(root["Layers"], "\"Layers\" needs at least one layer");
        return finish();
    }
    for (size_t i = 0; i < layers->size(); ++i) {
        if (!readLayer(r, (*layers)[i], i == 0)) return finish();
    }
    return finish();
}

void BlendWeights1D(const std::vector<double>& points, double at, std::vector<double>& weights) {
    weights.assign(points.size(), 0.0);
    if (points.empty()) return;
    // Written so that a NaN takes the first point, as an at below it does.
    if (!(at > points.front())) {
        weights.front() = 1.0;
        return;
    }
    if (at >= points.back()) {
        weights.back() = 1.0;
        return;
    }
    size_t i = 0;
    while (i + 2 < points.size() && at >= points[i + 1]) ++i;
    const double t = (at - points[i]) / (points[i + 1] - points[i]);
    weights[i] = 1.0 - t;
    weights[i + 1] = t;
}

void BlendWeights2D(const std::vector<glm::dvec2>& points, const glm::dvec2& at, std::vector<double>& weights) {
    weights.assign(points.size(), 0.0);
    if (points.empty()) return;
    if (!std::isfinite(at.x) || !std::isfinite(at.y)) {
        weights.front() = 1.0;
        return;
    }
    double sum = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
        double band = 1.0;
        for (size_t j = 0; j < points.size(); ++j) {
            if (j == i) continue;
            const double dx = points[j].x - points[i].x;
            const double dy = points[j].y - points[i].y;
            const double along = ((at.x - points[i].x) * dx + (at.y - points[i].y) * dy) / (dx * dx + dy * dy);
            band = std::min(band, std::clamp(1.0 - along, 0.0, 1.0));
        }
        weights[i] = band;
        sum += band;
    }
    // The point nearest the place is always worth at least a half, so the sum is never 0.
    for (double& w : weights) w /= sum;
}

AnimationGraphLibrary& AnimationGraphLibrary::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<AnimationGraphLibrary>()) return *found;
    return registry.ctx().emplace<AnimationGraphLibrary>();
}

const AnimationGraphLibrary* AnimationGraphLibrary::Find(const entt::registry& registry) {
    return registry.ctx().find<AnimationGraphLibrary>();
}

bool AnimationGraphLibrary::apply(const std::string& path, const std::string& text, Slot& slot) {
    AnimationGraphParse parsed = ParseAnimationGraph(text);
    if (!parsed.ok) {
        slot.error = path + ":" + std::to_string(parsed.line) + ": " + parsed.error;
        SUPERSONIC_LOG_ERROR("AnimationGraph") << slot.error;
        return false;
    }
    slot.graph = std::move(parsed.graph);
    slot.digest = slot.graph.digest();
    slot.loaded = true;
    slot.error.clear();
    return true;
}

const AnimationGraph* AnimationGraphLibrary::Acquire(const std::string& path) {
    auto found = m_slots.find(path);
    if (found == m_slots.end()) {
        found = m_slots.emplace(path, std::make_unique<Slot>()).first;
        Reload(path);
    }
    return found->second->loaded ? &found->second->graph : nullptr;
}

bool AnimationGraphLibrary::Insert(const std::string& key, const std::string& text) {
    auto& slot = m_slots[key];
    if (!slot) slot = std::make_unique<Slot>();
    return apply(key, text, *slot);
}

bool AnimationGraphLibrary::Reload(const std::string& path) {
    auto& slot = m_slots[path];
    if (!slot) slot = std::make_unique<Slot>();
    std::string text;
    if (!readFile(path, text)) {
        slot->error = path + ": the file cannot be read";
        SUPERSONIC_LOG_ERROR("AnimationGraph") << slot->error;
        return false;
    }
    return apply(path, text, *slot);
}

bool AnimationGraphLibrary::ReloadIfAsked(const std::string& path) {
    return m_slots.count(path) != 0 && Reload(path);
}

std::uint64_t AnimationGraphLibrary::ContentDigest(const entt::registry& registry, const std::string& path) {
    if (path.empty()) return 0;
    // The one const_cast, as MeshColliderCache's: a cache is not state, and asking it loads what is not loaded.
    AnimationGraphLibrary& library = For(const_cast<entt::registry&>(registry));
    library.Acquire(path);
    return library.DigestOf(path);
}

std::uint64_t AnimationGraphLibrary::DigestOf(const std::string& path) const {
    const auto found = m_slots.find(path);
    return found != m_slots.end() && found->second->loaded ? found->second->digest : 0;
}

std::string AnimationGraphLibrary::ErrorOf(const std::string& path) const {
    const auto found = m_slots.find(path);
    return found != m_slots.end() ? found->second->error : std::string();
}

} // namespace Supersonic
