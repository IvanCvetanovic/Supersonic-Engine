#include "core/AssetReload.hpp"

#include "core/AssetDatabase.hpp"
#include "core/AssetWatcher.hpp"

namespace Supersonic {

namespace AssetReload {

bool IsMetaPath(const std::string& path) {
    static const std::string suffix = ".meta";
    return path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

Outcome Dispatch(const std::string& path, Targets& targets) {
    Outcome outcome;
    if (IsMetaPath(path)) {
        const std::string asset = path.substr(0, path.size() - 5);
        outcome.reloaded |= targets.InvalidateTexture(asset);
        outcome.reloaded |= targets.InvalidateUIImage(asset);
        return outcome;
    }

    targets.NotifyEditor(path);
    outcome.reloaded |= targets.InvalidateTexture(path);
    outcome.reloaded |= targets.InvalidateMesh("file:" + path);
    outcome.reloaded |= targets.InvalidateUIImage(path);
    outcome.reloaded |= targets.InvalidateEnvironment(path);
    outcome.reloaded |= targets.ReloadMaterial(path);
    outcome.reloaded |= targets.ReloadAnimation(path);
    outcome.reloaded |= targets.ReloadAudio(path);
    outcome.reloaded |= targets.InvalidateHull(path);
    targets.ClearPrefabCache();
    return outcome;
}

ReloadFunction AfterTheEnginesOwnMetaWrite(AssetWatcher& watcher, ReloadFunction reload) {
    // The reload is the picture's (the panel names the picture, not the sidecar); the sidecar is `MetaPathFor` of it. Acknowledged after the reload so that
    // a reload that reads the sidecar back has read what the panel wrote, and a state recorded afterwards is that same file's.
    return [&watcher, reload = std::move(reload)](const std::string& picture) {
        if (reload) reload(picture);
        watcher.Acknowledge(AssetDatabase::MetaPathFor(picture));
    };
}

} // namespace AssetReload

OpenSceneChange DecideOpenSceneChange(const std::string& changedPath, const std::string& currentPath, bool dirty, bool playing) {
    if (currentPath.empty() || changedPath.empty()) return OpenSceneChange::Ignore;
    if (AssetDatabase::NormalisePath(changedPath) != AssetDatabase::NormalisePath(currentPath)) return OpenSceneChange::Ignore;
    if (playing) return OpenSceneChange::KeptBecausePlaying;
    if (dirty) return OpenSceneChange::KeptBecauseEdited;
    return OpenSceneChange::Reload;
}

} // namespace Supersonic
