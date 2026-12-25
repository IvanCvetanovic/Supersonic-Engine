#include "core/StateBreakdown.hpp"

#include "core/JsonWriter.hpp"
#include "core/StateHash.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Supersonic::StateHash {

namespace {

// FNV-1a, as StateHash mixes (core/StateHash.cpp). A second copy on purpose: Recompose is an oracle for the fold, and it is held to
// Compute by the suite, so a difference between the two copies is a red test and not a silent one.
uint64_t mix(uint64_t hash, const void* data, size_t bytes) {
    const auto* input = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= input[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t mixFields(uint64_t hash, const std::vector<Field>& fields) {
    for (const Field& field : fields) {
        if (field.mixed) hash = mix(hash, field.bytes.data(), field.bytes.size());
    }
    return hash;
}

// Where a contributor's chain starts (core/StateHash.cpp): the seed every chain starts from, then its name.
constexpr uint64_t kContributorSeed = 1469598103934665603ull;

const char* const kAbsent = "(absent)";

template <class T>
T read(const std::string& bytes, size_t at) {
    T value{};
    if (at + sizeof(T) <= bytes.size()) std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

std::string hexOf(uint64_t value) {
    char text[2 + 16 + 1];
    std::snprintf(text, sizeof(text), "0x%016llx", static_cast<unsigned long long>(value));
    return text;
}

std::string bytesInHex(std::string_view bytes) {
    static const char* const digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}

// A string in quotes, with what a terminal would not show written as \xNN.
std::string quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F || c == '"' || c == '\\') {
            out += "\\x" + bytesInHex(std::string_view(&c, 1));
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

// The shortest text that is the float again; a number that is not finite says which it is and its bits, which the hash tells apart.
std::string floatText(float value) {
    if (std::isfinite(value)) return Json::FloatText(value);
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", bits);
    return std::string(std::isnan(value) ? "nan " : value > 0 ? "inf " : "-inf ") + text;
}

std::string doubleText(double value) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.17g", value);
    return text;
}

// The first cell of a run that differs, in the two words FieldDifference wants: "cell 37 = 3". The run's first index is in its path.
std::pair<std::string, std::string> firstCell(const Field& first, const Field& second) {
    size_t start = 0;
    if (const size_t open = first.path.find('['); open != std::string::npos) start = static_cast<size_t>(std::strtoull(first.path.c_str() + open + 1, nullptr, 10));
    const size_t cells = std::min(first.bytes.size(), second.bytes.size()) / sizeof(int32_t);
    size_t at = 0;
    size_t differing = 0;
    for (size_t i = 0; i < cells; ++i) {
        if (read<int32_t>(first.bytes, i * 4) != read<int32_t>(second.bytes, i * 4)) {
            if (differing++ == 0) at = i;
        }
    }
    if (differing == 0) return {FieldValueText(first), FieldValueText(second)};
    const std::string more = differing > 1 ? " (" + std::to_string(differing) + " cells of the run differ)" : std::string();
    const std::string name = "cell " + std::to_string(start + at) + " = ";
    return {name + std::to_string(read<int32_t>(first.bytes, at * 4)) + more, name + std::to_string(read<int32_t>(second.bytes, at * 4)) + more};
}

// Every field that is in one list and not the other, or is in both with other bytes; in the first list's order, then the second's.
// A path may come more than once (a contributor's row of like writes with no index): the n-th of one is held against the n-th of the
// other.
std::vector<FieldDifference> differingFields(const std::vector<Field>& first, const std::vector<Field>& second) {
    // Each path's fields in the second list, in its order, and how many of them the first list has taken.
    struct Others {
        std::vector<const Field*> fields;
        size_t taken{0};
    };
    std::map<std::string_view, Others> others;
    for (const Field& field : second) others[field.path].fields.push_back(&field);
    std::vector<FieldDifference> out;
    for (const Field& field : first) {
        const auto found = others.find(field.path);
        if (found == others.end() || found->second.taken == found->second.fields.size()) {
            out.push_back(FieldDifference{field.path, FieldValueText(field), kAbsent});
            continue;
        }
        const Field& other = *found->second.fields[found->second.taken++];
        if (field.bytes != other.bytes || field.type != other.type) {
            if (field.type == FieldType::I32Array && other.type == FieldType::I32Array) {
                auto [a, b] = firstCell(field, other);
                out.push_back(FieldDifference{field.path, std::move(a), std::move(b)});
            } else {
                out.push_back(FieldDifference{field.path, FieldValueText(field), FieldValueText(other)});
            }
        }
    }
    for (const Field& field : second) {
        // The ones taken are the first of their path.
        size_t& taken = others.find(field.path)->second.taken;
        if (taken > 0) {
            --taken;
            continue;
        }
        out.push_back(FieldDifference{field.path, kAbsent, FieldValueText(field)});
    }
    return out;
}

// The canonical order of entities (core/StateBreakdown.hpp): ids first, ascending, then the slots.
std::tuple<bool, uint64_t> placeOf(const EntityState& entity) { return {!entity.hasId, entity.key}; }

// --- the dump's words -------------------------------------------------------------------------------

constexpr const char* kDumpHeader = "statebreakdown 1";

const char* typeWord(FieldType type) {
    switch (type) {
    case FieldType::Marker: return "marker";
    case FieldType::F32: return "f32";
    case FieldType::F64: return "f64";
    case FieldType::U8: return "u8";
    case FieldType::U32: return "u32";
    case FieldType::I32: return "i32";
    case FieldType::U64: return "u64";
    case FieldType::I64: return "i64";
    case FieldType::Text: return "text";
    case FieldType::Bytes: return "bytes";
    case FieldType::I32Array: return "i32s";
    }
    return "bytes";
}

std::optional<FieldType> typeOfWord(std::string_view word) {
    for (int i = 0; i <= static_cast<int>(FieldType::I32Array); ++i) {
        const auto type = static_cast<FieldType>(i);
        if (word == typeWord(type)) return type;
    }
    return std::nullopt;
}

// A name or a path as one word: space, % and what a terminal would not show are %XX, and "-" stands for nothing.
std::string word(std::string_view text) {
    if (text.empty()) return "-";
    if (text == "-") return "%2d";
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte == 0x7F || c == '%') out += "%" + bytesInHex(std::string_view(&c, 1));
        else out.push_back(c);
    }
    return out;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool fromHex(std::string_view text, std::string& out) {
    out.clear();
    if (text.size() % 2 != 0) return false;
    for (size_t i = 0; i < text.size(); i += 2) {
        const int high = hexDigit(text[i]);
        const int low = hexDigit(text[i + 1]);
        if (high < 0 || low < 0) return false;
        out.push_back(static_cast<char>((high << 4) | low));
    }
    return true;
}

bool fromWord(std::string_view text, std::string& out) {
    out.clear();
    if (text == "-") return true;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out.push_back(text[i]);
            continue;
        }
        std::string byte;
        if (i + 2 >= text.size() || !fromHex(text.substr(i + 1, 2), byte)) return false;
        out += byte;
        i += 2;
    }
    return true;
}

// Sixteen hex digits, with or without "0x".
bool fromHash(std::string_view text, uint64_t& out) {
    if (text.substr(0, 2) == "0x") text.remove_prefix(2);
    if (text.size() != 16) return false;
    out = 0;
    for (const char c : text) {
        const int digit = hexDigit(c);
        if (digit < 0) return false;
        out = (out << 4) | static_cast<uint64_t>(digit);
    }
    return true;
}

bool fromNumber(std::string_view text, uint64_t& out) {
    if (text.empty() || text.size() > 20) return false;
    out = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        const auto digit = static_cast<uint64_t>(c - '0');
        if (out > (~uint64_t{0} - digit) / 10) return false;
        out = out * 10 + digit;
    }
    return true;
}

bool fromEntityKey(std::string_view text, bool& hasId, uint64_t& key) {
    if (text.substr(0, 3) == "id:") {
        hasId = true;
        return fromNumber(text.substr(3), key);
    }
    if (text.substr(0, 5) == "slot:") {
        hasId = false;
        return fromNumber(text.substr(5), key);
    }
    return false;
}

// The next line of `rest`, without its end (and without a CR, for a file that went through Windows).
bool nextLine(std::string_view& rest, std::string_view& line) {
    if (rest.empty()) return false;
    const size_t end = rest.find('\n');
    line = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    return true;
}

// The next word of `line`, cut off it.
std::string_view nextWord(std::string_view& line) {
    const size_t end = line.find(' ');
    const std::string_view out = line.substr(0, end);
    line = end == std::string_view::npos ? std::string_view() : line.substr(end + 1);
    return out;
}

void writeFields(std::string& out, const std::string& owner, const std::vector<Field>& fields) {
    for (const Field& field : fields) {
        out += owner + " " + word(field.path) + " " + typeWord(field.type) + (field.mixed ? " m " : " d ");
        out += field.bytes.empty() ? "-" : bytesInHex(field.bytes);
        out += " " + FieldValueText(field) + "\n";
    }
}

uint64_t contributorChain(const ContributorState& contributor) {
    return mixFields(mix(kContributorSeed, contributor.name.data(), contributor.name.size()), contributor.writes);
}

// --- the ring ---------------------------------------------------------------------------------------

constexpr const char* kRingHeader = "hashring 1";

std::string chunkText(const ChunkHash& chunk, uint32_t size) {
    return EntityKeyText(chunk.hasId, chunk.first) + ".." + std::to_string(chunk.first + size - 1);
}

// The names whose hashes differ, or that only one side has, in the first's order and then the second's.
template <class Entry, class Same, class Name>
std::vector<std::string> differing(const std::vector<Entry>& first, const std::vector<Entry>& second, const Same& same, const Name& name) {
    std::vector<std::string> out;
    for (const Entry& x : first) {
        const auto found = std::find_if(second.begin(), second.end(), [&](const Entry& y) { return same(x, y); });
        if (found == second.end() || !(*found == x)) out.push_back(name(x));
    }
    for (const Entry& y : second) {
        if (std::none_of(first.begin(), first.end(), [&](const Entry& x) { return same(x, y); })) out.push_back(name(y));
    }
    return out;
}

} // namespace

std::string EntityKeyText(bool hasId, uint64_t key) { return (hasId ? "id:" : "slot:") + std::to_string(key); }

std::string FieldValueText(const Field& field) {
    const std::string& bytes = field.bytes;
    switch (field.type) {
    case FieldType::Marker: return hexOf(read<uint64_t>(bytes, 0));
    case FieldType::F32: return floatText(read<float>(bytes, 0));
    case FieldType::F64: return doubleText(read<double>(bytes, 0));
    case FieldType::U8: return std::to_string(read<uint8_t>(bytes, 0));
    case FieldType::U32: return std::to_string(read<uint32_t>(bytes, 0));
    case FieldType::I32: return std::to_string(read<int32_t>(bytes, 0));
    case FieldType::U64: return std::to_string(read<uint64_t>(bytes, 0));
    case FieldType::I64: return std::to_string(read<int64_t>(bytes, 0));
    case FieldType::Text: return quoted(bytes);
    case FieldType::Bytes: return bytesInHex(bytes);
    case FieldType::I32Array: {
        std::string out = "[";
        for (size_t at = 0; at + 4 <= bytes.size(); at += 4) out += (at != 0 ? " " : "") + std::to_string(read<int32_t>(bytes, at));
        return out + "]";
    }
    }
    return bytesInHex(bytes);
}

uint64_t Recompose(const EntityState& entity) { return mixFields(entity.seed, entity.fields); }

uint64_t Recompose(const StateBreakdown& breakdown) {
    uint64_t total = 0;
    for (const EntityState& entity : breakdown.entities) total += Recompose(entity);
    const uint64_t entities = breakdown.entities.size();
    uint64_t hash = mix(total, &entities, sizeof(entities));

    for (const WorldTerm& term : breakdown.world) hash = mixFields(hash, term.fields);

    if (!breakdown.contributors.empty()) {
        uint64_t gameTotal = 0;
        for (const ContributorState& contributor : breakdown.contributors) gameTotal += contributorChain(contributor);
        const uint64_t count = breakdown.contributors.size();
        hash = mix(hash, &gameTotal, sizeof(gameTotal));
        hash = mix(hash, &count, sizeof(count));
    }
    return hash;
}

Divergence FirstDivergence(const StateBreakdown& first, const StateBreakdown& second) {
    Divergence out;
    const auto headline = [&](const EntityState& entity, int onlyIn, std::vector<FieldDifference> fields) {
        if (out.kind == Divergence::Kind::Entity) {
            ++out.moreEntities;
            return;
        }
        out.kind = Divergence::Kind::Entity;
        out.hasId = entity.hasId;
        out.key = entity.key;
        out.name = entity.name;
        out.onlyIn = onlyIn;
        out.fields = std::move(fields);
    };

    // Both lists are in the canonical order, so they are walked together.
    size_t a = 0;
    size_t b = 0;
    while (a < first.entities.size() || b < second.entities.size()) {
        const bool onlyFirst = b == second.entities.size() || (a < first.entities.size() && placeOf(first.entities[a]) < placeOf(second.entities[b]));
        const bool onlySecond = a == first.entities.size() || (b < second.entities.size() && placeOf(second.entities[b]) < placeOf(first.entities[a]));
        if (onlyFirst) {
            headline(first.entities[a++], 1, {});
        } else if (onlySecond) {
            headline(second.entities[b++], 2, {});
        } else {
            const EntityState& x = first.entities[a++];
            const EntityState& y = second.entities[b++];
            if (x.hash == y.hash && x.seed == y.seed && x.fields == y.fields) continue;
            headline(x, 0, differingFields(x.fields, y.fields));
        }
    }

    // The world's terms and the contributors, each by name.
    const auto other = [&](Divergence::Kind kind, const std::string& term, int onlyIn, std::vector<FieldDifference> fields) {
        if (out.kind == Divergence::Kind::None) {
            out.kind = kind;
            out.term = term;
            out.onlyIn = onlyIn;
            out.fields = std::move(fields);
        } else {
            out.otherTerms.push_back(term);
        }
    };
    const auto compare = [&](const auto& mine, const auto& theirs, Divergence::Kind kind, const auto& fieldsOf) {
        for (const auto& x : mine) {
            const auto found = std::find_if(theirs.begin(), theirs.end(), [&](const auto& y) { return y.name == x.name; });
            if (found == theirs.end()) other(kind, x.name, 1, {});
            else if (!(x == *found)) other(kind, x.name, 0, differingFields(fieldsOf(x), fieldsOf(*found)));
        }
        for (const auto& y : theirs) {
            if (std::none_of(mine.begin(), mine.end(), [&](const auto& x) { return x.name == y.name; })) other(kind, y.name, 2, {});
        }
    };
    compare(first.world, second.world, Divergence::Kind::World, [](const WorldTerm& term) -> const std::vector<Field>& { return term.fields; });
    compare(first.contributors, second.contributors, Divergence::Kind::Contributor,
            [](const ContributorState& contributor) -> const std::vector<Field>& { return contributor.writes; });

    // Two totals that differ with no field to show for it are still two totals that differ (a breakdown made by hand, say).
    if (out.kind == Divergence::Kind::None && first.total != second.total) {
        out.kind = Divergence::Kind::World;
        out.term = "total";
        out.fields = {FieldDifference{"total", hexOf(first.total), hexOf(second.total)}};
    }
    return out;
}

std::string DescribeDivergence(const StateBreakdown& first, const StateBreakdown& second) {
    const Divergence found = FirstDivergence(first, second);
    if (!found) return {};
    std::string out;
    if (found.kind == Divergence::Kind::Entity) {
        out = "entity " + EntityKeyText(found.hasId, found.key);
        if (!found.name.empty()) out += " " + quoted(found.name);
    } else {
        out = (found.kind == Divergence::Kind::World ? "world term " : "contributor ") + found.term;
    }
    if (found.onlyIn != 0) {
        out += found.onlyIn == 1 ? " is only in the first\n" : " is only in the second\n";
    } else {
        out += " differs (first | second):\n";
        for (const FieldDifference& field : found.fields) out += "  " + field.path + ": " + field.first + " | " + field.second + "\n";
    }
    if (found.moreEntities != 0) out += std::to_string(found.moreEntities) + " more " + (found.moreEntities == 1 ? "entity differs" : "entities differ") + "\n";
    if (!found.otherTerms.empty()) {
        out += "also differs:";
        for (const std::string& term : found.otherTerms) out += " " + term;
        out += "\n";
    }
    return out;
}

std::string Dump(const StateBreakdown& breakdown) {
    std::string out = std::string(kDumpHeader) + "\n";
    out += "tick " + std::to_string(breakdown.tick) + "\n";
    out += "total " + hexOf(breakdown.total) + "\n";
    for (const EntityState& entity : breakdown.entities) {
        const std::string owner = EntityKeyText(entity.hasId, entity.key);
        out += "entity " + owner + " seed " + hexOf(entity.seed) + " hash " + hexOf(entity.hash) + " name " + word(entity.name) + "\n";
        writeFields(out, owner, entity.fields);
    }
    for (const WorldTerm& term : breakdown.world) {
        out += "term " + word(term.name) + "\n";
        writeFields(out, "term:" + word(term.name), term.fields);
    }
    for (const ContributorState& contributor : breakdown.contributors) {
        out += "contributor " + word(contributor.name) + " " + hexOf(contributor.value) + "\n";
        writeFields(out, "contributor:" + word(contributor.name), contributor.writes);
    }
    return out + "end\n";
}

std::optional<StateBreakdown> ParseDump(std::string_view text, std::string* error) {
    size_t number = 0;
    const auto refuse = [&](const std::string& why) -> std::optional<StateBreakdown> {
        if (error != nullptr) *error = why;
        return std::nullopt;
    };
    const auto badLine = [&] { return refuse("line " + std::to_string(number) + " of the dump is not one of a state breakdown"); };

    std::string_view rest = text;
    std::string_view line;
    bool found = false;
    while (!found && nextLine(rest, line)) {
        ++number;
        found = line == kDumpHeader;
    }
    if (!found) return refuse("there is no \"" + std::string(kDumpHeader) + "\" line");

    StateBreakdown out;
    std::string owner;                    // of the field lines that may follow
    std::vector<Field>* fields = nullptr; // and where they go
    bool ticked = false;
    bool totalled = false;
    bool ended = false;
    while (!ended && nextLine(rest, line)) {
        ++number;
        std::string_view words = line;
        const std::string_view first = nextWord(words);
        if (first == "tick" && !ticked) {
            if (!fromNumber(words, out.tick)) return badLine();
            ticked = true;
        } else if (first == "total" && !totalled) {
            if (!fromHash(words, out.total)) return badLine();
            totalled = true;
        } else if (first == "entity") {
            EntityState entity;
            const std::string_view key = nextWord(words);
            if (!fromEntityKey(key, entity.hasId, entity.key) || nextWord(words) != "seed" || !fromHash(nextWord(words), entity.seed) || nextWord(words) != "hash"
                || !fromHash(nextWord(words), entity.hash) || nextWord(words) != "name" || !fromWord(nextWord(words), entity.name)) {
                return badLine();
            }
            owner = std::string(key);
            out.entities.push_back(std::move(entity));
            fields = &out.entities.back().fields;
        } else if (first == "term") {
            WorldTerm term;
            const std::string_view name = nextWord(words);
            if (!fromWord(name, term.name)) return badLine();
            owner = "term:" + std::string(name);
            out.world.push_back(std::move(term));
            fields = &out.world.back().fields;
        } else if (first == "contributor") {
            ContributorState contributor;
            const std::string_view name = nextWord(words);
            if (!fromWord(name, contributor.name) || !fromHash(nextWord(words), contributor.value)) return badLine();
            owner = "contributor:" + std::string(name);
            out.contributors.push_back(std::move(contributor));
            fields = &out.contributors.back().writes;
        } else if (first == "end" && words.empty()) {
            ended = true;
        } else if (fields != nullptr && first == owner) {
            Field field;
            const std::string_view path = nextWord(words);
            const std::optional<FieldType> type = typeOfWord(nextWord(words));
            const std::string_view mixed = nextWord(words);
            const std::string_view bytes = nextWord(words);
            if (!fromWord(path, field.path) || !type || (mixed != "m" && mixed != "d") || (bytes != "-" && !fromHex(bytes, field.bytes))) return badLine();
            field.type = *type;
            field.mixed = mixed == "m";
            fields->push_back(std::move(field));
        } else {
            return badLine();
        }
    }
    if (!ended || !ticked || !totalled) return refuse("the dump is cut short");

    // What was read must be what was written: every chain adds up to its own number.
    for (const EntityState& entity : out.entities) {
        if (Recompose(entity) != entity.hash) return refuse("the fields of " + EntityKeyText(entity.hasId, entity.key) + " do not add up to its hash");
    }
    for (const ContributorState& contributor : out.contributors) {
        if (contributorChain(contributor) != contributor.value) return refuse("the writes of contributor " + contributor.name + " do not add up to its value");
    }
    if (Recompose(out) != out.total) return refuse("the dump's fields do not add up to its total");
    return out;
}

size_t ByteSizeOf(const TickHashes& hashes) {
    size_t bytes = sizeof(TickHashes) + hashes.chunks.size() * sizeof(ChunkHash) + hashes.entities.size() * sizeof(EntityHash);
    for (const std::vector<NamedHash>* named : {&hashes.terms, &hashes.contributors}) {
        for (const NamedHash& one : *named) bytes += sizeof(NamedHash) + one.name.size();
    }
    return bytes;
}

void HashRing::Record(const entt::registry& registry, uint64_t tick) { Push(HashTick(registry, tick, m_config.chunkSize, m_config.perEntity)); }

void HashRing::Push(TickHashes hashes) {
    while (!m_ticks.empty() && m_ticks.back().tick >= hashes.tick) {
        m_bytes -= ByteSizeOf(m_ticks.back());
        m_ticks.pop_back();
    }
    m_bytes += ByteSizeOf(hashes);
    m_ticks.push_back(std::move(hashes));
    // The newest is kept however small the bounds: it is what a mismatch is being reported about.
    while (m_ticks.size() > 1 && (m_ticks.size() > m_config.maxTicks || m_bytes > m_config.maxBytes)) {
        m_bytes -= ByteSizeOf(m_ticks.front());
        m_ticks.pop_front();
    }
}

const TickHashes* HashRing::At(uint64_t tick) const {
    const auto found = std::lower_bound(m_ticks.begin(), m_ticks.end(), tick, [](const TickHashes& one, uint64_t wanted) { return one.tick < wanted; });
    return found != m_ticks.end() && found->tick == tick ? &*found : nullptr;
}

void HashRing::Clear() {
    m_ticks.clear();
    m_bytes = 0;
}

std::optional<RingDivergence> FirstDivergence(const HashRing& first, const HashRing& second) {
    bool common = false;
    for (const TickHashes& a : first.Ticks()) {
        const TickHashes* b = second.At(a.tick);
        if (b == nullptr) continue;
        const bool oldest = !common;
        common = true;
        // Chunks of two sizes are not the same ranges, so they are only compared when the sizes agree.
        const bool chunked = a.chunkSize == b->chunkSize;
        const bool listed = !a.entities.empty() && !b->entities.empty();
        if (a.total == b->total && a.terms == b->terms && a.contributors == b->contributors && (!chunked || a.chunks == b->chunks) && (!listed || a.entities == b->entities)) continue;

        RingDivergence out;
        out.tick = a.tick;
        out.atOldestCommonTick = oldest;
        const auto byName = [](const NamedHash& x, const NamedHash& y) { return x.name == y.name; };
        const auto nameOf = [](const NamedHash& x) { return x.name; };
        out.terms = differing(a.terms, b->terms, byName, nameOf);
        out.contributors = differing(a.contributors, b->contributors, byName, nameOf);
        if (chunked) {
            out.chunks = differing(a.chunks, b->chunks, [](const ChunkHash& x, const ChunkHash& y) { return x.hasId == y.hasId && x.first == y.first; },
                                   [&](const ChunkHash& x) { return chunkText(x, a.chunkSize); });
        }
        if (listed) {
            out.entities = differing(a.entities, b->entities, [](const EntityHash& x, const EntityHash& y) { return x.hasId == y.hasId && x.key == y.key; },
                                     [](const EntityHash& x) { return EntityKeyText(x.hasId, x.key); });
        }
        return out;
    }
    return std::nullopt;
}

std::string DescribeDivergence(const RingDivergence& divergence) {
    std::string out = "the two runs first differ at tick " + std::to_string(divergence.tick);
    if (divergence.atOldestCommonTick) out += " (the oldest tick both rings hold: they may have parted earlier)";
    out += "\n";
    const auto line = [&](const char* what, const std::vector<std::string>& names) {
        if (names.empty()) return;
        out += std::string("  ") + what + ":";
        for (const std::string& name : names) out += " " + name;
        out += "\n";
    };
    line("entities", divergence.entities);
    line("chunks", divergence.chunks);
    line("world terms", divergence.terms);
    line("contributors", divergence.contributors);
    return out;
}

std::string Dump(const HashRing& ring) {
    std::string out = std::string(kRingHeader) + "\n";
    for (const TickHashes& tick : ring.Ticks()) {
        const std::string at = "tick:" + std::to_string(tick.tick) + " ";
        out += "tick " + std::to_string(tick.tick) + " total " + hexOf(tick.total) + " chunksize " + std::to_string(tick.chunkSize) + "\n";
        for (const ChunkHash& chunk : tick.chunks) {
            out += at + "chunk " + EntityKeyText(chunk.hasId, chunk.first) + " " + std::to_string(chunk.count) + " " + hexOf(chunk.hash) + "\n";
        }
        for (const NamedHash& term : tick.terms) out += at + "term " + word(term.name) + " " + hexOf(term.hash) + "\n";
        for (const NamedHash& one : tick.contributors) out += at + "contributor " + word(one.name) + " " + hexOf(one.hash) + "\n";
        for (const EntityHash& entity : tick.entities) out += at + "entity " + EntityKeyText(entity.hasId, entity.key) + " " + hexOf(entity.hash) + "\n";
    }
    return out + "end\n";
}

std::optional<HashRing> ParseRing(std::string_view text, std::string* error) {
    size_t number = 0;
    const auto refuse = [&](const std::string& why) -> std::optional<HashRing> {
        if (error != nullptr) *error = why;
        return std::nullopt;
    };
    const auto badLine = [&] { return refuse("line " + std::to_string(number) + " of the dump is not one of a hash ring"); };

    std::string_view rest = text;
    std::string_view line;
    bool found = false;
    while (!found && nextLine(rest, line)) {
        ++number;
        found = line == kRingHeader;
    }
    if (!found) return refuse("there is no \"" + std::string(kRingHeader) + "\" line");

    // A ring that was read holds all it was given.
    HashRing::Config config;
    config.maxTicks = ~size_t{0};
    config.maxBytes = ~size_t{0};
    std::vector<TickHashes> ticks;
    std::string owner;
    bool ended = false;
    while (!ended && nextLine(rest, line)) {
        ++number;
        std::string_view words = line;
        const std::string_view first = nextWord(words);
        if (first == "end" && words.empty()) {
            ended = true;
        } else if (first == "tick") {
            TickHashes tick;
            uint64_t size = 0;
            if (!fromNumber(nextWord(words), tick.tick) || nextWord(words) != "total" || !fromHash(nextWord(words), tick.total) || nextWord(words) != "chunksize"
                || !fromNumber(words, size) || size == 0 || size > 0xFFFFFFFFull) {
                return badLine();
            }
            tick.chunkSize = static_cast<uint32_t>(size);
            config.chunkSize = tick.chunkSize;
            owner = "tick:" + std::to_string(tick.tick);
            ticks.push_back(std::move(tick));
        } else if (!ticks.empty() && first == owner) {
            TickHashes& tick = ticks.back();
            const std::string_view what = nextWord(words);
            if (what == "chunk") {
                ChunkHash chunk;
                uint64_t count = 0;
                if (!fromEntityKey(nextWord(words), chunk.hasId, chunk.first) || !fromNumber(nextWord(words), count) || count > 0xFFFFFFFFull || !fromHash(words, chunk.hash)) return badLine();
                chunk.count = static_cast<uint32_t>(count);
                tick.chunks.push_back(chunk);
            } else if (what == "term" || what == "contributor") {
                NamedHash one;
                if (!fromWord(nextWord(words), one.name) || !fromHash(words, one.hash)) return badLine();
                (what == "term" ? tick.terms : tick.contributors).push_back(std::move(one));
            } else if (what == "entity") {
                EntityHash entity;
                if (!fromEntityKey(nextWord(words), entity.hasId, entity.key) || !fromHash(words, entity.hash)) return badLine();
                config.perEntity = true;
                tick.entities.push_back(entity);
            } else {
                return badLine();
            }
        } else {
            return badLine();
        }
    }
    if (!ended) return refuse("the dump is cut short");

    HashRing ring(config);
    for (size_t i = 0; i < ticks.size(); ++i) {
        if (i != 0 && ticks[i].tick <= ticks[i - 1].tick) return refuse("the ticks of the dump are not in order");
        ring.Push(std::move(ticks[i]));
    }
    return ring;
}

} // namespace Supersonic::StateHash
