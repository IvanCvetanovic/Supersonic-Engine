#include "core/RandomService.hpp"

#include "core/EntityIds.hpp"
#include "core/Log.hpp"

namespace Supersonic {

// --- the primitive ------------------------------------------------------------------------

uint64_t RandomService::Mix64(uint64_t value) {
    // SplitMix64's finaliser, constant for constant. Unsigned arithmetic wraps by definition,
    // which is the whole of why this is the same on every compiler.
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

uint64_t RandomService::Hash(uint64_t key, uint64_t counter) {
    return Mix64(key + counter * kGamma);
}

float RandomService::UnitFloat(uint64_t bits) {
    // 24 bits as an integer (exactly representable in a float) times 2^-24 (a power of two, so the
    // product is exact): a multiple of 2^-24 in [0, 1 - 2^-24].
    const uint32_t top24 = static_cast<uint32_t>(bits >> 32) >> 8;
    return static_cast<float>(top24) * (1.0f / 16777216.0f);
}

double RandomService::UnitDouble(uint64_t bits) {
    // 53 bits as an integer (exactly representable in a double) times 2^-53.
    return static_cast<double>(bits >> 11) * (1.0 / 9007199254740992.0);
}

uint64_t RandomService::NameKey(std::string_view name) {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (const char c : name) {
        hash ^= static_cast<uint64_t>(static_cast<unsigned char>(c));
        hash *= 0x100000001b3ull;
    }
    return hash;
}

uint64_t RandomService::StreamKey(std::string_view name, uint64_t salt) {
    return Hash(NameKey(name), salt);
}

// --- RandomStream -------------------------------------------------------------------------

uint64_t RandomStream::NextU64() {
    m_state += RandomService::kGamma;
    return RandomService::Mix64(m_state);
}

float RandomStream::Unit() {
    return RandomService::UnitFloat(NextU64());
}

double RandomStream::UnitDouble() {
    return RandomService::UnitDouble(NextU64());
}

float RandomStream::Range(float a, float b) {
    // Equal bounds draw nothing: a degenerate range is not an event in the stream.
    if (a == b) return a;
    const float lo = a < b ? a : b;
    const float hi = a < b ? b : a;
    // lo plus something non-negative never lands below lo, and for a finite span never above hi either:
    // s = fl(hi - lo) is at most (hi - lo) + ulp(s) / 2, and the largest Unit() is 1 - 2^-24, which makes
    // fl(Unit() * s) at most s - ulp(s) / 2, so the exact sum is at most hi and rounding is monotone. The sum
    // CAN round up TO hi, which is why the interval is closed. There is no clamp because there is nothing to
    // clamp (test_random holds it at the highest draw); a span past FLT_MAX is the caller's precondition.
    return lo + Unit() * (hi - lo);
}

uint32_t RandomStream::Below(uint32_t bound) {
    if (bound <= 1u) return 0u;

    uint64_t product = static_cast<uint64_t>(NextU32()) * bound;
    uint32_t low = static_cast<uint32_t>(product);
    if (low < bound) {
        // 2^32 mod bound: the number of low words that would make some values likelier than others.
        const uint32_t threshold = (0u - bound) % bound;
        while (low < threshold) {
            product = static_cast<uint64_t>(NextU32()) * bound;
            low = static_cast<uint32_t>(product);
        }
    }
    return static_cast<uint32_t>(product >> 32);
}

int RandomStream::IntRange(int lo, int hi) {
    if (lo == hi) return lo;
    if (lo > hi) {
        const int swap = lo;
        lo = hi;
        hi = swap;
    }

    // In 64 bits, so that (INT_MIN, INT_MAX) is a span of 2^32 and nothing wraps.
    const int64_t span = static_cast<int64_t>(hi) - static_cast<int64_t>(lo) + 1;
    if (span == (int64_t{1} << 32)) {
        // Every 32-bit word is exactly one value: no bound to be biased by.
        return static_cast<int>(static_cast<int64_t>(lo) + static_cast<int64_t>(NextU32()));
    }
    return static_cast<int>(static_cast<int64_t>(lo) + static_cast<int64_t>(Below(static_cast<uint32_t>(span))));
}

bool RandomStream::Chance(float probability) {
    // Always one draw, so a stream's position never depends on the probability.
    return Unit() < probability;
}

// --- RandomService ------------------------------------------------------------------------

RandomService& RandomService::Get(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<RandomService>()) return *existing;
    return registry.ctx().emplace<RandomService>();
}

RandomService* RandomService::Find(entt::registry& registry) {
    return registry.ctx().find<RandomService>();
}

const RandomService* RandomService::Find(const entt::registry& registry) {
    return registry.ctx().find<const RandomService>();
}

uint64_t RandomService::EntitySalt(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return kIndexSaltFlag;
    if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) return id;
    return kIndexSaltFlag | (static_cast<uint64_t>(entt::to_entity(entity)) + 1u);
}

RandomStream& RandomService::Stream(std::string_view name, uint64_t salt) {
    const uint64_t key = StreamKey(name, salt);
    auto found = m_streams.find(key);
    if (found == m_streams.end()) {
        // Created from the root seed and the key and from nothing else, so the same stream is the
        // same whenever and in whatever order it was first asked for.
        found = m_streams.emplace(key, RandomStream(Mix64(m_rootSeed ^ key))).first;
    }
    return found->second;
}

void RandomService::Reseed(uint64_t seed) {
    m_rootSeed = seed;
    m_streams.clear();
}

uint64_t RandomService::ClaimRunSeed(uint64_t wanted) {
    if (m_pinned) {
        // The normal path of a replay and not a mistake: the recording's seed is the run's.
        if (!m_warnedAboutClaim) {
            m_warnedAboutClaim = true;
            SUPERSONIC_LOG_INFO("RandomService")
                << "The run seed is pinned by a replay; ClaimRunSeed keeps it and ignores the seed asked for."
                << std::endl;
        }
        return m_claimedSeed;
    }
    if (m_claimed || !m_streams.empty()) {
        if (!m_warnedAboutClaim) {
            m_warnedAboutClaim = true;
            SUPERSONIC_LOG_WARN("RandomService")
                << (m_claimed ? "The run seed was already claimed" : "A stream has already been drawn from")
                << "; ClaimRunSeed changes nothing and returns the seed in force. Use the number it returns, "
                << "and claim once, in OnAttach, before anything draws." << std::endl;
        }
        // The seed the run was claimed with, not the root: a game that derives its root from its claim has
        // another root in force by now, and what it must be handed back is the number it derives from.
        return m_claimed ? m_claimedSeed : m_rootSeed;
    }

    m_rootSeed = wanted;
    m_claimedSeed = wanted;
    m_claimed = true;
    return m_claimedSeed;
}

void RandomService::PinRunSeed(uint64_t seed) {
    m_rootSeed = seed;
    m_claimedSeed = seed;
    m_claimed = true;
    m_pinned = true;
    m_streams.clear();
}

void RandomService::FoldInto(StateHash::Mixer& out) const {
    out.Named("rootSeed").U64(m_rootSeed);
    out.Named("streams").U64(static_cast<uint64_t>(m_streams.size()));

    uint64_t total = 0;
    for (const auto& [key, stream] : m_streams) {
        StateHash::Mixer one = out.Part(0xcbf29ce484222325ull, "stream", key);
        one.Named("key").U64(key);
        one.Named("state").U64(stream.State());
        total += one.Value();
    }
    out.Named("streamSum").U64(total);
}

namespace {

constexpr char kBytesMagic[4] = {'S', 'R', 'N', '1'};
constexpr size_t kBytesHeader = 4 + 8 + 8 + 1 + 8;   // magic, root seed, claimed seed, flags, stream count
constexpr size_t kBytesPerStream = 16;

void putU64(std::string& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xFFu));
}

uint64_t getU64(std::string_view bytes, size_t at) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(static_cast<unsigned char>(bytes[at + static_cast<size_t>(i)])) << (8 * i);
    }
    return value;
}

} // namespace

std::string RandomService::ToBytes() const {
    std::string out;
    out.reserve(kBytesHeader + m_streams.size() * kBytesPerStream);
    out.append(kBytesMagic, sizeof(kBytesMagic));
    putU64(out, m_rootSeed);
    putU64(out, m_claimedSeed);
    out.push_back(static_cast<char>((m_claimed ? 1 : 0) | (m_pinned ? 2 : 0)));
    putU64(out, static_cast<uint64_t>(m_streams.size()));
    for (const auto& [key, stream] : m_streams) {   // std::map: ascending by key
        putU64(out, key);
        putU64(out, stream.State());
    }
    return out;
}

bool RandomService::FromBytes(std::string_view bytes) {
    if (bytes.size() < kBytesHeader) return false;
    if (bytes.substr(0, sizeof(kBytesMagic)) != std::string_view(kBytesMagic, sizeof(kBytesMagic))) return false;

    const uint64_t root = getU64(bytes, 4);
    const uint64_t claimedSeed = getU64(bytes, 12);
    const unsigned flags = static_cast<unsigned char>(bytes[20]);
    const uint64_t count = getU64(bytes, 21);
    if ((flags & ~3u) != 0) return false;
    if ((flags & 2u) != 0 && (flags & 1u) == 0) return false;   // a pinned seed is a claimed one
    if ((flags & 1u) == 0 && claimedSeed != 0) return false;    // and a seed nobody claimed is not there to keep
    if (count != (bytes.size() - kBytesHeader) / kBytesPerStream ||
        (bytes.size() - kBytesHeader) % kBytesPerStream != 0) {
        return false;
    }

    std::map<uint64_t, RandomStream> streams;
    uint64_t previous = 0;
    for (uint64_t i = 0; i < count; ++i) {
        const size_t at = kBytesHeader + static_cast<size_t>(i) * kBytesPerStream;
        const uint64_t key = getU64(bytes, at);
        if (i > 0 && key <= previous) return false;   // ToBytes writes strictly ascending keys
        previous = key;
        streams.emplace_hint(streams.end(), key, RandomStream(getU64(bytes, at + 8)));
    }

    m_rootSeed = root;
    m_claimedSeed = claimedSeed;
    m_claimed = (flags & 1u) != 0;
    m_pinned = (flags & 2u) != 0;
    m_streams = std::move(streams);
    return true;
}

} // namespace Supersonic
