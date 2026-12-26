#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Supersonic {

// WHAT IS RESIDENT, AND WHAT CAN BE LET GO (card HU13).
//
// The registries and the audio engine cache by path and used to free only on a hot reload, so a game that walks many levels held every picture and sound it had
// ever seen. This is the bookkeeping beside them: each says what it holds (ResourceSource), a census of the loaded world says who names each (core/ResourceCensus.hpp),
// and a trim drops the least recently used that nobody names until a budget is met. Nothing is dropped unless somebody asks (core/ResourceControl.hpp).
//
// Nothing here is state: a tick reads none of it, and no eviction changes what a tick computes. An evicted picture or mesh keeps its id and is read from its file again
// on its next use; an evicted clip keeps the length the simulation was told (core/AudioClipInfo.hpp).

enum class ResourceKind : std::uint8_t { Texture, Mesh, UIImage, AudioClip };
inline constexpr std::size_t kResourceKindCount = 4;
const char* ResourceKindName(ResourceKind kind);

// One thing held. A source fills all but `references`, which the census and the ledger do.
struct ResourceEntry {
    ResourceKind kind{ResourceKind::Texture};
    std::string key;                      // what the source calls it: "srgb:art/a.png", "file:models/x.glb", a clip's name
    std::string path;                     // the file it was read from, "" for what a game made
    std::uint32_t id{0};                  // the registry id of a texture or a mesh
    std::uint64_t bytes{0};               // the memory it takes: a GPU allocation's size, a clip's samples
    std::uint64_t lastUse{0};             // ResourceLedger::NextUseStamp at its latest use: an order, not a tick
    std::uint32_t references{0};          // who names it: the census's holders, and a resident mesh for each texture it holds
    bool evictable{false};                // it can be read again from `path`, and nothing is reading it now
    std::vector<std::uint32_t> holdsTextures;   // a mesh's: the texture ids its surfaces are drawn with
};

// What holds resources: a registry, the audio engine, or a suite's stand-in.
class ResourceSource {
public:
    virtual ~ResourceSource() = default;

    // Appends what is resident now.
    virtual void ReportResources(std::vector<ResourceEntry>& out) const = 0;

    // Lets the memory of an entry it reported go; the next use reads it from its file again. False when it no longer can (gone, or a voice started reading it).
    virtual bool EvictResource(const ResourceEntry& entry) = 0;

    // A census saw it named: it is used now.
    virtual void TouchResource(const ResourceEntry& entry) = 0;
};

inline constexpr std::uint64_t kUnlimitedBytes = std::numeric_limits<std::uint64_t>::max();

// Two pools, because they are two memories: textures, meshes and HUD pictures on the GPU, whole audio clips in the program's. Unlimited is "leave this pool alone",
// so a GPU trim drops no sound unless it says so.
struct ResourceBudget {
    std::uint64_t gpuBytes{kUnlimitedBytes};
    std::uint64_t audioBytes{kUnlimitedBytes};

    // Everything nobody names, both pools: what a level change wants.
    static ResourceBudget UnloadUnused() { return ResourceBudget{0, 0}; }
};

struct ResourceTotals {
    std::size_t count{0};
    std::uint64_t bytes{0};
    std::size_t unreferenced{0};
    std::uint64_t unreferencedBytes{0};
};

struct ResourceSummary {
    std::array<ResourceTotals, kResourceKindCount> kinds{};
    std::uint64_t gpuBytes{0};
    std::uint64_t audioBytes{0};
};

struct TrimResult {
    std::vector<ResourceEntry> evicted;   // what was let go, in the order it went
    std::uint64_t gpuBytesFreed{0};
    std::uint64_t audioBytesFreed{0};
    std::uint64_t gpuBytesAfter{0};
    std::uint64_t audioBytesAfter{0};
    bool withinBudget{true};              // false when what is left to evict was not enough
};

// Who names what, as ResourceCensus::Collect finds it. Paths are AssetDatabase::NormalisePath'd.
struct ResourceReferences {
    std::unordered_map<std::uint32_t, std::uint32_t> textureIds;
    std::unordered_map<std::uint32_t, std::uint32_t> meshIds;
    std::unordered_map<std::string, std::uint32_t> texturePaths;
    std::unordered_map<std::string, std::uint32_t> meshPaths;
    std::unordered_map<std::string, std::uint32_t> imagePaths;
    std::unordered_map<std::string, std::uint32_t> clipPaths;

    // The holders of one entry: for a texture or a mesh the larger of those of its id and of its file (a resolved component is both), for a HUD picture its
    // file's, for a clip its name's.
    std::uint32_t Count(const ResourceEntry& entry) const;
};

// One memory heap of the device, as the allocator sees it (HU13). `budgetBytes` and `usageBytes` are the driver's own answer (VK_EXT_memory_budget: what this
// process may use now, and uses) where MemoryFigures::driverBudget, and the allocator's estimate where not (four fifths of the heap; its own blocks).
struct MemoryHeapFigure {
    uint32_t index{0};
    bool deviceLocal{false};
    uint64_t sizeBytes{0};
    uint64_t budgetBytes{0};
    uint64_t usageBytes{0};
    uint64_t blockBytes{0};       // what the allocator holds in Vulkan memory
    uint64_t allocatedBytes{0};   // of that, what resources occupy
};
struct MemoryFigures {
    bool driverBudget{false};
    std::vector<MemoryHeapFigure> heaps;
};

namespace ResourceLedger {

// A process-wide order of uses: a source stamps an entry with the next number when it is read, drawn or played.
std::uint64_t NextUseStamp();

// Every source's entries with their references: the census's holders, plus one for each resident mesh that holds a texture.
std::vector<ResourceEntry> Collect(std::span<ResourceSource* const> sources, const ResourceReferences& references);

// Which of `entries` to let go for `budget`, in order: only the evictable with no references, oldest use first (then by kind and key, so a tie is not the
// container's), and a texture only once no mesh that stays resident holds it. Nothing of a pool that is within its budget.
std::vector<std::size_t> PlanEviction(const std::vector<ResourceEntry>& entries, const ResourceBudget& budget);

// Collects, marks every named entry as used now, evicts by the plan and says what went.
TrimResult Trim(std::span<ResourceSource* const> sources, const ResourceReferences& references, const ResourceBudget& budget);

ResourceSummary Summarise(const std::vector<ResourceEntry>& entries);

} // namespace ResourceLedger

} // namespace Supersonic
