#include "core/AssetRepointer.hpp"

#include <iostream>

#include "core/AssetRefs.hpp"
#include "core/Log.hpp"
#include "core/MaterialLibrary.hpp"

namespace Supersonic {

namespace {

// One field, one move. Returns whether it changed, so the caller can count
// rewrites rather than fields looked at.
bool repoint(std::string& field, const AssetDatabase::Move& move) {
    if (field.empty() || field != move.from) return false;
    field = move.to;
    return true;
}

} // namespace

RepointResult RepointAssets(entt::registry& registry, MaterialLibrary* materials,
                            const std::vector<AssetDatabase::Move>& moves) {
    RepointResult result;

    for (const auto& move : moves) {
        // A move with no old path cannot be matched against anything. It is
        // recorded rather than dropped so the import's count and its list agree,
        // and skipped here rather than there.
        if (move.from.empty() || move.to.empty() || move.from == move.to) continue;

        // Every path field of the scene, through the one table (AssetRefs): the same list the asset watcher's sweep reads, so a field that is
        // watched is a field that follows a rename, and the other way round. It used to be a list of its own (with no reflection probe's HDRI in
        // it), written out component by component. The scene's HDRI, which is not a component, is one of its rows, counted apart; the clips a
        // cue names are inside the cue file, which is text this does not read: a rename of one of those is the cue's author's to make.
        AssetRefs::ForEachMutable(registry, [&](AssetRefEdit& edit) {
            if (!repoint(edit.path, move)) return;
            if (edit.row.context) ++result.environmentFields;
            else ++result.componentFields;
        });

        // The second population of the same strings. MaterialSystem::Sync copies
        // these onto every component that names the asset every frame, so
        // leaving them stale would put the old paths straight back.
        if (materials) result.materialFields += materials->Repoint(move.from, move.to);
    }

    if (result.Total() > 0) {
        SUPERSONIC_LOG_INFO("AssetRepointer")
            << "Re-pointed " << result.Total() << " reference(s) in the open scene ("
            << result.componentFields << " on components, " << result.materialFields
            << " in materials, " << result.environmentFields << " in the environment)."
            << std::endl;
    }

    return result;
}

} // namespace Supersonic
