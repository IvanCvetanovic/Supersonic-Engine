#include "core/StateBreakdown.hpp"

#include "core/JsonWriter.hpp"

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
std::vector<FieldDifference> differingFields(const std::vector<Field>& first, const std::vector<Field>& second) {
    std::map<std::string_view, const Field*> others;
    for (const Field& field : second) others.emplace(field.path, &field);
    std::vector<FieldDifference> out;
    for (const Field& field : first) {
        const auto found = others.find(field.path);
        if (found == others.end()) {
            out.push_back(FieldDifference{field.path, FieldValueText(field), kAbsent});
            continue;
        }
        const Field& other = *found->second;
        if (field.bytes != other.bytes || field.type != other.type) {
            if (field.type == FieldType::I32Array && other.type == FieldType::I32Array) {
                auto [a, b] = firstCell(field, other);
                out.push_back(FieldDifference{field.path, std::move(a), std::move(b)});
            } else {
                out.push_back(FieldDifference{field.path, FieldValueText(field), FieldValueText(other)});
            }
        }
        others.erase(found);
    }
    for (const Field& field : second) {
        if (others.count(field.path) != 0) out.push_back(FieldDifference{field.path, kAbsent, FieldValueText(field)});
    }
    return out;
}

// The canonical order of entities (core/StateBreakdown.hpp): ids first, ascending, then the slots.
std::tuple<bool, uint64_t> placeOf(const EntityState& entity) { return {!entity.hasId, entity.key}; }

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
        for (const ContributorState& contributor : breakdown.contributors) {
            gameTotal += mixFields(mix(kContributorSeed, contributor.name.data(), contributor.name.size()), contributor.writes);
        }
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

} // namespace Supersonic::StateHash
