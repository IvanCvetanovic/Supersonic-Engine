#include "core/ResourceLedger.hpp"

#include "core/AssetDatabase.hpp"

#include <algorithm>
#include <atomic>
#include <set>
#include <tuple>
#include <unordered_set>

namespace Supersonic {

namespace {

bool isAudio(ResourceKind kind) { return kind == ResourceKind::AudioClip; }

std::uint32_t countIn(const std::unordered_map<std::string, std::uint32_t>& map, const std::string& path) {
    if (map.empty() || path.empty()) return 0;
    const auto it = map.find(AssetDatabase::NormalisePath(path));
    return it == map.end() ? 0 : it->second;
}

std::uint32_t countIn(const std::unordered_map<std::uint32_t, std::uint32_t>& map, std::uint32_t id) {
    const auto it = map.find(id);
    return it == map.end() ? 0 : it->second;
}

// The texture ids a mesh holds, each once.
std::vector<std::uint32_t> heldOnce(const ResourceEntry& mesh) {
    std::vector<std::uint32_t> ids = mesh.holdsTextures;
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

// Every source's entries, with which source each came from.
struct Gathered {
    std::vector<ResourceEntry> entries;
    std::vector<std::size_t> owner;
};

Gathered gather(std::span<ResourceSource* const> sources, const ResourceReferences& references) {
    Gathered gathered;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        if (sources[s] == nullptr) continue;
        sources[s]->ReportResources(gathered.entries);
        gathered.owner.resize(gathered.entries.size(), s);
    }
    std::unordered_map<std::uint32_t, std::uint32_t> heldByMeshes;
    for (const ResourceEntry& entry : gathered.entries) {
        if (entry.kind != ResourceKind::Mesh) continue;
        for (const std::uint32_t id : heldOnce(entry)) ++heldByMeshes[id];
    }
    for (ResourceEntry& entry : gathered.entries) {
        entry.references = references.Count(entry);
        if (entry.kind == ResourceKind::Texture) entry.references += countIn(heldByMeshes, entry.id);
    }
    return gathered;
}

} // namespace

const char* ResourceKindName(ResourceKind kind) {
    switch (kind) {
        case ResourceKind::Texture: return "textures";
        case ResourceKind::Mesh: return "meshes";
        case ResourceKind::UIImage: return "HUD images";
        case ResourceKind::AudioClip: return "clips";
    }
    return "?";
}

std::uint32_t ResourceReferences::Count(const ResourceEntry& entry) const {
    switch (entry.kind) {
        case ResourceKind::Texture: return std::max(countIn(textureIds, entry.id), countIn(texturePaths, entry.path));
        case ResourceKind::Mesh: return std::max(countIn(meshIds, entry.id), countIn(meshPaths, entry.path));
        case ResourceKind::UIImage: return countIn(imagePaths, entry.path);
        // A clip is named by its name, which for one read from a file is its path.
        case ResourceKind::AudioClip: return countIn(clipPaths, entry.key);
    }
    return 0;
}

namespace ResourceLedger {

std::uint64_t NextUseStamp() {
    static std::atomic<std::uint64_t> next{0};
    return next.fetch_add(1, std::memory_order_relaxed) + 1;
}

std::vector<ResourceEntry> Collect(std::span<ResourceSource* const> sources, const ResourceReferences& references) {
    return gather(sources, references).entries;
}

std::vector<std::size_t> PlanEviction(const std::vector<ResourceEntry>& entries, const ResourceBudget& budget) {
    std::uint64_t total[2] = {0, 0};
    const std::uint64_t limit[2] = {budget.gpuBytes, budget.audioBytes};
    std::vector<std::uint32_t> references(entries.size(), 0);
    std::unordered_map<std::uint32_t, std::size_t> textureById;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        total[isAudio(entries[i].kind) ? 1 : 0] += entries[i].bytes;
        references[i] = entries[i].references;
        if (entries[i].kind == ResourceKind::Texture) textureById.emplace(entries[i].id, i);
    }

    using Candidate = std::tuple<std::uint64_t, ResourceKind, std::string, std::size_t>;
    std::set<Candidate> ready;
    const auto offer = [&](std::size_t i) {
        const ResourceEntry& entry = entries[i];
        if (entry.evictable && references[i] == 0 && entry.bytes > 0) ready.emplace(entry.lastUse, entry.kind, entry.key, i);
    };
    for (std::size_t i = 0; i < entries.size(); ++i) offer(i);

    std::vector<std::size_t> plan;
    while (!ready.empty()) {
        const std::size_t i = std::get<3>(*ready.begin());
        ready.erase(ready.begin());
        const ResourceEntry& entry = entries[i];
        const int pool = isAudio(entry.kind) ? 1 : 0;
        if (total[pool] <= limit[pool]) continue;
        plan.push_back(i);
        total[pool] -= entry.bytes;
        // A mesh going frees what only it held, which may be older than it and then goes next.
        if (entry.kind != ResourceKind::Mesh) continue;
        for (const std::uint32_t id : heldOnce(entry)) {
            const auto held = textureById.find(id);
            if (held == textureById.end() || references[held->second] == 0) continue;
            if (--references[held->second] == 0) offer(held->second);
        }
    }
    return plan;
}

TrimResult Trim(std::span<ResourceSource* const> sources, const ResourceReferences& references, const ResourceBudget& budget) {
    const Gathered gathered = gather(sources, references);
    for (std::size_t i = 0; i < gathered.entries.size(); ++i) {
        if (references.Count(gathered.entries[i]) > 0) sources[gathered.owner[i]]->TouchResource(gathered.entries[i]);
    }

    TrimResult result;
    const ResourceSummary before = Summarise(gathered.entries);
    result.gpuBytesAfter = before.gpuBytes;
    result.audioBytesAfter = before.audioBytes;

    // What a mesh that refused to go holds stays with it.
    std::unordered_set<std::uint32_t> stillHeld;
    for (const std::size_t i : PlanEviction(gathered.entries, budget)) {
        const ResourceEntry& entry = gathered.entries[i];
        if (entry.kind == ResourceKind::Texture && stillHeld.count(entry.id) != 0) continue;
        if (!sources[gathered.owner[i]]->EvictResource(entry)) {
            if (entry.kind == ResourceKind::Mesh) stillHeld.insert(entry.holdsTextures.begin(), entry.holdsTextures.end());
            continue;
        }
        (isAudio(entry.kind) ? result.audioBytesFreed : result.gpuBytesFreed) += entry.bytes;
        (isAudio(entry.kind) ? result.audioBytesAfter : result.gpuBytesAfter) -= entry.bytes;
        result.evicted.push_back(entry);
    }
    result.withinBudget = result.gpuBytesAfter <= budget.gpuBytes && result.audioBytesAfter <= budget.audioBytes;
    return result;
}

ResourceSummary Summarise(const std::vector<ResourceEntry>& entries) {
    ResourceSummary summary;
    for (const ResourceEntry& entry : entries) {
        ResourceTotals& totals = summary.kinds[static_cast<std::size_t>(entry.kind)];
        ++totals.count;
        totals.bytes += entry.bytes;
        if (entry.references == 0) {
            ++totals.unreferenced;
            totals.unreferencedBytes += entry.bytes;
        }
        (isAudio(entry.kind) ? summary.audioBytes : summary.gpuBytes) += entry.bytes;
    }
    return summary;
}

} // namespace ResourceLedger

} // namespace Supersonic
