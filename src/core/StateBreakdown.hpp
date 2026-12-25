#pragma once

// WHAT THE STATE HASH IS MADE OF, for when two runs disagree (card HS17).
//
// StateHash::Compute answers one number. Two numbers that differ say that two worlds are not the same and nothing about where, so
// this is the same fold written out: every entity with every field that went into its hash, every term of the world's own, and every
// contributor with what it wrote. StateHash::Breakdown makes it (core/StateHash.hpp), by running the one fold with a recorder that sees
// each byte as it is mixed, so a field that reaches the hash cannot be missing from here: Recompose() rebuilds the total from the
// fields alone, and a suite holds it to Compute.
//
// Here are the data, its comparison (FirstDivergence, DescribeDivergence), a text dump that two machines can diff (Dump, ParseDump)
// and a bounded ring of per-chunk hashes of recent ticks (HashRing). Nothing here is read by the simulation.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entity/fwd.hpp>

namespace Supersonic {
namespace StateHash {

// How a field's bytes are read when they are shown. The bytes are the truth; this only says how to print them.
enum class FieldType : uint8_t {
    Marker,   // the 8-byte tag that opens a component's or a term's part of the chain
    F32,
    F64,
    U8,
    U32,
    I32,
    U64,
    I64,
    Text,     // the bytes of a string, as mixed (no terminator, no length)
    Bytes,
    I32Array, // consecutive 32-bit cells
};

struct Field {
    std::string path;          // "Transform.position.x", "physics.gravity.y"
    FieldType type{FieldType::Bytes};
    std::string bytes;         // as they were mixed, in memory order
    bool mixed{true};          // false: an explanation (one pending event, one write of a service's mixer) that is not part of the chain

    bool operator==(const Field&) const = default;
};

// One entity's part of the hash. Named by its stable id when it has one and by its slot index otherwise, which is how Compute seeds it.
struct EntityState {
    bool hasId{false};
    uint64_t key{0};
    std::string name;          // the TagComponent's, for the reader: NOT hashed and not compared
    uint64_t seed{0};          // the chain starts here
    uint64_t hash{0};          // and ends here: what was added to the total
    std::vector<Field> fields;

    bool operator==(const EntityState&) const = default;
};

// One of the world's own terms, in the order the fold mixes them: "ids", "physics", "exceptions", "hold", "events", "random", "audio",
// "globals", "scenes", "vision". Present only when the fold mixed it.
struct WorldTerm {
    std::string name;
    std::vector<Field> fields;

    bool operator==(const WorldTerm&) const = default;
};

struct ContributorState {
    std::string name;
    uint64_t value{0};
    std::vector<Field> writes; // what it wrote to its Mixer, in order; never mixed themselves (the value is)

    bool operator==(const ContributorState&) const = default;
};

struct StateBreakdown {
    uint64_t tick{0};          // a label for a dump; not part of the hash
    uint64_t total{0};         // StateHash::Compute of the same registry
    std::vector<EntityState> entities;       // ids ascending, then entities with no id by index
    std::vector<WorldTerm> world;            // in the fold's order
    std::vector<ContributorState> contributors; // by name

    bool operator==(const StateBreakdown&) const = default;
};

// The total rebuilt from the fields alone: each entity's chain from its seed, their sum and count, the world's terms in order, then the
// contributors' sum and count. Equal to `total` for a breakdown that Breakdown made, which the suite holds to Compute as well.
uint64_t Recompose(const StateBreakdown& breakdown);

// The chain of one entity rebuilt from its seed and its mixed fields. Equal to `hash`.
uint64_t Recompose(const EntityState& entity);

// ---- what differs -----------------------------------------------------------------------------------

struct FieldDifference {
    std::string path;
    std::string first;   // the value in the first breakdown, "(absent)" when it has no such field
    std::string second;
};

struct Divergence {
    enum class Kind { None, Entity, World, Contributor };
    Kind kind{Kind::None};

    // Kind::Entity: the first entity, in the canonical order, that differs or that only one side has.
    bool hasId{false};
    uint64_t key{0};
    std::string name;

    // Kind::World or Contributor: the first term or contributor that differs (only when no entity does).
    std::string term;

    int onlyIn{0};                       // 1 or 2: only the first or only the second has it
    std::vector<FieldDifference> fields; // every differing field of it (empty when onlyIn)

    size_t moreEntities{0};              // other entities that differ, beyond this one
    std::vector<std::string> otherTerms; // world terms and contributors that differ, beyond `term`

    explicit operator bool() const { return kind != Kind::None; }
};

// What differs between two breakdowns, in the order a person would want to hear it: an entity first, else a world term, else a
// contributor. Names (tags) are never a difference, the hash does not hold them.
Divergence FirstDivergence(const StateBreakdown& first, const StateBreakdown& second);

// FirstDivergence in words, one line per differing field. Empty when nothing differs.
std::string DescribeDivergence(const StateBreakdown& first, const StateBreakdown& second);

// "id:12" for an entity with an id and "slot:5" without.
std::string EntityKeyText(bool hasId, uint64_t key);

// How a field's bytes read: "1.5", "0x1f", "\"text\"".
std::string FieldValueText(const Field& field);

// ---- the dump ---------------------------------------------------------------------------------------

// One line per field and each line says whose it is ("id:12 Transform.position.x f32 m 0000803f 1"), so that `diff` of two dumps names
// the entity and the field. The hex is the bytes in memory order and is what ParseDump reads; the value after it is for the reader.
std::string Dump(const StateBreakdown& breakdown);

// Reads a dump back. Refused, with the reason in `error`, when it is cut short, a line is malformed, or the fields do not add up to
// the total and each entity's hash (a file edited by hand or damaged on the way). Text before the "statebreakdown 1" line is skipped,
// so a file holding a ring and a breakdown is read by both parsers.
std::optional<StateBreakdown> ParseDump(std::string_view text, std::string* error = nullptr);

// ---- the ring of recent ticks -----------------------------------------------------------------------

// A range of entities and the sum of their hashes: stable ids [first, first + size) or slot indices [first, first + size).
struct ChunkHash {
    bool hasId{false};
    uint64_t first{0};
    uint32_t count{0};
    uint64_t hash{0};

    bool operator==(const ChunkHash&) const = default;
};

struct NamedHash {
    std::string name;
    uint64_t hash{0};

    bool operator==(const NamedHash&) const = default;
};

struct EntityHash {
    bool hasId{false};
    uint64_t key{0};
    uint64_t hash{0};

    bool operator==(const EntityHash&) const = default;
};

// One tick's state, coarse: its total, its chunks, its world terms and contributors, and, when asked for, each entity.
struct TickHashes {
    uint64_t tick{0};
    uint64_t total{0};
    uint32_t chunkSize{64};
    std::vector<ChunkHash> chunks;         // ids first, each kind ascending
    std::vector<NamedHash> terms;          // the world's, in the fold's order
    std::vector<NamedHash> contributors;   // by name
    std::vector<EntityHash> entities;      // only with perEntity: ids first, ascending

    bool operator==(const TickHashes&) const = default;
};

struct RingDivergence {
    uint64_t tick{0};
    bool atOldestCommonTick{false};  // the runs already differ at the first tick both hold, so they may have parted earlier
    std::vector<std::string> chunks;       // "id:128..191"
    std::vector<std::string> entities;     // "id:12", when both rings keep entity hashes
    std::vector<std::string> terms;
    std::vector<std::string> contributors;
};

// The last ticks' hashes, bounded by a count of ticks and by bytes: the oldest go first. A tick not after the newest drops every tick
// from there on first (a rewind or a restart).
class HashRing {
public:
    struct Config {
        size_t maxTicks{600};
        size_t maxBytes{4u << 20};
        uint32_t chunkSize{64};
        bool perEntity{false};
    };

    HashRing() = default;
    explicit HashRing(const Config& config) : m_config(config) {}

    // Hashes the registry (StateHash::HashTick) and keeps the result for `tick`.
    void Record(const entt::registry& registry, uint64_t tick);

    void Push(TickHashes hashes);

    const Config& GetConfig() const { return m_config; }
    const std::deque<TickHashes>& Ticks() const { return m_ticks; }
    const TickHashes* At(uint64_t tick) const;
    size_t Bytes() const { return m_bytes; }
    void Clear();

private:
    Config m_config{};
    std::deque<TickHashes> m_ticks;
    size_t m_bytes{0};
};

// The memory a tick's record is counted as, which is what maxBytes is compared with.
size_t ByteSizeOf(const TickHashes& hashes);

// The first tick, among those both rings hold, at which they differ, and where. Nothing when they agree at every common tick.
std::optional<RingDivergence> FirstDivergence(const HashRing& first, const HashRing& second);

std::string DescribeDivergence(const RingDivergence& divergence);

// "hashring 1", one line per value, each naming its tick, so that `diff` names the first differing tick.
std::string Dump(const HashRing& ring);
std::optional<HashRing> ParseRing(std::string_view text, std::string* error = nullptr);

} // namespace StateHash
} // namespace Supersonic
